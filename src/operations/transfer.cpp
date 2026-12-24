#include "ui/window.h"
#include <wrl.h>
#include <sherrors.h>
#include <unordered_map>

using namespace Microsoft::WRL;

class Progress final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IFileOperationProgressSink> {
    HWND hwnd;
    Transfer& transfer;
    Result& result;
    bool permanent;
    bool reported = false;
    bool observer;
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
    IFACEMETHODIMP PreMoveItem(DWORD,IShellItem*,IShellItem*,LPCWSTR) override {
        return transfer.proceed()?S_OK:E_ABORT;
    }
    IFACEMETHODIMP PreCopyItem(DWORD,IShellItem*,IShellItem*,LPCWSTR) override {
        return transfer.proceed()?S_OK:E_ABORT;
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

static bool captureCreated(const Path& path,Change& change) {
    BY_HANDLE_FILE_INFORMATION attributes;
    if (!identity(path,change.volume,change.id,&attributes)) return false;
    change.directory=(attributes.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
    change.before=path;
    change.written=attributes.ftLastWriteTime;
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
            if (!captureCreated(row.source,now) || now.volume!=expected.volume || now.id!=expected.id ||
                (!now.directory && CompareFileTime(&now.written,&expected.written)!=0)) {
                row.state=Text::SourceChanged;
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

static Result compressZip(const Job& job) {
    const auto& first=job.sources.front();
    const auto& tar=systemTar();
    wstring arguments=L"tar.exe --format zip --options zip:hdrcharset=UTF-8 -b 1 -cf - --";
    Path directory;
    if (const auto duplicate=duplicateArchiveName(job.sources);!duplicate.empty())
        return {Text::ZipDuplicates,duplicate,{}};
    for (const auto& source:job.sources) {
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
        WaitForSingleObject(process.hProcess,INFINITE);
        GetExitCodeProcess(process.hProcess,&code);
        CloseHandle(process.hProcess);
    }
    if (code!=0) {
        FILE_DISPOSITION_INFO discard{TRUE};
        SetFileInformationByHandle(output,FileDispositionInfo,&discard,sizeof(discard));
        CloseHandle(output);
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

void runTransfer(HWND hwnd,Job job,std::shared_ptr<Transfer> transfer) {
    if (job.action==CompressZip || job.action==Extract) {
        auto result=job.action==Extract?extractArchive(job):compressZip(job);
        Change created;
        if (result.state==Text::Completed && captureCreated(result.actual,created))
            transfer->created.push_back(std::move(created));
        std::lock_guard guard(transfer->lock);
        transfer->results.push_back(std::move(result));
        PostMessageW(hwnd,TransferReady,0,0);
        return;
    }
    OleInitialize(nullptr);
    for (auto& source:job.sources) transfer->results.push_back({Text::NotRun,source,{}});
    if (job.action==Cut && !PathIsNetworkPathW(job.target.c_str())) {
        for (const auto& source:job.sources) {
            Change move{source,job.target/source.filename()};
            if (source.root_name()!=job.target.root_name()) continue;
            if (GetFileAttributesW(move.after.c_str())!=INVALID_FILE_ATTRIBUTES) continue;
            if (identity(source,move.volume,move.id)) transfer->moves.push_back(std::move(move));
        }
    }
    std::unordered_set<wstring> fresh;
    const bool duplicate=job.action==Copy && std::ranges::all_of(job.sources,[&](const Path& path) {
        return !_wcsicmp(path.parent_path().c_str(),job.target.c_str());
    });
    Bytes total=0;
    constexpr DWORD special=FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_ENCRYPTED|
        FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;
    bool plain=job.action==Copy && !duplicate;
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
            const auto hr=makeShortcut(row.source,job.target,row.actual);
            row.state=SUCCEEDED(hr)?Text::Completed:Text::Failed;
            if (FAILED(hr)) row.detail=errorText(hr);
            ++transfer->done;
        }
    }
    const bool direct=plain && fresh.size()==job.sources.size() && total>=1024*1024;
    if (direct) transfer->total=total;
    HRESULT status=S_OK;
    if (direct) status=copyFiles(job,*transfer);
    if ((!direct || status==E_ACCESSDENIED) && job.action!=Shortcut) {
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
        if (row.state==Text::Completed && (job.action==Restore || job.action==Shortcut ||
            (job.action==Copy && (duplicate || fresh.erase(lower(row.actual.native())))))) {
            Change created;
            if (captureCreated(row.actual,created)) transfer->created.push_back(std::move(created));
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

void Window::recordEdit(FileEdit edit) {
    redo.clear();
    if (edit.changes.empty()) {
        undo.clear();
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
    if (transfer || source.empty()) return;
    auto& edit=source.back();
    if (edit.action==Rename || edit.action==Cut) {
        if (!applyNames(hwnd,edit.changes,direction==Undo)) return;
        updateTagPaths(edit.changes,direction==Undo);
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
    job.expected=std::move(edit.changes);
    job.savedTags=std::move(edit.tags);
    source.pop_back();
    queue(std::move(job));
}

void Window::queue(Job job) {
    if (job.sources.empty()) return;
    if (jobs.empty()) folderSizes.transfer(true);
    jobs.push_back(std::move(job));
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

void Window::runNext() {
    transfer=std::make_shared<Transfer>();
    sampleTime=GetTickCount64();
    sampledBytes=rate=0;
    revealTransfer=!tasks;
    if (jobs.front().action==Copy || jobs.front().action==Cut) {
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
                if (!job.target.empty()) return runNext();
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
                std::erase_if(inverse.tags,[&](const auto& pair){return tags.contains(pair.first);});
            }
            if (job.action==Restore && !job.savedTags.empty() && size_t(completed)==job.sources.size()) {
                saveSettings(L"tags",{},[&] {
                    for (const auto& [path,mask]:job.savedTags) tags[path]|=mask;
                    return true;
                });
            }
            if (inverse.changes.size()!=size_t(completed) || (job.playback && size_t(completed)!=job.sources.size()))
                inverse.changes.clear();
            const bool playing=job.playback && !inverse.changes.empty();
            if (!playing) recordEdit(std::move(inverse));
            if (playing) {
                auto& stack=job.playback==Undo?redo:undo;
                stack.push_back(std::move(inverse));
            }
        }
        if (!completed && job.playback) {
            auto& stack=job.playback==Undo?undo:redo;
            stack.push_back({job.action,std::move(job.expected),std::move(job.savedTags)});
        }
        if (job.clipboardSequence && completed && GetClipboardSequenceNumber()==job.clipboardSequence) {
            pendingClipboard=job.clipboardSequence;
            remainingCut.clear();
            for (const auto& row:transfer->results)
                if (row.state!=Text::Completed) remainingCut.push_back(row.source);
            updateCutClipboard();
        }
        SendMessageW(log,WM_SETREDRAW,FALSE,0);
        for (auto& row:transfer->results) {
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
        SendMessageW(log,WM_SETREDRAW,TRUE,0);
        ListView_EnsureVisible(log,int(history.size())-1,FALSE);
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
