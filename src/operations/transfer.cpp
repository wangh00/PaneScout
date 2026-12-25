#include "ui/window.h"
#include "filesystem/remote.h"
#include "filesystem/watch.h"
#include <wrl.h>
#include <sherrors.h>
#include <unordered_map>

using namespace Microsoft::WRL;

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
            (code==COPYENGINE_S_DONT_PROCESS_CHILDREN && (output || result.recycled || permanent))) {
            result.state=Text::Completed;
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

static HRESULT perform(HWND hwnd,const Job& job,Transfer& transfer,bool duplicate) {
    ComPtr<IFileOperation> operation;
    auto hr=CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&operation));
    if (FAILED(hr)) return hr;
    operation->SetOwnerWindow(hwnd);
    const bool recycle=job.action==Recycle;
    DWORD flags=recycle ? FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING : FOF_NOCONFIRMMKDIR;
    if (duplicate) flags|=FOF_RENAMEONCOLLISION;
    hr=operation->SetOperationFlags(flags);
    if (FAILED(hr)) return hr;
    ComPtr<IShellItem> target;
    const bool deleting=recycle || job.action==PermanentDelete;
    if (!deleting && job.action!=Restore) {
        hr=SHCreateItemFromParsingName(job.target.c_str(),nullptr,IID_PPV_ARGS(&target));
        if (FAILED(hr)) return hr;
    }
    for (size_t i=0;i<transfer.results.size();++i) {
        if (transfer.cancelled) return COPYENGINE_E_USER_CANCELLED;
        auto& row=transfer.results[i];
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
        if (job.action!=Restore) hr=SHCreateItemFromParsingName(row.source.c_str(),nullptr,IID_PPV_ARGS(&source));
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
    Bytes before;
};

static DWORD CALLBACK copyProgress(LARGE_INTEGER,LARGE_INTEGER transferred,LARGE_INTEGER,LARGE_INTEGER,
                                   DWORD,DWORD,HANDLE,HANDLE,LPVOID context) {
    auto& copy=*static_cast<CopyProgress*>(context);
    copy.transfer.bytes=copy.before+transferred.QuadPart;
    return copy.transfer.proceed()?PROGRESS_CONTINUE:PROGRESS_CANCEL;
}

static HRESULT copyFiles(const Job& job,Transfer& transfer) {
    for (auto& row:transfer.results) {
        if (!transfer.proceed()) return COPYENGINE_E_USER_CANCELLED;
        const auto target=job.target/row.source.filename();
        transfer.showFile(row.source.c_str());
        CopyProgress progress{transfer,transfer.bytes.load()};
        if (!CopyFileExW(row.source.c_str(),target.c_str(),copyProgress,&progress,nullptr,COPY_FILE_FAIL_IF_EXISTS)) {
            const auto error=GetLastError();
            if (transfer.cancelled) return COPYENGINE_E_USER_CANCELLED;
            if (!transfer.done && error==ERROR_ACCESS_DENIED) return E_ACCESSDENIED;
            row.state=Text::Failed;
            row.detail=errorText(error);
            ++transfer.done;
            continue;
        }
        row.actual=target;
        row.state=Text::Completed;
        ++transfer.done;
    }
    return S_OK;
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
    CopyProgress progress{transfer,transfer.bytes.load()};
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
        transfer.bytes+=written.QuadPart;
        if (!written.QuadPart || hr==S_FALSE) break;
    }
    if (SUCCEEDED(hr) && size!=ULLONG_MAX && copied!=size) hr=STG_E_READFAULT;
    if (SUCCEEDED(hr)) hr=output->Commit(STGC_DEFAULT);
    output.Reset();
    if (FAILED(hr)) DeleteFileW(path.c_str());
    return hr;
}

