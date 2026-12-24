#include "ui/window.h"
#include <bit>

namespace {
struct Archive;
struct EntryInfo;

// 按需从系统目录加载 Windows 自带的 libarchive，缺少接口时保留系统右键菜单。
FARPROC archiveSymbol(const char* name) {
    static const auto module=LoadLibraryExW(L"archiveint.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module?GetProcAddress(module,name):nullptr;
}

template<class Function>
Function archiveFunction(const char* name) {
    return std::bit_cast<Function>(archiveSymbol(name));
}

struct ArchiveApi {
    using Enable=int(*)(Archive*);
    Archive* (*create)()=archiveFunction<decltype(create)>("archive_read_new");
    Enable release=archiveFunction<Enable>("archive_read_free");
    int (*open)(Archive*,LPCWSTR,size_t)=archiveFunction<decltype(open)>("archive_read_open_filename_w");
    int (*next)(Archive*,EntryInfo**)=archiveFunction<decltype(next)>("archive_read_next_header");
    intptr_t (*read)(Archive*,void*,size_t)=archiveFunction<decltype(read)>("archive_read_data");
    LPCWSTR (*path)(EntryInfo*)=archiveFunction<decltype(path)>("archive_entry_pathname_w");
    LPCSTR (*utf8Path)(EntryInfo*)=archiveFunction<decltype(utf8Path)>("archive_entry_pathname_utf8");
    unsigned short (*type)(EntryInfo*)=archiveFunction<decltype(type)>("archive_entry_filetype");
    int (*encrypted)(EntryInfo*)=archiveFunction<decltype(encrypted)>("archive_entry_is_encrypted");
    LPCWSTR (*hardlink)(EntryInfo*)=archiveFunction<decltype(hardlink)>("archive_entry_hardlink_w");

    __int64 (*mtime)(EntryInfo*)=archiveFunction<decltype(mtime)>("archive_entry_mtime");
    int (*hasTime)(EntryInfo*)=archiveFunction<decltype(hasTime)>("archive_entry_mtime_is_set");
    long (*nanos)(EntryInfo*)=archiveFunction<decltype(nanos)>("archive_entry_mtime_nsec");
    __int64 (*consumed)(Archive*,int)=archiveFunction<decltype(consumed)>("archive_filter_bytes");

    bool available() const {
        return create && release && open && next && read && path && utf8Path && type && encrypted && hardlink;
    }
};

struct CreatedItem {
    Path path;
    bool directory;
    FILETIME modified{};
};

DWORD readArchive(const Path& source,const Path& destination,vector<CreatedItem>& created,Transfer* transfer=nullptr) {
    const auto name=lower(source.filename().native());
    const bool gzip=name.ends_with(L".tar.gz") || name.ends_with(L".tgz");
    const char* format=nullptr;
    if (name.ends_with(L".zip")) format="archive_read_support_format_zip_seekable";
    if (name.ends_with(L".7z")) format="archive_read_support_format_7zip";
    if (name.ends_with(L".rar")) format="archive_read_support_format_rar";
    if (name.ends_with(L".tar") || gzip) format="archive_read_support_format_tar";
    if (!format) return ERROR_NOT_SUPPORTED;

    static const ArchiveApi api;
    const auto enable=archiveFunction<ArchiveApi::Enable>(format);
    if (!api.available() || !enable) return ERROR_NOT_SUPPORTED;
    const std::unique_ptr<Archive,ArchiveApi::Enable> reader(api.create(),api.release);
    if (!reader || enable(reader.get())!=0) return ERROR_NOT_SUPPORTED;
    if (name.ends_with(L".rar")) {
        const auto rar5=archiveFunction<ArchiveApi::Enable>("archive_read_support_format_rar5");
        if (rar5) rar5(reader.get());
    }
    if (gzip) {
        const auto filter=archiveFunction<ArchiveApi::Enable>("archive_read_support_filter_gzip");
        if (!filter || filter(reader.get())!=0) return ERROR_NOT_SUPPORTED;
    }
    if (api.open(reader.get(),source.c_str(),65536)!=0) return ERROR_INVALID_DATA;
    const bool probe=destination.empty();
    if (transfer && api.consumed) {
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (GetFileAttributesExW(source.c_str(),GetFileExInfoStandard,&info))
            transfer->total=(Bytes(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
    }
    vector<BYTE> buffer(probe?4096:131072);
    for (size_t index=0;;++index) {
        if (transfer && transfer->cancelled) return ERROR_CANCELLED;
        EntryInfo* entry{};
        const auto status=api.next(reader.get(),&entry);
        if (status==1) return index?ERROR_SUCCESS:ERROR_NO_MORE_FILES;
        if (status!=0) return ERROR_INVALID_DATA;
        if (api.encrypted(entry)) return ERROR_FILE_ENCRYPTED;
        const auto type=api.type(entry);
        const bool directory=type==0040000;
        if ((!directory && type!=0100000) || api.hardlink(entry)) return ERROR_INVALID_NAME;

        Path relative;
        const auto wide=api.path(entry);
        if (wide) relative=wide;
        if (!wide) {
            // 部分 RAR 条目只提供 UTF-8 名称。
            const auto utf8=api.utf8Path(entry);
            if (!utf8) return ERROR_INVALID_NAME;
            const int length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8,-1,nullptr,0);
            if (!length) return ERROR_INVALID_NAME;
            wstring converted(length,0);
            MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8,-1,converted.data(),length);
            converted.pop_back();
            relative=converted;
        }
        if (relative.has_root_path() || (!directory && !validName(relative.filename().native()))) return ERROR_INVALID_NAME;
        Path output=destination;
        for (const auto& part:directory?relative:relative.parent_path()) {
            if (part.empty() || part==L".") continue;
            if (!validName(part.native())) return ERROR_INVALID_NAME;
            if (probe) continue;
            output/=part;
            if (CreateDirectoryW(output.c_str(),nullptr)) {
                created.push_back({output,true});
                continue;
            }
            const auto error=GetLastError();
            if (error!=ERROR_ALREADY_EXISTS) return error;
            const DWORD attrs=GetFileAttributesW(output.c_str());
            if ((attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=FILE_ATTRIBUTE_DIRECTORY)
                return ERROR_INVALID_NAME;
        }
        if (probe) {
            // 菜单只检查首个文件的数据开头，目录很多时不遍历整个包。
            if (directory && index<31) continue;
            if (directory) return ERROR_SUCCESS;
            return api.read(reader.get(),buffer.data(),buffer.size())<0?ERROR_INVALID_DATA:ERROR_SUCCESS;
        }
        FILETIME modified{};
        if (api.mtime && (!api.hasTime || api.hasTime(entry))) {
            const auto seconds=api.mtime(entry);
            if (seconds>=-11644473600LL && seconds<=253402300799LL) {
                const Bytes ticks=Bytes(seconds+11644473600LL)*10000000+(api.nanos?api.nanos(entry)/100:0);
                modified={DWORD(ticks),DWORD(ticks>>32)};
            }
        }
        if (directory) {
            if (!created.empty() && created.back().path==output) created.back().modified=modified;
            continue;
        }
        transfer->showFile(relative.c_str());
        output/=relative.filename();
        const auto file=CreateFileW(output.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) return GetLastError();
        std::unique_ptr<void,decltype(&CloseHandle)> handle(file,CloseHandle);
        created.push_back({output,false});
        for (;;) {
            if (transfer->cancelled) return ERROR_CANCELLED;
            const auto size=api.read(reader.get(),buffer.data(),buffer.size());
            if (size<0) return ERROR_INVALID_DATA;
            if (!size) break;
            DWORD written;
            if (!WriteFile(file,buffer.data(),DWORD(size),&written,nullptr)) return GetLastError();
            if (written!=DWORD(size)) return ERROR_DISK_FULL;
            if (api.consumed) transfer->bytes=std::max<__int64>(0,api.consumed(reader.get(),-1));
        }
        if (modified.dwHighDateTime || modified.dwLowDateTime) SetFileTime(file,nullptr,nullptr,&modified);
    }
}
}

bool canExtract(const Path& source) {
    vector<CreatedItem> created;
    return readArchive(source,{},created)==ERROR_SUCCESS;
}

Result extractArchive(const Job& job,Transfer& transfer) {
    const auto& source=job.sources.front();
    Path target=job.target;
    for (int number=2;!CreateDirectoryW(target.c_str(),nullptr);++number) {
        const auto error=GetLastError();
        if (error!=ERROR_ALREADY_EXISTS && error!=ERROR_FILE_EXISTS)
            return {Text::ExtractDirError,source,{},error,errorText(error)};
        target=job.target.native()+L" ("+to_wstring(number)+L")";
    }
    vector<CreatedItem> created;
    const auto error=readArchive(source,target,created,&transfer);
    if (!error) {
        for (auto i=created.rbegin();i!=created.rend();++i) {
            if (!i->directory || !i->modified.dwHighDateTime) continue;
            const auto folder=CreateFileW(i->path.c_str(),FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (folder==INVALID_HANDLE_VALUE) continue;
            SetFileTime(folder,nullptr,nullptr,&i->modified);
            CloseHandle(folder);
        }
        return {Text::Completed,source,target};
    }
    // 仅回收本次创建的文件和空目录，不递归删除用户随后放入的内容。
    for (auto i=created.rbegin();i!=created.rend();++i) {
        if (i->directory) RemoveDirectoryW(i->path.c_str());
        if (!i->directory) DeleteFileW(i->path.c_str());
    }
    RemoveDirectoryW(target.c_str());
    if (error==ERROR_CANCELLED) return {Text::ExtractCanceled,source};
    if (error==ERROR_INVALID_NAME) return {Text::UnsupportedLink,source,{}};
    if (error==ERROR_INVALID_DATA) return {Text::InvalidArchive,source,{}};
    if (error==ERROR_FILE_ENCRYPTED) return {Text::Encrypted,source,{}};
    return {Text::Failed,source,{},0,errorText(error)};
}
