#include "ui/glass.h"
#include "ids.h"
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

    __int64 (*size)(EntryInfo*)=archiveFunction<decltype(size)>("archive_entry_size");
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

struct Extracted {
    vector<CreatedItem> items;
    std::map<Path,size_t,PathOrder> folders;
    std::atomic<DWORD> failure=0;
};

struct ArchiveIndex {
    struct Item {
        wstring name;
        Bytes size;
    };
    std::map<Path,vector<Item>> folders;
    std::atomic<DWORD> status=ERROR_IO_PENDING;
    std::atomic_bool cancelled=false;
};

DWORD readArchive(const Path& source,const Path& destination,Extracted& extracted,Transfer* transfer=nullptr,
                  ArchiveIndex* listing=nullptr,const Path& member={},int lane=-1) {
    auto& created=extracted.items;
    const auto name=lower(source.filename().native());
    const char* filter=nullptr;
    if (name.ends_with(L".tar.gz") || name.ends_with(L".tgz")) filter="archive_read_support_filter_gzip";
    if (name.ends_with(L".tar.xz")) filter="archive_read_support_filter_xz";
    if (name.ends_with(L".tar.bz2")) filter="archive_read_support_filter_bzip2";
    if (name.ends_with(L".tar.zst")) filter="archive_read_support_filter_zstd";
    const char* format=nullptr;
    if (name.ends_with(L".zip")) format="archive_read_support_format_zip_seekable";
    if (name.ends_with(L".7z")) format="archive_read_support_format_7zip";
    if (name.ends_with(L".rar")) format="archive_read_support_format_rar";
    if (name.ends_with(L".cab")) format="archive_read_support_format_cab";
    if (name.ends_with(L".tar") || filter) format="archive_read_support_format_tar";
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
    if (filter) {
        const auto enableFilter=archiveFunction<ArchiveApi::Enable>(filter);
        if (!enableFilter || enableFilter(reader.get())!=0) return ERROR_NOT_SUPPORTED;
    }
    if (api.open(reader.get(),source.c_str(),65536)!=0) return ERROR_INVALID_DATA;
    const bool probe=destination.empty();
    const auto prefix=member.native()+L"\\";
    if (transfer && api.consumed && lane<0) {
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (GetFileAttributesExW(source.c_str(),GetFileExInfoStandard,&info))
            transfer->total=(Bytes(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
    }
    Bytes consumed=0;
    vector<BYTE> buffer(probe?4096:131072);
    for (size_t index=0;;++index) {
        if (extracted.failure) return extracted.failure.load();
        if ((transfer && transfer->cancelled) || (listing && listing->cancelled)) return ERROR_CANCELLED;
        EntryInfo* entry{};
        const auto status=api.next(reader.get(),&entry);
        if (status==1) {
            if (!member.empty() && created.empty()) return ERROR_FILE_NOT_FOUND;
            return index?ERROR_SUCCESS:ERROR_NO_MORE_FILES;
        }
        if (status!=0) return ERROR_INVALID_DATA;
        if (lane>=0 && int(index%2)!=lane) continue;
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
        if (listing || !member.empty()) {
            if (std::find(relative.begin(),relative.end(),L"..")!=relative.end()) return ERROR_INVALID_NAME;
            relative=relative.lexically_normal();
            if (!relative.has_filename()) relative=relative.parent_path();
            if (relative==L".") continue;
            if (!member.empty() && relative!=member && !relative.native().starts_with(prefix)) continue;
        }
        std::unique_lock<std::mutex> guard;
        if (lane>=0) guard=std::unique_lock(transfer->lock);
        Path output=destination;
        for (const auto& part:directory?relative:relative.parent_path()) {
            if (part.empty() || part==L".") continue;
            if (!validName(part.native())) return ERROR_INVALID_NAME;
            if (listing) {
                const auto child=output/part;
                if (listing->folders.try_emplace(child).second)
                    listing->folders[output].push_back({part.native(),ULLONG_MAX});
                output=child;
                continue;
            }
            if (probe) continue;
            output/=part;
            if (CreateDirectoryW(output.c_str(),nullptr)) {
                extracted.folders.emplace(output,created.size());
                created.push_back({output,true});
                continue;
            }
            const auto error=GetLastError();
            if (error!=ERROR_ALREADY_EXISTS) return error;
            const DWORD attrs=GetFileAttributesW(output.c_str());
            if ((attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=FILE_ATTRIBUTE_DIRECTORY)
                return ERROR_INVALID_NAME;
        }
        if (listing) {
            if (!directory) {
                const auto length=api.size?api.size(entry):0;
                listing->folders[output].push_back({relative.filename().native(),Bytes(std::max<__int64>(0,length))});
            }
            continue;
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
            const auto found=extracted.folders.find(output);
            if (found!=extracted.folders.end()) created[found->second].modified=modified;
            continue;
        }
        transfer->showFile(relative.c_str());
        output/=relative.filename();
        const auto file=CreateFileW(output.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) return GetLastError();
        std::unique_ptr<void,decltype(&CloseHandle)> handle(file,CloseHandle);
        created.push_back({output,false});
        if (guard.owns_lock()) guard.unlock();
        for (;;) {
            if (extracted.failure) return extracted.failure.load();
            if (transfer->cancelled) return ERROR_CANCELLED;
            const auto size=api.read(reader.get(),buffer.data(),buffer.size());
            if (size<0) return ERROR_INVALID_DATA;
            if (!size) break;
            DWORD written;
            if (!WriteFile(file,buffer.data(),DWORD(size),&written,nullptr)) return GetLastError();
            if (written!=DWORD(size)) return ERROR_DISK_FULL;
            if (api.consumed) {
                const auto position=Bytes(std::max<__int64>(0,api.consumed(reader.get(),-1)));
                if (lane<0) transfer->bytes=position;
                if (lane>=0 && position>consumed) {
                    transfer->bytes+=(position-consumed)/2;
                    consumed=position;
                }
            }
        }
        if (modified.dwHighDateTime || modified.dwLowDateTime) SetFileTime(file,nullptr,nullptr,&modified);
    }
}

struct ArchiveDialog {
    Path source,folder,selected;
    std::shared_ptr<ArchiveIndex> index=std::make_shared<ArchiveIndex>();
    const vector<ArchiveIndex::Item>* rows=nullptr;
    DialogShade shade;

    void showFolder(HWND dialog,Path path) {
        const auto list=GetDlgItem(dialog,ID_ROWS);
        ListView_SetItemCount(list,0);
        folder=std::move(path);
        rows=&index->folders[folder];
        EnableWindow(GetDlgItem(dialog,ID_PARENT),!folder.empty());
        EnableWindow(GetDlgItem(dialog,IDOK),FALSE);
        SetDlgItemTextW(dialog,ID_HINT,(source.filename()/folder).c_str());
        ListView_SetItemCount(list,int(rows->size()));
        if (!rows->empty()) ListView_EnsureVisible(list,0,FALSE);
    }
};

INT_PTR CALLBACK archiveDialog(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_INITDIALOG) {
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        auto& view=*reinterpret_cast<ArchiveDialog*>(l);
        view.shade.open(dialog);
        SetWindowTextW(dialog,view.source.filename().c_str());
        SetDlgItemTextW(dialog,ID_HINT,tr(Text::Reading));
        SetDlgItemTextW(dialog,ID_PARENT,tr(Text::Up));
        SetDlgItemTextW(dialog,IDOK,tr(Text::ExtractSelected));
        SetDlgItemTextW(dialog,ID_EXTRACT_ALL,tr(Text::ExtractTo));
        SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Close));
        for (int id:{ID_PARENT,IDOK,ID_EXTRACT_ALL}) EnableWindow(GetDlgItem(dialog,id),FALSE);
        const auto list=GetDlgItem(dialog,ID_ROWS);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        RECT rect;
        GetClientRect(list,&rect);
        column(list,0,tr(Text::Name),rect.right*3/4);
        column(list,1,tr(Text::Size),rect.right/4-GetSystemMetrics(SM_CXVSCROLL));
        std::thread([index=view.index,source=view.source] {
            Extracted extracted;
            const auto error=readArchive(source,{},extracted,nullptr,index.get());
            if (!error) {
                for (auto& [path,items]:index->folders) {
                    if (index->cancelled) return;
                    std::sort(items.begin(),items.end(),[](const auto& a,const auto& b){
                        if ((a.size==ULLONG_MAX)!=(b.size==ULLONG_MAX)) return a.size==ULLONG_MAX;
                        return StrCmpLogicalW(a.name.c_str(),b.name.c_str())<0;
                    });
                }
            }
            index->status=error;
        }).detach();
        SetTimer(dialog,1,60,nullptr);
        return TRUE;
    }
    auto* view=reinterpret_cast<ArchiveDialog*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if (!view) return FALSE;
    const auto list=GetDlgItem(dialog,ID_ROWS);
    if (msg==WM_TIMER && w==1) {
        const auto error=view->index->status.load();
        if (error==ERROR_IO_PENDING) return TRUE;
        KillTimer(dialog,1);
        if (error) return EndDialog(dialog,IDABORT);
        view->showFolder(dialog,{});
        EnableWindow(GetDlgItem(dialog,ID_EXTRACT_ALL),TRUE);
        return TRUE;
    }
    if (msg==WM_DESTROY) view->index->cancelled=true;
    if (msg==WM_COMMAND) {
        const auto id=LOWORD(w);
        if (id==IDCANCEL || id==ID_EXTRACT_ALL) return EndDialog(dialog,id);
        if (id==ID_PARENT) view->showFolder(dialog,view->folder.parent_path());
        if (id==IDOK) {
            const int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);
            if (row<0) return TRUE;
            view->selected=view->folder/(*view->rows)[row].name;
            return EndDialog(dialog,IDOK);
        }
        return TRUE;
    }
    if (msg!=WM_NOTIFY) return FALSE;
    const auto header=reinterpret_cast<NMHDR*>(l);
    if (header->hwndFrom!=list) return FALSE;
    if (header->code==LVN_GETDISPINFOW) {
        auto& item=reinterpret_cast<NMLVDISPINFOW*>(l)->item;
        if (!(item.mask&LVIF_TEXT)) return FALSE;
        const auto& entry=(*view->rows)[item.iItem];
        const auto text=item.iSubItem?(entry.size==ULLONG_MAX?tr(Text::Folder):formatSize(entry.size)):entry.name;
        lstrcpynW(item.pszText,text.c_str(),item.cchTextMax);
    }
    if (header->code==LVN_ITEMCHANGED || header->code==LVN_ODSTATECHANGED)
        EnableWindow(GetDlgItem(dialog,IDOK),ListView_GetSelectedCount(list)>0);
    if (header->code==NM_DBLCLK || header->code==NM_RETURN) {
        const auto row=ListView_GetNextItem(list,-1,LVNI_SELECTED);
        if (row<0) return TRUE;
        const auto& entry=(*view->rows)[row];
        if (entry.size!=ULLONG_MAX) return SendMessageW(dialog,WM_COMMAND,IDOK,0);
        view->showFolder(dialog,view->folder/entry.name);
    }
    return FALSE;
}
}

