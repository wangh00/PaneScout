#include "ui/window.h"
#include "filesystem/remote.h"
#include "filesystem/watch.h"
#include <wrl.h>
#include <sherrors.h>
#include <wnnc.h>
#include <winioctl.h>
#include <winnetwk.h>
#include <unordered_map>
#include <optional>

using namespace Microsoft::WRL;

bool Transfer::progress(Bytes value) {
    const auto speed=limit.load();
    if (!speed) {
        bytes=value;
        return proceed();
    }
    const auto previous=bytes.exchange(value);
    if (value<=previous) return proceed();
    const auto start=GetTickCount64();
    if (lastLimit!=speed || start>deadline+1000) {
        deadline=start;
        remainder=0;
        lastLimit=speed;
    }
    const auto cost=(value-previous)*1000+remainder;
    deadline+=cost/speed;
    remainder=cost%speed;
    while (proceed() && limit==speed) {
        const auto now=GetTickCount64();
        if (now>=deadline) break;
        Sleep(DWORD(std::min<ULONGLONG>(30,deadline-now)));
    }
    return !cancelled;
}

void Transfer::showFile(LPCWSTR path) {
    std::lock_guard guard(progressLock);
    currentFile=PathFindFileNameW(path);
}

class Progress final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IFileOperationProgressSink> {
    HWND hwnd;
    Transfer& transfer;
    Result& result;
    bool permanent;
    bool reported = false;
    bool observer;
    ULONGLONG lastName=0;
public:
    Progress(HWND window, Transfer& task, Result& row,bool erase,bool observe=false)
        : hwnd(window),transfer(task),result(row),permanent(erase),observer(observe) {}

    HRESULT record(HRESULT code, IShellItem* output) {
        if (observer || reported) return S_OK;
        reported=true;
        result.state=Text::Skipped;
        if (FAILED(code)) {
            result.state=Text::Failed;
            result.detail=errorText(code);
        }
        if ((FAILED(code) && transfer.cancelled) || code==COPYENGINE_E_USER_CANCELLED || code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            result.state=Text::Cancelled;
            result.detail.clear();
        }
        if (code==S_OK || code==COPYENGINE_S_KEEP_BOTH || code==COPYENGINE_S_MERGE ||
            (code==COPYENGINE_S_DONT_PROCESS_CHILDREN && (output || result.recycled || permanent)))
            result.state=Text::Completed;
        if (result.state==Text::Completed || code==COPYENGINE_S_NOT_HANDLED) {
            PWSTR path{};
            if (output && SUCCEEDED(output->GetDisplayName(SIGDN_FILESYSPATH,&path))) {
                result.actual=path;
                CoTaskMemFree(path);
            }
        }
        const auto count=++transfer.done;
        if (count==1 || count%16==0) PostMessageW(hwnd,TransferProgress,0,0);
        return S_OK;
    }
    IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override {
        if (!transfer.proceed()) return E_ABORT;
        if (permanent || (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE)) return S_OK;
        result.state=Text::RecycleFailed;
        reported=true;
        return E_ABORT;
    }
    IFACEMETHODIMP PostDeleteItem(DWORD,IShellItem*,HRESULT code,IShellItem* deleted) override {
        PIDLIST_ABSOLUTE id{};
        if (deleted && SUCCEEDED(SHGetIDListFromObject(deleted,&id)))
            result.recycled.reset(static_cast<ITEMIDLIST*>(static_cast<void*>(id)),CoTaskMemFree);
        return record(code,nullptr);
    }
    IFACEMETHODIMP PostCopyItem(DWORD,IShellItem*,IShellItem*,LPCWSTR,HRESULT code,IShellItem* output) override {
        return record(code,output);
    }
    IFACEMETHODIMP PostMoveItem(DWORD,IShellItem*,IShellItem*,LPCWSTR,HRESULT code,IShellItem* output) override {
        return record(code,output);
    }
    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD,IShellItem*,LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD,IShellItem*,LPCWSTR,HRESULT,IShellItem*) override { return S_OK; }
    HRESULT starting(IShellItem* item) {
        PWSTR name{};
        const auto now=GetTickCount64();
        if (observer && now-lastName>=80 && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY,&name))) {
            lastName=now;
            transfer.showFile(name);
            CoTaskMemFree(name);
        }
        return transfer.proceed()?S_OK:E_ABORT;
    }
    IFACEMETHODIMP PreMoveItem(DWORD,IShellItem* item,IShellItem*,LPCWSTR) override {
        return starting(item);
    }
    IFACEMETHODIMP PreCopyItem(DWORD,IShellItem* item,IShellItem*,LPCWSTR) override {
        return starting(item);
    }
    IFACEMETHODIMP PreNewItem(DWORD,IShellItem*,LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD,IShellItem*,LPCWSTR,LPCWSTR,DWORD,HRESULT,IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT total,UINT completed) override {
        transfer.work=total;
        transfer.completedWork=completed;
        return transfer.proceed()?S_OK:E_ABORT;
    }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }
};

static bool captureCreated(const Path& path,Change& change,Transfer* task=nullptr) {
    BY_HANDLE_FILE_INFORMATION attributes;
    if (!identity(path,change.volume,change.id,&attributes)) return false;
    change.directory=(attributes.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
    change.before=path;
    change.written=attributes.ftLastWriteTime;
    if (!change.directory || !task) return true;
    if (attributes.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) return false;
    // Newly created directories start empty. Copies and restores need a snapshot of nested changes.
    vector<Path> pending{path};
    while (!pending.empty()) {
        const auto folder=std::move(pending.back());
        pending.pop_back();
        WIN32_FIND_DATAW item;
        const auto handle=FindFirstFileExW((folder/L"*").c_str(),FindExInfoBasic,&item,
                                           FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
        if (handle==INVALID_HANDLE_VALUE) return false;
        const auto close=[](HANDLE find){FindClose(find);};
        const std::unique_ptr<void,decltype(close)> find(handle,close);
        const auto parent=std::hash<Path>{}(folder);
        do {
            if (!task->proceed()) return false;
            if (!wcscmp(item.cFileName,L".") || !wcscmp(item.cFileName,L"..")) continue;
            const auto flags=item.dwFileAttributes;
            if ((flags&FILE_ATTRIBUTE_DIRECTORY) && !(flags&FILE_ATTRIBUTE_REPARSE_POINT))
                pending.push_back(folder/item.cFileName);
            Bytes stamp=parent;
            const auto add=[&](Bytes value){stamp=(stamp^value)*1099511628211ULL;};
            add(std::hash<std::wstring_view>{}(item.cFileName));
            add(flags);
            add((Bytes(item.nFileSizeHigh)<<32)|item.nFileSizeLow);
            add((Bytes(item.ftLastWriteTime.dwHighDateTime)<<32)|item.ftLastWriteTime.dwLowDateTime);
            add((Bytes(item.ftCreationTime.dwHighDateTime)<<32)|item.ftCreationTime.dwLowDateTime);
            change.contents+=stamp;
        } while (FindNextFileW(handle,&item));
        if (GetLastError()!=ERROR_NO_MORE_FILES) return false;
    }
    return true;
}

constexpr DWORD specialFiles=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_ENCRYPTED|FILE_ATTRIBUTE_OFFLINE|
    FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;


static HRESULT perform(HWND hwnd,const Job& job,Transfer& transfer,bool duplicate) {
    ComPtr<IFileOperation> operation;
    auto hr=CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&operation));
    if (FAILED(hr)) return hr;
    operation->SetOwnerWindow(hwnd);
    const bool recycle=job.action==Recycle;
    DWORD flags=recycle ? FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING : FOF_NOCONFIRMMKDIR;
    const bool localRecycle=recycle && !job.playback && GetDriveTypeW(job.sources.front().root_path().c_str())==DRIVE_FIXED &&
        std::ranges::all_of(job.sources,[&](const Path& source) {
            return source.has_filename() && source.root_name()==job.sources.front().root_name() &&
                !(GetFileAttributesW(source.c_str())&(specialFiles|FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_READONLY));
        });
    if (localRecycle) flags|=FOF_SILENT|FOF_NORECURSION;
    if (duplicate) flags|=FOF_RENAMEONCOLLISION;
    hr=operation->SetOperationFlags(flags);
    if (FAILED(hr)) return hr;
    ComPtr<IShellItem> target;
    ComPtr<IShellItem> recycleParent;
    const auto parent=localRecycle?job.sources.front().parent_path():Path{};
    if (localRecycle && job.sources.size()>1)
        SHCreateItemFromParsingName(parent.c_str(),nullptr,IID_PPV_ARGS(&recycleParent));
    const bool deleting=recycle || job.action==PermanentDelete;
    if (!deleting && job.action!=Restore) {
        hr=SHCreateItemFromParsingName(job.target.c_str(),nullptr,IID_PPV_ARGS(&target));
        if (FAILED(hr)) return hr;
    }
    for (size_t i=0;i<transfer.results.size();++i) {
        if (transfer.cancelled) return COPYENGINE_E_USER_CANCELLED;
        auto& row=transfer.results[i];
        if (row.state!=Text::NotRun) continue;
        ComPtr<IShellItem> source;
        if (recycle && job.playback) {
            const auto& expected=job.expected[i];
            Change now;
            if (!captureCreated(row.source,now,&transfer) || now.volume!=expected.volume || now.id!=expected.id ||
                now.directory!=expected.directory || now.contents!=expected.contents ||
                (!now.directory && CompareFileTime(&now.written,&expected.written)!=0)) {
                if (transfer.cancelled) return COPYENGINE_E_USER_CANCELLED;
                row.state=Text::SourceChanged;
                if (expected.directory) row.detail=tr(Text::FolderChangedSkip);
                continue;
            }
        }
        if (job.action==Restore) {
            if (GetFileAttributesW(row.source.c_str())!=INVALID_FILE_ATTRIBUTES) {
                row.state=Text::NameTaken;
                continue;
            }
            target.Reset();
            hr=SHCreateItemFromParsingName(row.source.parent_path().c_str(),nullptr,IID_PPV_ARGS(&target));
            if (SUCCEEDED(hr)) hr=SHCreateItemFromIDList(job.expected[i].recycled.get(),IID_PPV_ARGS(&source));
        }
        if (recycleParent && row.source.parent_path()==parent)
            SHCreateItemFromRelativeName(recycleParent.Get(),row.source.filename().c_str(),nullptr,IID_PPV_ARGS(&source));
        if (!source && job.action!=Restore)
            hr=SHCreateItemFromParsingName(row.source.c_str(),nullptr,IID_PPV_ARGS(&source));
        if (FAILED(hr)) {
            row.state=Text::Failed;
            row.detail=errorText(hr);
            continue;
        }
        auto sink=Make<Progress>(hwnd,transfer,row,job.action==PermanentDelete);
        if (job.action==Restore) hr=operation->MoveItem(source.Get(),target.Get(),row.source.filename().c_str(),sink.Get());
        if (deleting) hr=operation->DeleteItem(source.Get(),sink.Get());
        if (job.action==Copy) hr=operation->CopyItem(source.Get(),target.Get(),nullptr,sink.Get());
        if (job.action==Cut) hr=operation->MoveItem(source.Get(),target.Get(),nullptr,sink.Get());
        if (FAILED(hr)) {
            row.state=Text::Failed;
            row.detail=errorText(hr);
        }
    }
    DWORD cookie=0;
    if (job.action==Copy || job.action==Cut) {
        auto observer=Make<Progress>(hwnd,transfer,transfer.results.front(),false,true);
        operation->Advise(observer.Get(),&cookie);
    }
    hr=operation->PerformOperations();
    if (cookie) operation->Unadvise(cookie);
    BOOL aborted=FALSE;
    operation->GetAnyOperationsAborted(&aborted);
    return aborted?COPYENGINE_E_USER_CANCELLED:hr;
}

