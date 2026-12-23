#include "ui/window.h"
#include <wrl.h>
#include <sherrors.h>
#include <unordered_map>

using namespace Microsoft::WRL;

class Progress final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IFileOperationProgressSink> {
    HWND hwnd;
    Transfer& transfer;
    Result& result;
    bool reported = false;
public:
    Progress(HWND window, Transfer& task, Result& row) : hwnd(window),transfer(task),result(row) {}

    HRESULT record(HRESULT code, IShellItem* output) {
        if (reported) return S_OK;
        reported=true;
        result.state=Text::Skipped;
        if (FAILED(code)) {
            result.state=Text::Failed;
            result.detail=errorText(code);
        }
        if (code==COPYENGINE_E_USER_CANCELLED || code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            result.state=Text::Cancelled;
            result.detail.clear();
        }
        if (code==S_OK || code==COPYENGINE_S_KEEP_BOTH || code==COPYENGINE_S_MERGE) {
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
        if (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) return S_OK;
        result.state=Text::RecycleFailed;
        reported=true;
        return E_ABORT;
    }
    IFACEMETHODIMP PostDeleteItem(DWORD,IShellItem*,HRESULT code,IShellItem*) override {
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
    IFACEMETHODIMP PreMoveItem(DWORD,IShellItem*,IShellItem*,LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PreCopyItem(DWORD,IShellItem*,IShellItem*,LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PreNewItem(DWORD,IShellItem*,LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD,IShellItem*,LPCWSTR,LPCWSTR,DWORD,HRESULT,IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT,UINT) override { return S_OK; }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }
};

static HRESULT perform(HWND hwnd,const Job& job,Transfer& transfer) {
    ComPtr<IFileOperation> operation;
    auto hr=CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&operation));
    if (FAILED(hr)) return hr;
    operation->SetOwnerWindow(hwnd);
    const bool recycle=job.action==Recycle;
    const DWORD flags=recycle ? FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING : FOF_NOCONFIRMMKDIR;
    hr=operation->SetOperationFlags(flags);
    if (FAILED(hr)) return hr;
    ComPtr<IShellItem> target;
    if (!recycle) {
        hr=SHCreateItemFromParsingName(job.target.c_str(),nullptr,IID_PPV_ARGS(&target));
        if (FAILED(hr)) return hr;
    }
    for (auto& row:transfer.results) {
        ComPtr<IShellItem> source;
        hr=SHCreateItemFromParsingName(row.source.c_str(),nullptr,IID_PPV_ARGS(&source));
        if (FAILED(hr)) {
            row.state=Text::Failed;
            row.detail=errorText(hr);
            continue;
        }
        auto sink=Make<Progress>(hwnd,transfer,row);
        if (recycle) hr=operation->DeleteItem(source.Get(),sink.Get());
        if (job.action==Copy) hr=operation->CopyItem(source.Get(),target.Get(),nullptr,sink.Get());
        if (job.action==Cut) hr=operation->MoveItem(source.Get(),target.Get(),nullptr,sink.Get());
        if (FAILED(hr)) {
            row.state=Text::Failed;
            row.detail=errorText(hr);
        }
    }
    hr=operation->PerformOperations();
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
    std::unordered_set<wstring> names;
    for (const auto& source:job.sources) {
        const auto name=source.filename().native();
        if (!names.insert(lower(name)).second)
            return {Text::ZipDuplicates,source,{}};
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

void runTransfer(HWND hwnd,Job job,std::shared_ptr<Transfer> transfer) {
    if (job.action==CompressZip || job.action==Extract) {
        auto result=job.action==Extract?extractArchive(job):compressZip(job);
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
    const auto status=perform(hwnd,job,*transfer);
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
        if (row.state!=Text::NotRun || SUCCEEDED(status) || status==COPYENGINE_E_USER_CANCELLED) continue;
        row.state=Text::Failed;
        row.detail=errorText(status);
    }
    OleUninitialize();
    std::lock_guard guard(transfer->lock);
    PostMessageW(hwnd,TransferReady,0,0);
}

void Window::queue(Job job) {
    if (job.sources.empty()) return;
    if (jobs.empty()) folderSizes.transfer(true);
    jobs.push_back(std::move(job));
    if (!transfer) runNext();
}

void Window::runNext() {
    transfer=std::make_shared<Transfer>();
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
        if ((job.action==Cut && (!basket.empty() || !tags.empty())) || (job.action==Recycle && !tags.empty())) {
            Changes moved;
            for (const auto& row:transfer->results) {
                if (row.state!=Text::Completed) continue;
                if (job.action==Recycle || !row.actual.empty()) moved.push_back({row.source,row.actual});
            }
            updateBasket(moved,false);
        }
        if (!transfer->moves.empty()) undo.push_back(std::move(transfer->moves));
        const auto sequence=job.clipboardSequence;
        if (sequence && std::all_of(transfer->results.begin(),transfer->results.end(),
            [](const auto& row){return row.state==Text::Completed;}) && OpenClipboard(hwnd)) {
            if (GetClipboardSequenceNumber()==sequence) EmptyClipboard();
            CloseClipboard();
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
    transfer.reset();
    jobs.pop_front();
    if (jobs.empty()) folderSizes.transfer(false);
    if (!jobs.empty()) runNext();
    layout();
    if (tool==Tool::Browse) for (int i=0;i<=int(dual);++i) refresh(i);
}