bool Window::browseArchive(const Path& source) {
    ArchiveDialog view{source};
    const auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_ARCHIVE),hwnd,
                                      archiveDialog,reinterpret_cast<LPARAM>(&view));
    if (result==IDABORT || result==-1) return false;
    if (result==IDCANCEL) return true;
    const auto parent=chooseFolder(hwnd,tr(Text::ExtractDestination),source.parent_path());
    if (parent.empty()) return true;
    auto name=source.stem();
    if (lower(name.extension().native())==L".tar") name=name.stem();
    if (!validName(name.native())) name=tr(Text::ExtractFiles);
    Job job{Extract,{source},parent/name};
    job.archiveMember=std::move(view.selected);
    queue(std::move(job));
    return true;
}

bool canExtract(const Path& source) {
    Extracted extracted;
    return readArchive(source,{},extracted)==ERROR_SUCCESS;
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
    Extracted extracted;
    auto& created=extracted.items;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    const bool candidate=job.archiveMember.empty() && !_wcsicmp(source.extension().c_str(),L".zip") &&
        GetFileAttributesExW(source.c_str(),GetFileExInfoStandard,&info) &&
        (info.nFileSizeHigh || info.nFileSizeLow>=1024*1024) &&
        GetDriveTypeW(source.root_path().c_str())==DRIVE_FIXED && lowSeekCost(source.root_path()) &&
        GetDriveTypeW(target.root_path().c_str())==DRIVE_FIXED && lowSeekCost(target.root_path());
    const auto locked=candidate?CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr)
                               :INVALID_HANDLE_VALUE;
    DWORD error=0;
    if (locked==INVALID_HANDLE_VALUE) error=readArchive(source,target,extracted,&transfer,nullptr,job.archiveMember);
    if (locked!=INVALID_HANDLE_VALUE) {
        const std::unique_ptr<void,decltype(&CloseHandle)> archive(locked,CloseHandle);
        transfer.total=(Bytes(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
        const auto extract=[&](int lane) {
            const auto result=readArchive(source,target,extracted,&transfer,nullptr,{},lane);
            DWORD success=0;
            if (result) extracted.failure.compare_exchange_strong(success,result);
        };
        std::jthread worker(extract,1);
        extract(0);
        worker.join();
        error=extracted.failure;
        if (!error) transfer.bytes=transfer.total.load();
    }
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