const Path& systemTar() {
    static const Path tar=[] {
        WCHAR directory[MAX_PATH];
        const UINT length=GetSystemDirectoryW(directory,ARRAYSIZE(directory));
        if (!length || length>=ARRAYSIZE(directory)) return Path{};
        const Path path=Path(directory)/L"tar.exe";
        return GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES?Path{}:path;
    }();
    return tar;
}

static Result compressZip(const Job& job,Transfer& transfer) {
    const auto& first=job.sources.front();
    const auto& tar=systemTar();
    wstring arguments=L"tar.exe --format zip --options zip:hdrcharset=UTF-8 -b 1 -cf - --";
    Path directory;
    if (const auto duplicate=duplicateArchiveName(job.sources);!duplicate.empty())
        return {Text::ZipDuplicates,duplicate,{}};
    for (const auto& source:job.sources) {
        if (transfer.cancelled) return {Text::ZipCanceled,first};
        const auto name=source.filename().native();
        if (directory!=source.parent_path()) {
            directory=source.parent_path();
            arguments+=L" -C \""+directory.native()+L"\\.\"";
        }
        // tar 在 -- 之后仍将 @ 和 -C 识别为指令。
        arguments+=L" \"";
        if (name.starts_with(L'@') || name.starts_with(L'-')) arguments+=L"./";
        arguments+=name+L"\"";
    }
    if (arguments.size()>=32767) return {Text::ZipLongNames,first,{}};

    // 只把新建的 ZIP 句柄作为标准输出交给系统 tar，不覆盖原文件，也不落地中间副本。
    SECURITY_ATTRIBUTES security{sizeof(security),nullptr,TRUE};
    Path target=job.target;
    HANDLE output;
    for (int number=2;;++number) {
        output=CreateFileW(target.c_str(),GENERIC_WRITE|DELETE,0,&security,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (output!=INVALID_HANDLE_VALUE) break;
        const auto error=GetLastError();
        if (error!=ERROR_FILE_EXISTS && error!=ERROR_ALREADY_EXISTS)
            return {Text::ZipError,first,{},error,errorText(error)};
        target=job.target.parent_path()/(job.target.stem().native()+L" ("+to_wstring(number)+L").zip");
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdOutput=output;
    SIZE_T bytes=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
    vector<BYTE> storage(bytes);
    startup.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    const bool initialized=InitializeProcThreadAttributeList(startup.lpAttributeList,1,0,&bytes);
    PROCESS_INFORMATION process{};
    const bool started=initialized &&
        UpdateProcThreadAttribute(startup.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,&output,sizeof(output),nullptr,nullptr) &&
        CreateProcessW(tar.c_str(),arguments.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,
                       nullptr,tar.parent_path().c_str(),&startup.StartupInfo,&process);
    const auto error=started?ERROR_SUCCESS:GetLastError();
    if (initialized) DeleteProcThreadAttributeList(startup.lpAttributeList);
    DWORD code=1;
    if (started) {
        CloseHandle(process.hThread);
        while (WaitForSingleObject(process.hProcess,120)==WAIT_TIMEOUT) {
            LARGE_INTEGER size{};
            if (GetFileSizeEx(output,&size)) transfer.bytes=size.QuadPart;
            if (!transfer.cancelled) continue;
            TerminateProcess(process.hProcess,ERROR_CANCELLED);
            WaitForSingleObject(process.hProcess,INFINITE);
            break;
        }
        GetExitCodeProcess(process.hProcess,&code);
        CloseHandle(process.hProcess);
    }
    if (code!=0) {
        FILE_DISPOSITION_INFO discard{TRUE};
        SetFileInformationByHandle(output,FileDispositionInfo,&discard,sizeof(discard));
        CloseHandle(output);
        if (transfer.cancelled) return {Text::ZipCanceled,first};
        if (!started) return {Text::Failed,tar,{},0,errorText(error)};
        return {Text::CompressionError,first,{}};
    }
    CloseHandle(output);
    return {Text::Completed,first,target};
}

static HRESULT makeShortcut(const Path& source,const Path& directory,Path& actual) {
    ComPtr<IShellLinkW> link;
    auto hr=CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link));
    if (FAILED(hr)) return hr;
    hr=link->SetPath(source.c_str());
    if (FAILED(hr)) return hr;
    link->SetWorkingDirectory(source.parent_path().c_str());
    ComPtr<IPersistStream> persist;
    hr=link.As(&persist);
    if (FAILED(hr)) return hr;
    const auto name=source.filename().native();
    ComPtr<IStream> file;
    for (int number=1;;++number) {
        const auto suffix=number==1?L"":L" ("+to_wstring(number)+L")";
        const auto path=directory/(name+suffix+L".lnk");
        hr=SHCreateStreamOnFileEx(path.c_str(),STGM_WRITE|STGM_SHARE_EXCLUSIVE,FILE_ATTRIBUTE_NORMAL,TRUE,nullptr,&file);
        if (hr==STG_E_FILEALREADYEXISTS || hr==HRESULT_FROM_WIN32(ERROR_FILE_EXISTS)) continue;
        if (FAILED(hr)) return hr;
        hr=persist->Save(file.Get(),TRUE);
        if (SUCCEEDED(hr)) hr=file->Commit(STGC_DEFAULT);
        file.Reset();
        if (FAILED(hr)) DeleteFileW(path.c_str());
        if (SUCCEEDED(hr)) actual=path;
        return hr;
    }
}

struct CopyProgress {
    Transfer& transfer;
    Bytes previous=0;
};

static DWORD CALLBACK copyProgress(LARGE_INTEGER,LARGE_INTEGER transferred,LARGE_INTEGER,LARGE_INTEGER,
                                   DWORD,DWORD,HANDLE,HANDLE,LPVOID context) {
    auto& copy=*static_cast<CopyProgress*>(context);
    const auto delta=Bytes(transferred.QuadPart)-copy.previous;
    copy.previous=transferred.QuadPart;
    std::lock_guard guard(copy.transfer.lock);
    return copy.transfer.progress(copy.transfer.bytes+delta)?PROGRESS_CONTINUE:PROGRESS_CANCEL;
}

static DWORD transferFile(const Path& source,const Path& target,bool move,Transfer& transfer,Bytes networkSize) {
    transfer.showFile(source.c_str());
    CopyProgress progress{transfer};
    if (!move) {
        DWORD flags=COPY_FILE_FAIL_IF_EXISTS;
        if (networkSize>=16*1024*1024) {
            static const bool compression=[] {
                OSVERSIONINFOEXW version{sizeof(version)};
                version.dwBuildNumber=18362;
                return VerifyVersionInfoW(&version,VER_BUILDNUMBER,VerSetConditionMask(0,VER_BUILDNUMBER,VER_GREATER_EQUAL));
            }();
            if (compression && PathMatchSpecW(source.c_str(),L"*.log;*.txt;*.xml;*.json;*.csv;*.sql;*.bak;*.tar;*.dmp;*.vhd;*.vhdx;*.raw"))
                flags|=COPY_FILE_REQUEST_COMPRESSED_TRAFFIC;
        }
        if (CopyFileExW(source.c_str(),target.c_str(),copyProgress,&progress,nullptr,flags))
            return ERROR_SUCCESS;
        return GetLastError();
    }
    if (!MoveFileWithProgressW(source.c_str(),target.c_str(),copyProgress,&progress,MOVEFILE_COPY_ALLOWED))
        return GetLastError();
    // A cross-volume move can report success even when Windows couldn't delete the source.
    if (GetFileAttributesW(source.c_str())!=INVALID_FILE_ATTRIBUTES) return ERROR_ACCESS_DENIED;
    const auto error=GetLastError();
    return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND?ERROR_SUCCESS:error;
}

enum class FileBatch { Sequential, Local, Smb, Purge };