void runTransfer(HWND hwnd,Job job,std::shared_ptr<Transfer> transfer) {
    const bool remote=isRemote(job.target) || isRemote(job.sources.front());
    const bool retriable=!remote && (job.action==Copy || job.action==Cut) && !job.playback && !job.attachments && !job.sync;
    transfer->reservation=job.reserve();
    if (retriable && !transfer->cancelled) {
        for (const auto& path:job.sources) {
            Result row{Text::NotRun,path};
            if (!transfer->cancelled) identity(path,row.volume,row.id);
            transfer->results.push_back(std::move(row));
        }
        const auto& first=transfer->results.front();
        if (job.retryId && (first.volume!=job.retryVolume || first.id!=job.retryId)) {
            std::lock_guard guard(transfer->lock);
            transfer->results.front().state=Text::SourceChanged;
            PostMessageW(hwnd,TransferReady,0,0);
            return;
        }
    }
    if (!transfer->reservation || transfer->cancelled) {
        std::lock_guard guard(transfer->lock);
        const auto reason=transfer->cancelled?Text::Cancelled:Text::PathBusy;
        if (transfer->results.empty())
            for (const auto& source:job.sources) transfer->results.push_back({reason,source});
        for (auto& row:transfer->results) row.state=reason;
        PostMessageW(hwnd,TransferReady,0,0);
        return;
    }
    if (remote) {
        remoteTransfer(job,*transfer);
        std::lock_guard guard(transfer->lock);
        PostMessageW(hwnd,TransferReady,0,0);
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
        PostMessageW(hwnd,TransferReady,0,0);
        return;
    }
    if (job.action==CompressZip || job.action==Extract) {
        auto result=job.action==Extract?extractArchive(job,*transfer):compressZip(job,*transfer);
        Change created;
        if (result.state==Text::Completed && captureCreated(result.actual,created,transfer.get()))
            transfer->created.push_back(std::move(created));
        std::lock_guard guard(transfer->lock);
        transfer->results.push_back(std::move(result));
        PostMessageW(hwnd,TransferReady,0,0);
        return;
    }
    OleInitialize(nullptr);
    if (transfer->results.empty())
        for (auto& source:job.sources) transfer->results.push_back({Text::NotRun,source,{}});
    if (job.action==Cut && !PathIsNetworkPathW(job.target.c_str())) {
        for (const auto& row:transfer->results) {
            const auto& source=row.source;
            Change move{source,job.target/source.filename(),row.volume,row.id};
            if (source.root_name()!=job.target.root_name()) continue;
            if (GetFileAttributesW(move.after.c_str())!=INVALID_FILE_ATTRIBUTES) continue;
            if (move.id) transfer->moves.push_back(std::move(move));
        }
    }
    std::unordered_set<wstring> fresh;
    const bool duplicate=job.action==Copy && std::ranges::all_of(job.sources,[&](const Path& path) {
        return !_wcsicmp(path.parent_path().c_str(),job.target.c_str());
    });
    Bytes total=0;
    constexpr DWORD special=FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_ENCRYPTED|
        FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;
    bool plain=job.action==Copy && !duplicate && !job.attachments;
    if (plain) {
        for (const auto& source:job.sources) {
            if (transfer->cancelled) break;
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (plain) plain=GetFileAttributesExW(source.c_str(),GetFileExInfoStandard,&data) && !(data.dwFileAttributes&special);
            if (plain) total+=(Bytes(data.nFileSizeHigh)<<32)+data.nFileSizeLow;
            const auto path=job.target/source.filename();
            if (GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND)
                fresh.insert(lower(path.native()));
        }
    }
    if (job.action==Shortcut) {
        for (auto& row:transfer->results) {
            if (transfer->cancelled) break;
            const auto hr=makeShortcut(row.source,job.target,row.actual);
            row.state=SUCCEEDED(hr)?Text::Completed:Text::Failed;
            if (FAILED(hr)) row.detail=errorText(hr);
            ++transfer->done;
        }
    }
    const bool direct=plain && fresh.size()==job.sources.size() && total>=1024*1024;
    if (direct) transfer->total=total;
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
    if (direct) status=copyFiles(job,*transfer);
    if ((!direct || status==E_ACCESSDENIED) && job.action!=Shortcut && !job.attachments) {
        transfer->total=0;
        status=perform(hwnd,job,*transfer,duplicate);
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
    PostMessageW(hwnd,TransferReady,0,0);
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

bool Window::conflicts(const Job& job,const Window* owner) {
    struct Paths {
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
    };
    Paths pending;
    for (const auto window:liveWindows) {
        if (window==owner) continue;
        for (const auto& other:window->jobs) {
            if (other.disconnected) continue;
            if (job.clipboardSequence && job.clipboardSequence==other.clipboardSequence) return true;
            pending.add(other);
        }
    }
    if (pending.reads.empty() && pending.writes.empty()) return false;
    Paths requested;
    requested.add(job);
    pending.sort();
    requested.sort();
    const auto overlap=[](const vector<wstring>& a,const vector<wstring>& b) {
        auto i=a.begin(),j=b.begin();
        while (i!=a.end() && j!=b.end()) {
            if (i->starts_with(*j) || j->starts_with(*i)) return true;
            if (*i<*j) {++i;continue;}
            ++j;
        }
        return false;
    };
    return overlap(pending.writes,requested.reads) || overlap(pending.writes,requested.writes) ||
           overlap(pending.reads,requested.writes);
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
    jobs.push_back(std::move(job));
    InvalidateRect(hwnd,nullptr,FALSE);
    if (!transfer) runNext();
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
    transfer=std::make_shared<Transfer>();
    sampleTime=GetTickCount64();
    sampledBytes=rate=0;
    revealTransfer=!tasks;
    if (jobs.front().disconnected) {
        for (const auto& path:jobs.front().sources) transfer->results.push_back({Text::Cancelled,path});
        PostMessageW(hwnd,TransferReady,0,0);
        return;
    }
    if (jobs.front().action==Copy || jobs.front().action==Cut ||
        jobs.front().action==CompressZip || jobs.front().action==Extract) {
        if (!taskbar && SUCCEEDED(CoCreateInstance(CLSID_TaskbarList,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&taskbar))) &&
            FAILED(taskbar->HrInit())) taskbar.Reset();
        transferProgress();
        SetTimer(hwnd,68,500,nullptr);
    }
    std::thread(runTransfer,hwnd,jobs.front(),transfer).detach();
    InvalidateRect(hwnd,nullptr,FALSE);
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

void Window::finishJob() {
    spaceHistory.clear();
    {
        std::unique_lock guard(transfer->lock);
        auto& job=jobs.front();
        if (job.action==CompressZip || job.action==Extract) {
            auto& result=transfer->results.front();
            if (result.createError==ERROR_ACCESS_DENIED || result.createError==ERROR_WRITE_PROTECT) {
                guard.unlock();
                job.target=chooseArchiveTarget(hwnd,job);
                if (!job.target.empty() && !job.disconnected) {
                    if (!conflicts(job,this)) {
                        transfer->reservation.reset();
                        return runNext();
                    }
                    showError(hwnd,tr(Text::PathBusy));
                }
                result.state=job.action==Extract?Text::ExtractCanceled:Text::ZipCanceled;
                result.detail.clear();
            }
        }
        const auto completed=std::count_if(transfer->results.begin(),transfer->results.end(),
            [](const Result& row){return row.state==Text::Completed;});
        if (completed) {
            FileEdit inverse{Recycle,std::move(transfer->created)};
            if (job.action==Cut) inverse={Cut,std::move(transfer->moves)};
            if (job.action==Recycle) inverse.action=Restore;
            if (job.action==Cut || job.action==Recycle || job.action==PermanentDelete) {
                Changes moved;
                for (auto& row:transfer->results) {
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
                for (const auto& row:transfer->results)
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
                const auto state=transfer->results[i].state;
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
            for (const auto& row:transfer->results)
                if (row.state!=Text::Completed) remainingCut.push_back(row.source);
            updateCutClipboard();
        }
        SendMessageW(log,WM_SETREDRAW,FALSE,0);
        std::shared_ptr<Result::Retry> retry;
        int failedRow=-1;
        constexpr size_t historyLimit=1000;
        const auto incoming=transfer->results.size();
        const auto discard=history.size()+incoming>historyLimit?history.size()+incoming-historyLimit:0;
        const auto old=std::min(discard,history.size());
        for (size_t i=0;i<old;++i) ListView_DeleteItem(log,0);
        history.erase(history.begin(),history.begin()+old);
        for (auto it=transfer->results.begin()+(discard-old);it!=transfer->results.end();++it) {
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
    KillTimer(hwnd,68);
    transfer.reset();
    transferProgress();
    jobs.pop_front();
    if (jobs.empty()) folderSizes.transfer(false);
    if (!jobs.empty()) runNext();
    layout();
    if (tool==Tool::Browse) for (int i=0;i<=int(dual);++i) refresh(i);
}