static void runFileWorkers(size_t count,FileBatch batch,Transfer& transfer,const std::function<bool(size_t)>& process) {
    if (count<8 || batch==FileBatch::Sequential || (batch!=FileBatch::Purge && transfer.limit)) {
        for (size_t i=0;i<count && transfer.proceed();++i)
            if (!process(i)) return;
        return;
    }
    // Probe the share in growing batches. Local SSD copies keep their fixed worker count.
    const bool adaptive=batch==FileBatch::Smb || batch==FileBatch::Purge;
    size_t workers=adaptive?2:3;
    size_t step=adaptive?24:count;
    double previous=0;
    for (size_t start=0;start<count;) {
        const auto end=std::min(start+step,count);
        std::atomic_size_t next=start;
        std::atomic_bool stop=false;
        const auto work=[&] {
            while (!stop && transfer.proceed()) {
                const auto index=next.fetch_add(1);
                if (index>=end) break;
                if (!process(index)) stop=true;
            }
        };
        const auto begin=std::chrono::steady_clock::now();
        {
            std::jthread threads[5];
            const size_t active=batch!=FileBatch::Purge && transfer.limit?1:std::min(end-start,workers);
            for (size_t i=1;i<active;++i) threads[i-1]=std::jthread(work);
            work();
        }
        if (stop || transfer.cancelled || end==count) return;
        const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
        const auto rate=double(end-start)/elapsed;
        if (rate>previous*1.10) workers=std::min<size_t>(6,workers+1);
        if (rate<previous*0.90) workers=std::max<size_t>(1,workers-1);
        previous=rate;
        start=end;
        step=std::min<size_t>(step*2,192);
    }
}

static HRESULT copyFiles(const Job& job,Transfer& transfer,FileBatch batch,const vector<Bytes>& networkSizes) {
    std::atomic_bool denied=false;
    const auto copy=[&](size_t index) {
        auto& row=transfer.results[index];
        if (row.state!=Text::NotRun) return true;
        const auto target=job.target/row.source.filename();
        const auto size=networkSizes.empty()?0:networkSizes[index];
        const auto error=transferFile(row.source,target,job.action==Cut,transfer,size);
        if (!error) {
            ++transfer.completedWork;
            row.actual=target;
            row.state=Text::Completed;
            ++transfer.done;
            return true;
        }
        if (transfer.cancelled) return false;
        if (error==ERROR_ACCESS_DENIED && GetFileAttributesW(target.c_str())==INVALID_FILE_ATTRIBUTES) {
            denied=true;
            return false;
        }
        row.state=Text::Failed;
        row.detail=errorText(error);
        ++transfer.completedWork;
        ++transfer.done;
        return true;
    };
    const bool groupSmallFiles=batch==FileBatch::Smb && networkSizes.size()>=8 && !transfer.limit;
    if (groupSmallFiles) {
        vector<size_t> smallItems;
        for (size_t i=0;i<networkSizes.size();++i)
            if (networkSizes[i]<=1024*1024 && transfer.results[i].state==Text::NotRun) smallItems.push_back(i);
        runFileWorkers(smallItems.size(),batch,transfer,[&](size_t i){return copy(smallItems[i]);});
        for (size_t i=0;i<networkSizes.size() && !denied && transfer.proceed();++i)
            if (networkSizes[i]>1024*1024 && !copy(i)) break;
    }
    if (!groupSmallFiles) runFileWorkers(transfer.results.size(),batch,transfer,copy);
    if (transfer.cancelled) return COPYENGINE_E_USER_CANCELLED;
    return denied?E_ACCESSDENIED:S_OK;
}

static std::optional<DWORD> transferTree(const Path& source,const Path& target,bool move,FileBatch batch,Transfer& transfer) {
    struct Folder { Path relative; FILETIME modified; };
    struct File { size_t parent; wstring name; Bytes size; };
    vector<Folder> folders;
    vector<File> files;
    std::error_code ec;
    const auto root=std::filesystem::canonical(source,ec);
    if (ec) return std::nullopt;
    const bool purge=batch==FileBatch::Purge;
    if (purge && root==root.root_path()) return std::nullopt;
    if (!purge) {
        const auto parent=std::filesystem::canonical(target.parent_path(),ec);
        if (ec || under(parent,root)) return std::nullopt;
    }
    vector<std::unique_ptr<void,decltype(&CloseHandle)>> held;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(source.c_str(),GetFileExInfoStandard,&info)) return std::nullopt;
    folders.push_back({{},info.ftLastWriteTime});
    Bytes total=0;
    const DWORD excluded=specialFiles|FILE_ATTRIBUTE_SYSTEM|((move || purge)?FILE_ATTRIBUTE_READONLY:0);
    // Finish checking the tree before creating anything so Shell can handle special items intact.
    for (size_t i=0;i<folders.size();++i) {
        const auto path=i?source/folders[i].relative:source;
        if (purge) {
            if (held.size()>=4096) return std::nullopt;
            const auto handle=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (handle==INVALID_HANDLE_VALUE) return std::nullopt;
            held.emplace_back(handle,CloseHandle);
            FILE_ATTRIBUTE_TAG_INFO tag{};
            if (!GetFileInformationByHandleEx(handle,FileAttributeTagInfo,&tag,sizeof(tag)) ||
                (tag.FileAttributes&excluded)) return std::nullopt;
        }
        WIN32_FIND_DATAW item;
        const auto handle=FindFirstFileExW((path/L"*").c_str(),FindExInfoBasic,&item,
                                           FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
        if (handle==INVALID_HANDLE_VALUE) return std::nullopt;
        const auto close=[](HANDLE find){FindClose(find);};
        const std::unique_ptr<void,decltype(close)> find(handle,close);
        do {
            if (!transfer.proceed()) return ERROR_CANCELLED;
            if (!wcscmp(item.cFileName,L".") || !wcscmp(item.cFileName,L"..")) continue;
            if (item.dwFileAttributes&excluded || (purge && !validName(item.cFileName))) return std::nullopt;
            if (item.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) {
                folders.push_back({folders[i].relative/item.cFileName,item.ftLastWriteTime});
                continue;
            }
            const Bytes size=(Bytes(item.nFileSizeHigh)<<32)|item.nFileSizeLow;
            total+=size;
            files.push_back({i,item.cFileName,size});
        } while (FindNextFileW(handle,&item));
        if (GetLastError()!=ERROR_NO_MORE_FILES) return std::nullopt;
    }

    if (!transfer.proceed()) return ERROR_CANCELLED;
    if (purge) {
        const bool showTree=transfer.results.size()==1;
        if (showTree) transfer.work=unsigned(files.size()+folders.size());
        std::atomic<DWORD> failure=0;
        runFileWorkers(files.size(),batch,transfer,[&](size_t index) {
            const auto& file=files[index];
            const auto path=source/folders[file.parent].relative/file.name;
            if (DeleteFileW(path.c_str())) {
                if (showTree) ++transfer.completedWork;
                return true;
            }
            failure=GetLastError();
            return false;
        });
        if (failure) return failure.load();
        while (!held.empty()) {
            if (!transfer.proceed()) return ERROR_CANCELLED;
            held.pop_back();
            const auto path=held.empty()?source:source/folders[held.size()].relative;
            if (!RemoveDirectoryW(path.c_str())) return GetLastError();
            if (showTree) ++transfer.completedWork;
        }
        return ERROR_SUCCESS;
    }
    if (!CreateDirectoryExW(source.c_str(),target.c_str(),nullptr)) return std::nullopt;
    if (transfer.results.size()==1) transfer.total=total;
    for (size_t i=1;i<folders.size();++i) {
        if (!transfer.proceed()) return ERROR_CANCELLED;
        const auto& relative=folders[i].relative;
        if (!CreateDirectoryExW((source/relative).c_str(),(target/relative).c_str(),nullptr))
            return GetLastError();
    }
    vector<size_t> order;
    if (batch!=FileBatch::Sequential && !transfer.limit && files.size()>=8 && folders.size()>1) {
        struct Range { size_t next,end; };
        vector<Range> active;
        for (size_t i=0;i<files.size();) {
            const auto start=i++;
            while (i<files.size() && files[i].parent==files[start].parent) ++i;
            active.push_back({start,i});
        }
        order.reserve(files.size());
        while (!active.empty()) {
            size_t remaining=0;
            for (auto range:active) {
                while (range.next<range.end) {
                    const auto index=range.next++;
                    if (files[index].size>1024*1024) continue;
                    order.push_back(index);
                    break;
                }
                if (range.next!=range.end) active[remaining++]=range;
            }
            active.resize(remaining);
        }
    }
    const auto split=batch==FileBatch::Sequential || transfer.limit || !order.empty()?files.begin():
        std::partition(files.begin(),files.end(),[](const File& file){return file.size<=1024*1024;});
    const size_t smallCount=order.empty()?size_t(split-files.begin()):order.size();
    if (!order.empty())
        for (size_t i=0;i<files.size();++i)
            if (files[i].size>1024*1024) order.push_back(i);
    std::atomic<DWORD> error=ERROR_SUCCESS;
    const auto copy=[&](size_t index) {
        const auto& file=files[order.empty()?index:order[index]];
        const auto relative=folders[file.parent].relative/file.name;
        const auto code=transferFile(source/relative,target/relative,move,transfer,batch==FileBatch::Smb?file.size:0);
        if (code) error=code;
        return code==ERROR_SUCCESS;
    };
    runFileWorkers(smallCount,batch,transfer,copy);
    for (size_t i=smallCount;i<files.size() && !error && transfer.proceed();++i) copy(i);
    if (error) return error.load();
    const auto finishFolder=[&](size_t index) {
        const auto& folder=folders[folders.size()-1-index];
        const auto output=folder.relative.empty()?target:target/folder.relative;
        const auto directory=CreateFileW(output.c_str(),FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (directory==INVALID_HANDLE_VALUE) {
            error=GetLastError();
            return false;
        }
        if (!SetFileTime(directory,nullptr,nullptr,&folder.modified)) error=GetLastError();
        CloseHandle(directory);
        if (error || !move) return !error;
        const auto input=folder.relative.empty()?source:source/folder.relative;
        if (!RemoveDirectoryW(input.c_str())) error=GetLastError();
        return !error;
    };
    const auto finishBatch=batch==FileBatch::Smb && !move?FileBatch::Smb:FileBatch::Sequential;
    runFileWorkers(folders.size(),finishBatch,transfer,finishFolder);
    return transfer.cancelled?ERROR_CANCELLED:error.load();
}

static DWORD syncItem(const Job& job,size_t index,Transfer& transfer,Result& row) {
    const auto& item=job.sync->items[index];
    const auto relative=row.source.lexically_relative(job.sync->root);
    const auto target=job.target/relative;
    constexpr DWORD skip=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|
                         FILE_ATTRIBUTE_RECALL_ON_OPEN|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    const auto matches=[&](const Path& path,Bytes size,FILETIME modified) {
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&data) || (data.dwFileAttributes&skip)) return false;
        if (data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) return item.directory;
        return !item.directory && ((Bytes(data.nFileSizeHigh)<<32)|data.nFileSizeLow)==size &&
               !CompareFileTime(&data.ftLastWriteTime,&modified);
    };
    auto sourceParent=job.sync->root;
    auto targetParent=job.target;
    for (const auto& part:relative.parent_path()) {
        sourceParent/=part;
        targetParent/=part;
        const auto sourceFlags=GetFileAttributesW(sourceParent.c_str());
        if ((sourceFlags&(skip|FILE_ATTRIBUTE_DIRECTORY))!=FILE_ATTRIBUTE_DIRECTORY) return ERROR_FILE_INVALID;
        const auto flags=GetFileAttributesW(targetParent.c_str());
        if (flags==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND) {
            if (!CreateDirectoryW(targetParent.c_str(),nullptr)) return GetLastError();
            continue;
        }
        if ((flags&(skip|FILE_ATTRIBUTE_DIRECTORY))!=FILE_ATTRIBUTE_DIRECTORY) return ERROR_FILE_INVALID;
    }
    if (!matches(row.source,item.size,item.modified)) return ERROR_FILE_INVALID;
    if (item.directory) {
        if (!CreateDirectoryW(target.c_str(),nullptr)) return GetLastError();
        row.actual=target;
        return ERROR_SUCCESS;
    }
    GUID guid;
    const auto status=CoCreateGuid(&guid);
    if (FAILED(status)) return HRESULT_CODE(status);
    wchar_t key[40];
    StringFromGUID2(guid,key,40);
    const auto pending=targetParent/(wstring(key)+L".tmp");
    CopyProgress progress{transfer};
    if (!CopyFileExW(row.source.c_str(),pending.c_str(),copyProgress,&progress,nullptr,COPY_FILE_FAIL_IF_EXISTS))
        return GetLastError();
    // Commit only a complete copy. A file created after comparison must never be overwritten.
    const bool unchanged=matches(row.source,item.size,item.modified) &&
        (!item.replace || matches(target,item.oldSize,item.oldModified));
    if (!transfer.cancelled && unchanged && MoveFileExW(pending.c_str(),target.c_str(),item.replace?MOVEFILE_REPLACE_EXISTING:0)) {
        row.actual=target;
        return ERROR_SUCCESS;
    }
    const auto error=unchanged?GetLastError():ERROR_FILE_INVALID;
    SetFileAttributesW(pending.c_str(),FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(pending.c_str());
    return transfer.cancelled?ERROR_CANCELLED:error;
}

void Job::paths(const std::function<void(const Path&,bool)>& visit) const {
    if (sync) {
        visit(sync->root,false);
        return visit(target,true);
    }
    const bool writes=action==Cut || action==Recycle || action==PermanentDelete || action==NewFolder ||
                      action==Restore || action==Rename || action==NewFile || action==DriveEject;
    for (const auto& source:sources) {
        if (!attachments) visit(source,writes);
        if (action==Copy || action==Cut) visit(target/source.filename(),true);
        if (action==Shortcut) visit(target/(source.filename().native()+L".lnk"),true);
    }
    if (action==CompressZip || action==Extract || (action==Rename && isRemote(target))) visit(target,true);
}

std::shared_ptr<void> Job::reserve() const {
    enum Access { Read=1, Write=2, ChildWrite=4 };
    std::unordered_map<size_t,unsigned> claims;
    paths([&](const Path& path,bool write) {
        auto name=lower(path.lexically_normal().native());
        while (name.size()>3 && name.back()==L'\\') name.pop_back();
        std::wstring_view part=name;
        const auto key=[&]{return std::hash<std::wstring_view>{}(part)&0x1fffffffffffffffULL;};
        claims[key()]|=write?Write:Read;
        while (part.size()>3) {
            const auto end=part.rfind(L'\\');
            if (end==part.npos || end<2) break;
            part=part.substr(0,end==2?3:end);
            claims[key()]|=write?ChildWrite:0;
        }
    });
    // The file remains empty. Closing its handle releases all byte-range locks, including on process exit.
    const auto handle=CreateFileW((Window::data/L"Operations.lock").c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (handle==INVALID_HANDLE_VALUE) return {};
    std::shared_ptr<void> file(handle,CloseHandle);
    const auto gate=CreateMutexW(nullptr,FALSE,L"Local\\Wclar.FileTasks");
    if (!gate) return {};
    const std::shared_ptr<void> close(gate,CloseHandle);
    const auto wait=WaitForSingleObject(gate,1500);
    if (wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED) return {};
    const std::unique_ptr<void,decltype(&ReleaseMutex)> unlock(gate,ReleaseMutex);
    const auto lock=[&](Bytes offset,bool exclusive,bool probe=false) {
        OVERLAPPED at{};
        at.Offset=DWORD(offset);
        at.OffsetHigh=DWORD(offset>>32);
        const DWORD flags=LOCKFILE_FAIL_IMMEDIATELY|(exclusive?LOCKFILE_EXCLUSIVE_LOCK:0);
        if (!LockFileEx(handle,flags,0,1,0,&at)) return false;
        return !probe || UnlockFileEx(handle,0,1,0,&at);
    };
    for (const auto& [key,bits]:claims) {
        const auto base=key*3;
        if (!lock(base,bits&Write)) return {};
        if (bits&Write) continue;
        // Readers can share a directory. Writes in separate children can run together.
        if ((bits&Read) && !lock(base+2,true,true)) return {};
        if ((bits&ChildWrite) && !lock(base+1,true,true)) return {};
        if ((bits&Read) && !lock(base+1,false)) return {};
        if ((bits&ChildWrite) && !lock(base+2,false)) return {};
    }
    return file;
}

static HRESULT copyAttachment(IDataObject* object,LONG index,Bytes size,const Path& path,Transfer& transfer) {
    FORMATETC format{CLIPFORMAT(RegisterClipboardFormatW(CFSTR_FILECONTENTS)),nullptr,DVASPECT_CONTENT,index,TYMED_ISTREAM|TYMED_HGLOBAL};
    STGMEDIUM medium{};
    auto hr=object->GetData(&format,&medium);
    if (FAILED(hr)) return hr;
    std::unique_ptr<STGMEDIUM,decltype(&ReleaseStgMedium)> release(&medium,ReleaseStgMedium);
    ComPtr<IStream> input;
    if (medium.tymed==TYMED_ISTREAM) input=medium.pstm;
    if (medium.tymed==TYMED_HGLOBAL) hr=CreateStreamOnHGlobal(medium.hGlobal,FALSE,&input);
    if (FAILED(hr)) return hr;
    if (!input) return DV_E_TYMED;
    ComPtr<IStream> output;
    hr=SHCreateStreamOnFileEx(path.c_str(),STGM_WRITE|STGM_SHARE_EXCLUSIVE,FILE_ATTRIBUTE_NORMAL,TRUE,nullptr,&output);
    if (FAILED(hr)) return hr;
    Bytes copied=0;
    while (copied<size) {
        if (!transfer.proceed()) {
            hr=COPYENGINE_E_USER_CANCELLED;
            break;
        }
        ULARGE_INTEGER chunk{},written{};
        chunk.QuadPart=std::min<Bytes>(size-copied,1024*1024);
        hr=input->CopyTo(output.Get(),chunk,nullptr,&written);
        if (FAILED(hr)) break;
        copied+=written.QuadPart;
        if (!transfer.progress(transfer.bytes+written.QuadPart)) {
            hr=COPYENGINE_E_USER_CANCELLED;
            break;
        }
        if (!written.QuadPart || hr==S_FALSE) break;
    }
    if (SUCCEEDED(hr) && size!=ULLONG_MAX && copied!=size) hr=STG_E_READFAULT;
    if (SUCCEEDED(hr)) hr=output->Commit(STGC_DEFAULT);
    output.Reset();
    if (FAILED(hr)) DeleteFileW(path.c_str());
    return hr;
}

namespace {
std::mutex shareLock;
std::map<wstring,unsigned> busyShares;
std::atomic_uint networkTransfers=0;

wstring shareRoot(const Path& path) {
    auto name=path.native();
    if (!PathIsUNCW(name.c_str())) {
        wchar_t remote[1024];
        DWORD length=ARRAYSIZE(remote);
        if (WNetGetConnectionW(path.root_name().c_str(),remote,&length)!=NO_ERROR) return lower(path.root_name().native());
        name=remote;
    }
    const auto host=name.find(L'\\',2);
    if (host!=wstring::npos) name=name.substr(0,name.find(L'\\',host+1));
    return lower(name);
}

struct NetworkWork {
    vector<wstring> shares;
    void begin(const Path& path) {
        shares.push_back(shareRoot(path));
        std::lock_guard guard(shareLock);
        ++busyShares[shares.back()];
        ++networkTransfers;
    }
    ~NetworkWork() {
        if (shares.empty()) return;
        std::lock_guard guard(shareLock);
        for (const auto& share:shares) {
            if (!--busyShares.at(share)) busyShares.erase(share);
            --networkTransfers;
        }
    }
};
}

bool shareBusy(const Path& path) {
    if (!networkTransfers || (!PathIsUNCW(path.c_str()) && !PathIsNetworkPathW(path.c_str()))) return false;
    const auto root=shareRoot(path);
    std::lock_guard guard(shareLock);
    return busyShares.contains(root);
}

void runTransfer(HWND hwnd,Job job,std::shared_ptr<Transfer> transfer) {
    const bool remote=isRemote(job.target) || isRemote(job.sources.front());
    const bool retriable=!remote && (job.action==Copy || job.action==Cut) && !job.playback && !job.attachments && !job.sync;
    transfer->reservation=job.reserve();
    const auto sourceRoot=job.sources.front().root_path();
    const auto targetRoot=job.target.root_path();
    const auto driveType=[](const Path& root) {
        return PathIsUNCW(root.c_str())?UINT(DRIVE_REMOTE):GetDriveTypeW(root.c_str());
    };
    const auto targetType=retriable?driveType(targetRoot):DRIVE_UNKNOWN;
    const auto sourceType=!retriable || sourceRoot==targetRoot?targetType:driveType(sourceRoot);
    const bool sameDrive=targetType==DRIVE_FIXED && sourceRoot==targetRoot;
    const auto isSmb=[](const Path& path) {
        const auto handle=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (handle==INVALID_HANDLE_VALUE) return false;
        FILE_REMOTE_PROTOCOL_INFO protocol{};
        const auto ok=GetFileInformationByHandleEx(handle,FileRemoteProtocolInfo,&protocol,sizeof(protocol));
        CloseHandle(handle);
        return ok && protocol.Protocol==WNNC_NET_SMB && !(protocol.Flags&REMOTE_PROTOCOL_INFO_FLAG_OFFLINE);
    };
    const bool fromShare=sourceType==DRIVE_REMOTE && isSmb(job.sources.front());
    const bool toShare=targetType==DRIVE_REMOTE && isSmb(job.target);
    NetworkWork network;
    if (fromShare || (job.sync && PathIsNetworkPathW(job.sources.front().c_str()))) network.begin(job.sources.front());
    if (toShare || (job.sync && PathIsNetworkPathW(job.target.c_str()))) network.begin(job.target);
    bool oneRoot=true;
    bool regular=retriable;
    bool smallFiles=true;
    Bytes total=0;
    vector<size_t> directories;
    vector<Bytes> networkSizes;
    const bool trackMoves=retriable && job.action==Cut && targetType!=DRIVE_REMOTE;
    if (retriable && !transfer->cancelled) {
        transfer->results.reserve(job.sources.size());
        vector<BY_HANDLE_FILE_INFORMATION> remoteInfo;
        if (fromShare) {
            transfer->results.resize(job.sources.size());
            remoteInfo.resize(job.sources.size());
            runFileWorkers(job.sources.size(),FileBatch::Smb,*transfer,[&](size_t i) {
                auto& row=transfer->results[i];
                identity(job.sources[i],row.volume,row.id,&remoteInfo[i]);
                return true;
            });
        }
        if (fromShare || toShare) networkSizes.resize(job.sources.size());
        for (size_t i=0;i<job.sources.size();++i) {
            const auto& path=job.sources[i];
            auto& row=fromShare?transfer->results[i]:transfer->results.emplace_back();
            row.state=Text::NotRun;
            row.source=path;
            BY_HANDLE_FILE_INFORMATION localInfo{};
            const auto& info=fromShare?remoteInfo[i]:localInfo;
            const bool known=fromShare?row.id!=0:!transfer->cancelled && identity(path,row.volume,row.id,&localInfo);
            oneRoot=oneRoot && path.root_path()==sourceRoot &&
                (!fromShare || PathIsSameRootW(path.c_str(),job.sources.front().c_str()));
            regular=regular && known && !(info.dwFileAttributes&specialFiles);
            if (job.action==Cut && !sameDrive && (info.dwFileAttributes&(FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_READONLY)))
                regular=false;
            if (trackMoves && known && path.root_name()==job.target.root_name()) {
                Change move{path,job.target/path.filename(),row.volume,row.id};
                move.directory=(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
                if (GetFileAttributesW(move.after.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND)
                    transfer->moves.push_back(std::move(move));
            }
            const bool directory=(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
            if (directory && (job.action==Copy || !sameDrive)) directories.push_back(i);
            if (!directory && (job.action==Copy || !sameDrive)) {
                const Bytes size=(Bytes(info.nFileSizeHigh)<<32)+info.nFileSizeLow;
                if (!networkSizes.empty()) networkSizes[i]=size;
                total+=size;
                smallFiles=smallFiles && size<=1024*1024;
            }
        }
        const auto& first=transfer->results.front();
        if (job.retryId && (first.volume!=job.retryVolume || first.id!=job.retryId)) {
            std::lock_guard guard(transfer->lock);
            transfer->results.front().state=Text::SourceChanged;
            PostMessageW(hwnd,TransferReady,job.number,0);
            return;
        }
    }
    if (!transfer->reservation || transfer->cancelled) {
        std::lock_guard guard(transfer->lock);
        const auto reason=transfer->cancelled?Text::Cancelled:Text::PathBusy;
        if (transfer->results.empty())
            for (const auto& source:job.sources) transfer->results.push_back({reason,source});
        for (auto& row:transfer->results) row.state=reason;
        PostMessageW(hwnd,TransferReady,job.number,0);
        return;
    }

    if (remote) {
        remoteTransfer(job,*transfer);
        std::lock_guard guard(transfer->lock);
        PostMessageW(hwnd,TransferReady,job.number,0);
        return;
    }
    if (job.sync) {
        std::error_code error;
        const auto root=std::filesystem::canonical(job.sync->root,error);
        const auto destination=error?Path{}:std::filesystem::canonical(job.target,error);
        const bool overlap=!error && (under(root,destination) || under(destination,root));
        transfer->total=job.sync->bytes;
        transfer->work=unsigned(job.sources.size());
        transfer->results.reserve(job.sources.size());
        for (size_t i=0;i<job.sources.size();++i) {
            auto& row=transfer->results.emplace_back(Text::Cancelled,job.sources[i]);
            if (!transfer->proceed()) continue;
            if (error || overlap) {
                row.state=overlap?Text::SyncOverlap:Text::Failed;
                if (error) row.detail=errorText(error.value());
                break;
            }
            transfer->showFile(row.source.c_str());
            const auto code=syncItem(job,i,*transfer,row);
            if (!code) row.state=Text::Completed;
            if (code && !transfer->cancelled) {
                row.state=code==ERROR_FILE_INVALID?Text::SyncChanged:Text::Failed;
                if (row.state==Text::Failed) row.detail=errorText(code);
            }
            ++transfer->completedWork;
            ++transfer->done;
        }
        std::lock_guard guard(transfer->lock);
        PostMessageW(hwnd,TransferReady,job.number,0);
        return;
    }
    if (job.action==CompressZip || job.action==Extract) {
        auto result=job.action==Extract?extractArchive(job,*transfer):compressZip(job,*transfer);
        Change created;
        if (result.state==Text::Completed && captureCreated(result.actual,created,transfer.get()))
            transfer->created.push_back(std::move(created));
        std::lock_guard guard(transfer->lock);
        transfer->results.push_back(std::move(result));
        PostMessageW(hwnd,TransferReady,job.number,0);
        return;
    }
    OleInitialize(nullptr);
    if (transfer->results.empty())
        for (auto& source:job.sources) transfer->results.push_back({Text::NotRun,source,{}});

    std::unordered_set<wstring> fresh;
    const bool duplicate=job.action==Copy && std::ranges::all_of(job.sources,[&](const Path& path) {
        return !_wcsicmp(path.parent_path().c_str(),job.target.c_str());
    });
    const bool fixed=oneRoot && targetType==DRIVE_FIXED && sourceType==DRIVE_FIXED;
    const bool smb=oneRoot && (fromShare || toShare) && (fromShare || sourceType==DRIVE_FIXED) &&
                   (toShare || targetType==DRIVE_FIXED);
    const bool renameShare=smb && fromShare && toShare && regular && job.action==Cut;
    if (regular && (fixed || smb) && !renameShare && (!directories.empty() || (job.action==Cut && !sameDrive))) {
        wchar_t volume[MAX_PATH];
        DWORD flags;
        regular=GetVolumePathNameW(job.target.c_str(),volume,ARRAYSIZE(volume)) &&
                GetVolumeInformationW(volume,nullptr,0,nullptr,nullptr,&flags,nullptr,0) && (flags&FILE_NAMED_STREAMS);
    }
    const bool crossMove=job.action==Cut && regular && (fixed || smb) && !sameDrive && !renameShare;
    if ((job.action==Copy || crossMove) && !duplicate && !job.attachments) {
        fresh.reserve(job.sources.size());
        const bool bulk=toShare && job.sources.size()>=8;
        const auto check=[&](size_t i) {
            const auto path=job.target/job.sources[i].filename();
            if (GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES || GetLastError()!=ERROR_FILE_NOT_FOUND) return true;
            std::unique_lock guard(transfer->lock,std::defer_lock);
            if (bulk) guard.lock();
            fresh.insert(lower(path.native()));
            return true;
        };
        if (bulk) runFileWorkers(job.sources.size(),FileBatch::Smb,*transfer,check);
        if (!bulk)
            for (size_t i=0;i<job.sources.size() && !transfer->cancelled;++i) check(i);
    }
    const bool plainCopy=job.action==Copy && (fixed || smb || (directories.empty() && (total>=1024*1024 || transfer->limit)));
    const bool direct=regular && (plainCopy || crossMove) && fresh.size()==job.sources.size();
    const bool moveDirect=renameShare || (job.action==Cut && regular && oneRoot && sameDrive &&
                                          transfer->moves.size()==job.sources.size());
    bool shell=!direct && !moveDirect;
    if (job.action==Shortcut) {
        for (auto& row:transfer->results) {
            if (transfer->cancelled) break;
            const auto hr=makeShortcut(row.source,job.target,row.actual);
            row.state=SUCCEEDED(hr)?Text::Completed:Text::Failed;
            if (FAILED(hr)) row.detail=errorText(hr);
            ++transfer->done;
        }
    }
    if (direct) {
        transfer->work=unsigned(job.sources.size());
        if (directories.empty()) transfer->total=total;
    }
    HRESULT status=S_OK;
    if (job.attachments) {
        ComPtr<IDataObject> object;
        status=job.attachments->data->Resolve(IID_PPV_ARGS(&object));
        transfer->work=unsigned(job.sources.size());
        for (size_t i=0;SUCCEEDED(status) && i<job.sources.size() && transfer->proceed();++i) {
            auto& row=transfer->results[i];
            transfer->showFile(row.source.c_str());
            const auto path=job.target/row.source;
            const auto hr=copyAttachment(object.Get(),LONG(i),job.attachments->sizes[i],path,*transfer);
            if (hr==COPYENGINE_E_USER_CANCELLED) break;
            row.state=SUCCEEDED(hr)?Text::Completed:Text::Failed;
            if (SUCCEEDED(hr)) row.actual=path;
            if (FAILED(hr)) row.detail=errorText(hr);
            ++transfer->done;
            ++transfer->completedWork;
        }
    }
    if (direct) {
        const bool parallel=fixed && !transfer->limit && (!directories.empty() || (smallFiles && job.sources.size()>=8)) &&
                            lowSeekCost(job.target.root_path()) && (sameDrive || lowSeekCost(sourceRoot));
        const auto batch=smb?FileBatch::Smb:parallel?FileBatch::Local:FileBatch::Sequential;
        for (const auto index:directories) {
            if (!transfer->proceed()) break;
            auto& row=transfer->results[index];
            const auto path=job.target/row.source.filename();
            const auto code=transferTree(row.source,path,crossMove,batch,*transfer);
            if (!code) {
                shell=true;
                break;
            }
            if (*code && transfer->cancelled) break;
            row.state=*code?Text::Failed:Text::Completed;
            if (*code) row.detail=errorText(*code);
            if (!*code) row.actual=path;
            ++transfer->completedWork;
            ++transfer->done;
        }
        if (!shell && directories.size()!=job.sources.size())
            status=copyFiles(job,*transfer,!smb && !smallFiles?FileBatch::Sequential:batch,networkSizes);
    }
    if (job.action==PermanentDelete && !job.playback && driveType(sourceRoot)==DRIVE_FIXED &&
        lowSeekCost(sourceRoot)) {
        if (job.sources.size()>1) transfer->work=unsigned(job.sources.size());
        vector<size_t> individual;
        for (size_t i=0;i<transfer->results.size() && transfer->proceed();++i) {
            auto& row=transfer->results[i];
            if (row.source.root_path()!=sourceRoot || !validName(row.source.filename().native())) continue;
            const auto flags=GetFileAttributesW(row.source.c_str());
            if (flags&(specialFiles|FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_READONLY)) continue;
            if (!(flags&FILE_ATTRIBUTE_DIRECTORY)) {
                individual.push_back(i);
                continue;
            }
            transfer->showFile(row.source.c_str());
            const auto code=transferTree(row.source,{},false,FileBatch::Purge,*transfer);
            if (!code) continue;
            if (*code==ERROR_CANCELLED) break;
            row.state=*code?Text::Failed:Text::Completed;
            if (*code) row.detail=errorText(*code);
            if (job.sources.size()>1) ++transfer->completedWork;
            ++transfer->done;
        }
        runFileWorkers(individual.size(),FileBatch::Purge,*transfer,[&](size_t index) {
            auto& row=transfer->results[individual[index]];
            if (DeleteFileW(row.source.c_str())) {
                row.state=Text::Completed;
                ++transfer->completedWork;
                ++transfer->done;
            }
            return true;
        });
        shell=!transfer->cancelled && transfer->done!=transfer->results.size();
    }
    if (moveDirect) {
        std::unordered_set<Path> affected;
        const bool combine=!renameShare && job.sources.size()>=64;
        transfer->work=unsigned(job.sources.size());
        for (size_t i=0;i<transfer->results.size() && transfer->proceed();++i) {
            auto& row=transfer->results[i];
            const auto path=renameShare?job.target/row.source.filename():transfer->moves[i].after;
            transfer->showFile(row.source.c_str());
            if (!MoveFileExW(row.source.c_str(),path.c_str(),0)) {
                status=HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            row.actual=path;
            row.state=Text::Completed;
            ++transfer->done;
            ++transfer->completedWork;
            if (combine) {
                affected.insert(row.source.parent_path());
                affected.insert(path.parent_path());
            }
            if (!renameShare && !combine)
                SHChangeNotify(transfer->moves[i].directory?SHCNE_RENAMEFOLDER:SHCNE_RENAMEITEM,SHCNF_PATHW,row.source.c_str(),path.c_str());
        }
        for (const auto& path:affected)
            SHChangeNotify(SHCNE_UPDATEDIR,SHCNF_PATHW|SHCNF_FLUSHNOWAIT,path.c_str(),nullptr);
    }
    if ((status==E_ACCESSDENIED || (moveDirect && FAILED(status))) && !transfer->cancelled) {
        shell=true;
    }
    if (shell && job.action!=Shortcut && !job.attachments) {
        transfer->total=0;
        status=perform(hwnd,job,*transfer,duplicate);
    }
    if (direct && !shell && toShare && job.action==Copy && directories.empty() && job.sources.size()>=8) {
        transfer->created.resize(job.sources.size());
        runFileWorkers(job.sources.size(),FileBatch::Smb,*transfer,[&](size_t i) {
            const auto& row=transfer->results[i];
            if (row.state==Text::Completed) captureCreated(row.actual,transfer->created[i]);
            return true;
        });
        std::erase_if(transfer->created,[](const Change& change){return change.before.empty();});
        for (const auto& change:transfer->created) fresh.erase(lower(change.before.native()));
    }
    std::erase_if(transfer->moves,[](const Change& move) {
        DWORD volume;
        Bytes id;
        return !identity(move.after,volume,id) || volume!=move.volume || id!=move.id ||
               GetFileAttributesW(move.before.c_str())!=INVALID_FILE_ATTRIBUTES;
    });
    std::unordered_map<Path,Path> confirmed;
    for (const auto& move:transfer->moves) confirmed.emplace(move.before,move.after);
    for (auto& row:transfer->results) {
        // Shell reports COPYENGINE_S_NOT_HANDLED while it is still moving a directory's children.
        if (shell && job.action==Cut && row.state==Text::Skipped && !row.actual.empty() &&
            GetFileAttributesW(row.source.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND &&
            GetFileAttributesW(row.actual.c_str())!=INVALID_FILE_ATTRIBUTES)
            row.state=Text::Completed;
        const auto actual=confirmed.find(row.source);
        if (actual!=confirmed.end()) {
            row.state=Text::Completed;
            row.detail.clear();
            row.actual=actual->second;
        }
        if (row.state==Text::Completed && (job.action==Restore || job.action==Shortcut || job.attachments ||
            (job.action==Copy && (duplicate || fresh.erase(lower(row.actual.native())))))) {
            Change created;
            if (captureCreated(row.actual,created,transfer.get())) transfer->created.push_back(std::move(created));
        }
        if (transfer->cancelled && row.state==Text::NotRun) row.state=Text::Cancelled;
        if (row.state!=Text::NotRun || SUCCEEDED(status) || status==COPYENGINE_E_USER_CANCELLED) continue;
        row.state=Text::Failed;
        row.detail=errorText(status);
    }
    OleUninitialize();
    std::lock_guard guard(transfer->lock);
    PostMessageW(hwnd,TransferReady,job.number,0);
}

bool Window::historyBusy() {
    return std::ranges::any_of(liveWindows,[](const Window* window){return !window->jobs.empty();});
}

void Window::recordEdit(FileEdit edit) {
    ++editRevision;
    edit.origin=hwnd;
    redo.clear();
    if (edit.changes.empty()) {
        if (!undo.empty()) undo.back().gap=true;
        return;
    }
    if (undo.size()>=32) undo.pop_front();
    undo.push_back(std::move(edit));
}

void Window::recordCreated(const Path& path) {
    Change created;
    if (!captureCreated(path,created)) return recordEdit({});
    recordEdit({Recycle,{std::move(created)}});
}

void Window::replay(Command direction) {
    auto& source=direction==Undo?undo:redo;
    auto& target=direction==Undo?redo:undo;
    if (historyBusy() || source.empty()) return;
    const auto revision=editRevision;
    auto& edit=source.back();
    const bool renameOrMove=edit.action==Rename || edit.action==Cut;
    if (edit.blocked || edit.gap || edit.origin!=hwnd) {
        const auto& first=edit.changes.front();
        const auto& path=renameOrMove && direction==Undo?first.after:first.before;
        const auto action=renameOrMove?(edit.action==Cut?Text::Move:Text::Rename):
                (edit.action==Recycle?Text::Recycle:Text::RestoreItems);
        const auto question=edit.gap?Text::NoUndoItem:Text::OtherWindowEdit;
        const auto prompt=wstring(tr(edit.blocked?Text::SkipFailedEdit:question))+
            L"\n\n"+tr(action)+L" ("+to_wstring(edit.changes.size())+L")\n"+path.native();
        const auto choice=MessageBoxW(hwnd,prompt.c_str(),tr(direction==Undo?Text::Undo:Text::Redo),
            MB_ICONQUESTION|(edit.blocked?MB_YESNOCANCEL|MB_DEFBUTTON3:MB_YESNO|MB_DEFBUTTON2));
        if (revision!=editRevision || historyBusy()) return;
        if (edit.blocked && choice==IDYES) {
            ++editRevision;
            source.pop_back();
            return;
        }
        if (choice!=(edit.blocked?IDNO:IDYES)) return;
        edit.blocked=false;
        edit.gap=false;
    }
    if (renameOrMove) {
        if (!applyNames(hwnd,edit.changes,direction==Undo)) {
            if (revision==editRevision) edit.blocked=true;
            return;
        }
        updateTagPaths(edit.changes,direction==Undo);
        if (target.size()>=32) target.pop_front();
        ++editRevision;
        edit.origin=hwnd;
        target.push_back(std::move(edit));
        source.pop_back();
        for (int i=0;i<=int(dual);++i) refresh(i);
        return;
    }
    Job job{edit.action};
    job.playback=direction;
    bool folder=false;
    for (const auto& change:edit.changes) {
        job.sources.push_back(change.before);
        if (edit.action==Recycle && change.directory) folder=true;
    }
    if (folder || (direction==Redo && edit.action==Recycle)) {
        const auto title=tr(direction==Undo?Text::Undo:Text::Redo);
        const auto question=direction==Undo?wstring(tr(Text::UndoFolder)):
            tr(Text::RecyclePrompt)+to_wstring(job.sources.size())+tr(Text::RecycleSuffix);
        if (MessageBoxW(hwnd,(question+L"\n"+job.sources.front().native()).c_str(),title,
                        MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) return;
    }
    if (revision!=editRevision || historyBusy()) return;
    job.revision=++editRevision;
    job.expected=std::move(edit.changes);
    job.savedTags=std::move(edit.tags);
    source.pop_back();
    job.undoDepth=undo.size();
    queue(std::move(job));
}

bool Job::uses(const Path& root) const {
    return under(target,root) || std::ranges::any_of(sources,[&](const Path& path){return under(path,root);});
}

struct JobPaths {
    vector<wstring> reads,writes;
    void add(const Job& task) {
        const auto key=[](const Path& path) {
            auto name=lower(path.lexically_normal().native());
            if (name.back()!=L'\\') name+=L'\\';
            return name;
        };
        task.paths([&](const Path& path,bool write) {
            (write?writes:reads).push_back(key(path));
        });
    }
    void sort() {
        std::ranges::sort(reads);
        std::ranges::sort(writes);
    }

    bool overlaps(const JobPaths& pending) const {
        const auto overlap=[](const vector<wstring>& a,const vector<wstring>& b) {
            auto i=a.begin(),j=b.begin();
            while (i!=a.end() && j!=b.end()) {
                if (i->starts_with(*j) || j->starts_with(*i)) return true;
                if (*i<*j) {++i;continue;}
                ++j;
            }
            return false;
        };
        return overlap(pending.writes,reads) || overlap(pending.writes,writes) ||
               overlap(pending.reads,writes);
    }
};

struct TransferPlan {
    JobPaths paths;
    vector<wstring> disks;
    bool light=false;
    std::atomic_bool ready=false;

    void prepare(const Job& job) {
        paths.add(job);
        paths.sort();
        const auto disk=[&](const Path& path) {
            const auto root=path.root_path();
            if (PathIsUNCW(path.c_str()) || GetDriveTypeW(root.c_str())==DRIVE_REMOTE)
                return Path(shareRoot(path)).root_name().native();
            const auto volume=CreateFileW((L"\\\\.\\"+root.root_name().native()).c_str(),0,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
            STORAGE_DEVICE_NUMBER number{};
            DWORD bytes=0;
            if (volume==INVALID_HANDLE_VALUE) return wstring{};
            const auto ok=DeviceIoControl(volume,IOCTL_STORAGE_GET_DEVICE_NUMBER,nullptr,0,&number,sizeof(number),&bytes,nullptr);
            CloseHandle(volume);
            return ok?to_wstring(number.DeviceNumber):wstring{};
        };
        const auto& source=job.sources.front();
        const auto root=source.root_path();
        const bool multiple=std::ranges::any_of(job.sources,[&](const auto& path){return path.root_path()!=root;});
        if (multiple) {
            disks.emplace_back();
            return;
        }
        disks.push_back(disk(source));
        const bool local=GetDriveTypeW(root.c_str())==DRIVE_FIXED;
        if (!job.target.empty() && (root!=job.target.root_path() || !local)) disks.push_back(disk(job.target));
        light=job.action==Recycle || job.action==PermanentDelete ||
              (job.action==Cut && local && root==job.target.root_path());
        if (light || !local || job.sources.size()>16) return;
        Bytes bytes=0;
        for (const auto& path:job.sources) {
            WIN32_FILE_ATTRIBUTE_DATA item;
            if (!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&item) ||
                item.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return;
            bytes+=(Bytes(item.nFileSizeHigh)<<32)|item.nFileSizeLow;
            if (bytes>8*1024*1024) return;
        }
        light=true;
    }

    bool waitsFor(const TransferPlan& other) const {
        if (paths.overlaps(other.paths)) return true;
        for (const auto& a:disks)
            for (const auto& b:other.disks) {
                if (a.empty() || b.empty()) return true;
                if (a==b && (light==other.light || a.starts_with(L"\\"))) return true;
            }
        return false;
    }
};

bool Window::conflicts(const Job& job,const Window* owner) {
    JobPaths pending;
    for (const auto window:liveWindows) {
        if (window==owner) continue;
        for (const auto& other:window->jobs) {
            if (other.disconnected) continue;
            if (job.clipboardSequence && job.clipboardSequence==other.clipboardSequence) return true;
            pending.add(other);
        }
    }
    if (pending.reads.empty() && pending.writes.empty()) return false;
    JobPaths requested;
    requested.add(job);
    pending.sort();
    requested.sort();
    return requested.overlaps(pending);
}

void Window::queue(Job job) {
    if (job.sources.empty()) return;
    if (isRemote(job.target) || isRemote(job.sources.front())) {
        if (job.action==Copy && isRemote(job.target)==isRemote(job.sources.front()))
            return showError(hwnd,tr(Text::RemoteLocal));
        if (job.action!=Copy && job.action!=NewFolder && job.action!=NewFile && job.action!=Rename &&
            job.action!=PermanentDelete) return showError(hwnd,tr(Text::RemoteBusy));
        if (job.attachments) return showError(hwnd,tr(Text::RemoteUnsupported));
        if (!job.remoteRevision) {
            try {
                const auto& path=isRemote(job.target)?job.target:job.sources.front();
                job.remoteRevision=RemoteProfile::load(path).revision;
            } catch (const RemoteError& error) {
                return showError(hwnd,error.message);
            }
        }
    }
    if (!job.playback && conflicts(job,this)) return showError(hwnd,tr(Text::PathBusy));
    if (jobs.empty()) folderSizes.transfer(true);
    job.number=++nextJob;
    job.progress=std::make_shared<Transfer>();
    jobs.push_back(std::move(job));
    InvalidateRect(hwnd,nullptr,FALSE);
    runNext();
}

void Window::transferProgress() {
    if (!taskbar) return;
    if (!transfer || transfer->cancelled) {
        taskbar->SetProgressState(hwnd,TBPF_NOPROGRESS);
        return;
    }
    const Bytes total=transfer->total;
    const Bytes scale=total?total:transfer->work.load();
    const Bytes done=total?transfer->bytes.load():transfer->completedWork.load();
    if (scale) taskbar->SetProgressValue(hwnd,std::min(done,scale),scale);
    const auto state=scale?TBPF_NORMAL:TBPF_INDETERMINATE;
    taskbar->SetProgressState(hwnd,transfer->paused?TBPF_PAUSED:state);
}

void Window::retryTask() {
    if (transfer || ListView_GetSelectedCount(log)!=1) return;
    auto& row=history[ListView_GetNextItem(log,-1,LVNI_SELECTED)];
    if (!row.retry) return;
    const auto& retry=*row.retry;
    const auto sequence=GetClipboardSequenceNumber();
    if (retry.action==Cut) syncCutPaths();
    const bool cut=retry.action==Cut && std::binary_search(cutPaths.begin(),cutPaths.end(),row.source,PathOrder{});
    Job job{retry.action,{row.source},retry.target,cut?sequence:0};
    job.retryVolume=row.volume;
    job.retryId=row.id;
    job.remoteRevision=retry.remoteRevision;
    job.retryRemote=retry.remoteRevision!=0;
    queue(std::move(job));
    if (transfer) row.retry.reset();
}

void Window::runNext() {
    if (jobs.empty()) return;
    auto& first=jobs.front();
    if (transfer!=first.progress) {
        transfer=first.progress;
        speeds.fill(0);
        sampleTime=GetTickCount64();
        sampledBytes=transfer->bytes;
        rate=0;
        revealTransfer=!tasks;
        if (first.action==Copy || first.action==Cut || first.action==CompressZip || first.action==Extract ||
            first.action==PermanentDelete || first.action==Recycle) {
            if (!taskbar && SUCCEEDED(CoCreateInstance(CLSID_TaskbarList,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&taskbar))) &&
                FAILED(taskbar->HrInit())) taskbar.Reset();
            transferProgress();
            SetTimer(hwnd,68,500,nullptr);
        }
    }
    const auto ordinary=[](const Job& job) {
        return (job.action==Copy || job.action==Cut || job.action==Recycle || job.action==PermanentDelete) &&
            !job.sync && !job.attachments && !job.playback && !job.remoteRevision;
    };
    // Probe only contended jobs. A single transfer starts without extra filesystem calls.
    const auto ready=[&](Job& job) {
        if (job.plan) return job.plan->ready.load();
        job.plan=std::make_shared<TransferPlan>();
        std::thread([item=job,window=hwnd] {
            item.plan->prepare(item);
            item.plan->ready=true;
            PostMessageW(window,PlanReady,0,0);
        }).detach();
        return false;
    };
    int running=int(std::ranges::count(jobs,true,&Job::started));
    if (running) {
        const auto streams=std::ranges::count_if(jobs,[](const Job& job) {
            return job.started && (job.action==Copy || job.action==Cut);
        });
        for (auto& job:jobs) job.progress->limit=streams>1?transferLimit/streams:transferLimit;
    }
    for (auto& job:jobs) {
        if (job.started) continue;
        if (job.disconnected || job.progress->cancelled) {
            job.started=true;
            for (const auto& path:job.sources) job.progress->results.push_back({Text::Cancelled,path});
            PostMessageW(hwnd,TransferReady,job.number,0);
            continue;
        }
        if (job.progress->paused) continue;
        if (running>=3 || (running && transferLimit)) break;
        if (&job!=&first && (!ordinary(first) || !ordinary(job))) break;
        bool wait=false;
        for (auto window:liveWindows) {
            for (auto& other:window->jobs) {
                if (&other==&job) break;
                if (window!=this && (!other.started || !ordinary(other) || !ordinary(job))) continue;
                if (!ordinary(other)) return;
                const bool prepared=ready(other);
                if (!ready(job) || !prepared) return;
                if (job.plan->waitsFor(*other.plan)) wait=true;
            }
        }
        if (wait) continue;
        job.started=true;
        job.progress->limit=transferLimit;
        ++running;
        std::thread(runTransfer,hwnd,job,job.progress).detach();
        InvalidateRect(hwnd,nullptr,FALSE);
        if (!ordinary(job)) break;
    }
    if (!first.started && running) {
        const auto activeJob=std::ranges::find(jobs,true,&Job::started);
        std::rotate(jobs.begin(),activeJob,activeJob+1);
        runNext();
    }
}

static Path chooseArchiveTarget(HWND owner,const Job& job) {
    const auto desktop=knownFolder(FOLDERID_Desktop);
    const auto prompt=job.action==Extract?tr(Text::OtherExtract):tr(Text::OtherZip);
    auto title=tr(Text::WriteError)+job.target.parent_path().native()+prompt;
    for (;;) {
        const auto folder=chooseFolder(owner,title.c_str(),desktop);
        if (folder.empty()) return {};
        if (job.action==Extract) return folder/job.target.filename();
        const bool insideSource=std::ranges::any_of(job.sources,[&](const Path& source) {
            return PathIsPrefixW(source.c_str(),folder.c_str());
        });
        if (!insideSource) return folder/job.target.filename();
        title=tr(Text::ZipOutside);
    }
}

void Window::transferNotice(bool show) {
    NOTIFYICONDATAW notice{sizeof(notice)};
    notice.hWnd=hwnd;
    notice.uID=1;
    if (!show) {
        if (KillTimer(hwnd,101)) Shell_NotifyIconW(NIM_DELETE,&notice);
        return;
    }
    notice.uFlags=NIF_ICON|NIF_INFO;
    notice.hIcon=reinterpret_cast<HICON>(GetClassLongPtrW(hwnd,GCLP_HICONSM));
    notice.dwInfoFlags=queueErrors?NIIF_WARNING:NIIF_INFO;
    wcscpy_s(notice.szInfoTitle,L"Wclar");
    wcscpy_s(notice.szInfo,tr(queueErrors?Text::QueueIssues:Text::QueueDone));
    if (!Shell_NotifyIconW(NIM_ADD,&notice)) Shell_NotifyIconW(NIM_MODIFY,&notice);
    SetTimer(hwnd,101,14000,nullptr);
}

void Window::finishJob(unsigned number) {
    auto& job=*std::ranges::find(jobs,number,&Job::number);
    const auto completedJob=job.progress;
    spaceHistory.clear();
    {
        std::unique_lock guard(completedJob->lock);
        if (job.action==CompressZip || job.action==Extract) {
            auto& result=completedJob->results.front();
            if (result.createError==ERROR_ACCESS_DENIED || result.createError==ERROR_WRITE_PROTECT) {
                guard.unlock();
                job.target=chooseArchiveTarget(hwnd,job);
                if (!job.target.empty() && !job.disconnected) {
                    if (!conflicts(job,this)) {
                        completedJob->reservation.reset();
                        job.started=false;
                        job.progress=std::make_shared<Transfer>();
                        return runNext();
                    }
                    showError(hwnd,tr(Text::PathBusy));
                }
                result.state=job.action==Extract?Text::ExtractCanceled:Text::ZipCanceled;
                result.detail.clear();
            }
        }
        const auto completed=std::count_if(completedJob->results.begin(),completedJob->results.end(),
            [](const Result& row){return row.state==Text::Completed;});
        if (size_t(completed)!=completedJob->results.size()) queueErrors=true;
        if (completed) {
            FileEdit inverse{Recycle,std::move(completedJob->created)};
            if (job.action==Cut) inverse={Cut,std::move(completedJob->moves)};
            if (job.action==Recycle) inverse.action=Restore;
            if (job.action==Cut || job.action==Recycle || job.action==PermanentDelete) {
                Changes moved;
                for (auto& row:completedJob->results) {
                    if (row.state!=Text::Completed) continue;
                    if (job.action==Recycle && row.recycled) {
                        Change deleted{row.source};
                        deleted.recycled=std::move(row.recycled);
                        inverse.changes.push_back(std::move(deleted));
                    }
                    if (job.action!=Cut || !row.actual.empty()) moved.push_back({row.source,row.actual});
                }
                if (job.action==Recycle && !tags.empty()) inverse.tags=tags;
                updateTagPaths(moved,false);
                for (auto& [path,records]:inverse.tags) {
                    const auto kept=tags.find(path);
                    if (kept==tags.end()) continue;
                    std::erase_if(records,[&](const FileTag& tag){return std::ranges::find(kept->second,tag)!=kept->second.end();});
                }
                std::erase_if(inverse.tags,[](const auto& pair){return pair.second.empty();});
            }
            if (job.action==Restore && !job.savedTags.empty()) {
                std::unordered_set<wstring> restoredPaths;
                for (const auto& row:completedJob->results)
                    if (row.state==Text::Completed) restoredPaths.insert(lower(row.source.native()));
                saveSettings(L"tags",{},[&] {
                    std::erase_if(job.savedTags,[&](const auto& pair) {
                        const auto& [path,records]=pair;
                        auto parent=path;
                        while (parent.has_relative_path() && !restoredPaths.contains(lower(parent.native())))
                            parent=parent.parent_path();
                        if (!parent.has_relative_path()) return false;
                        auto& restored=tags[path];
                        for (auto record:records) {
                            record.id=0;
                            restored.push_back(record);
                        }
                        return true;
                    });
                    return true;
                });
            }
            if (inverse.changes.size()!=size_t(completed)) inverse.changes.clear();
            if (!job.playback) recordEdit(std::move(inverse));
            inverse.origin=hwnd;
            if (job.playback && inverse.changes.empty()) {
                auto& stack=job.playback==Undo?redo:undo;
                if (!stack.empty()) stack.back().gap=true;
            }
            if (job.playback==Redo && !inverse.changes.empty()) {
                if (undo.size()<32) undo.insert(undo.begin()+job.undoDepth,std::move(inverse));
            }
            if (job.playback==Undo && job.revision==editRevision && !inverse.changes.empty()) {
                if (redo.size()>=32) redo.pop_front();
                redo.push_back(std::move(inverse));
            }
        }
        if (job.playback && size_t(completed)!=job.sources.size()) {
            FileEdit remaining{job.action,{},std::move(job.savedTags)};
            for (size_t i=0;i<job.expected.size();++i) {
                const auto state=completedJob->results[i].state;
                if (state==Text::Completed) continue;
                remaining.changes.push_back(std::move(job.expected[i]));
                if (state==Text::Failed || state==Text::NameTaken || state==Text::SourceChanged || state==Text::RecycleFailed)
                    remaining.blocked=true;
            }
            remaining.origin=hwnd;
            auto& stack=job.playback==Undo?undo:redo;
            if (job.revision==editRevision) stack.push_back(std::move(remaining));
            if (job.revision!=editRevision && job.playback==Undo && stack.size()<32)
                stack.insert(stack.begin()+job.undoDepth,std::move(remaining));
        }
        if (job.clipboardSequence && completed && GetClipboardSequenceNumber()==job.clipboardSequence) {
            pendingClipboard=job.clipboardSequence;
            remainingCut.clear();
            if (job.sources.size()==1 && cutPaths.size()>1) {
                for (const auto& path:cutPaths)
                    if (_wcsicmp(path.c_str(),job.sources.front().c_str())) remainingCut.push_back(path);
            }
            for (const auto& row:completedJob->results)
                if (row.state!=Text::Completed) remainingCut.push_back(row.source);
            updateCutClipboard();
        }
        SendMessageW(log,WM_SETREDRAW,FALSE,0);
        std::shared_ptr<Result::Retry> retry;
        int failedRow=-1;
        constexpr size_t historyLimit=1000;
        const auto incoming=completedJob->results.size();
        const auto discard=history.size()+incoming>historyLimit?history.size()+incoming-historyLimit:0;
        const auto old=std::min(discard,history.size());
        for (size_t i=0;i<old;++i) ListView_DeleteItem(log,0);
        history.erase(history.begin(),history.begin()+old);
        for (auto it=completedJob->results.begin()+(discard-old);it!=completedJob->results.end();++it) {
            auto& row=*it;
            const bool remoteCopy=job.action==Copy && !job.sync && (isRemote(job.target) || isRemote(row.source));
            if ((row.id || remoteCopy) && (job.action==Copy || job.action==Cut) && !job.playback && !job.disconnected &&
                (row.state==Text::Failed || row.state==Text::PathBusy)) {
                if (!retry) retry=std::make_shared<Result::Retry>(job.action,job.target,job.remoteRevision);
                row.retry=retry;
                failedRow=int(history.size());
            }
            if (row.state!=Text::Completed) tasks=true;
            LVITEMW item{LVIF_TEXT};
            item.iItem=int(history.size());
            auto message=row.message();
            item.pszText=message.data();
            ListView_InsertItem(log,&item);
            ListView_SetItemText(log,item.iItem,1,const_cast<LPWSTR>(row.source.c_str()));
            ListView_SetItemText(log,item.iItem,2,const_cast<LPWSTR>(row.actual.c_str()));
            history.push_back(std::move(row));
        }
        if (failedRow>=0) {
            ListView_SetItemState(log,-1,0,LVIS_SELECTED);
            ListView_SetItemState(log,failedRow,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        }
        SendMessageW(log,WM_SETREDRAW,TRUE,0);
        ListView_EnsureVisible(log,failedRow>=0?failedRow:int(history.size())-1,FALSE);
    }
    completedJob->reservation.reset();
    const bool primary=transfer==completedJob;
    jobs.erase(std::ranges::find(jobs,number,&Job::number));
    if (primary) {
        KillTimer(hwnd,68);
        transfer.reset();
        transferProgress();
        const auto activeJob=std::ranges::find(jobs,true,&Job::started);
        if (activeJob!=jobs.end()) std::rotate(jobs.begin(),activeJob,activeJob+1);
    }
    if (jobs.empty()) {
        folderSizes.transfer(false);
        if (notifyTransfers) transferNotice(true);
        queueErrors=false;
    }
    for (auto window:liveWindows) window->runNext();
    layout();
    if (tool!=Tool::Browse) return;
    for (int i=0;i<=int(dual);++i) {
        if (editing || !jobs.empty()) {
            SetTimer(hwnd,10+i,240,nullptr);
            continue;
        }
        refresh(i);
    }
}
