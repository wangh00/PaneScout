#include "update.h"
#include "ids.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <winrt/Windows.Data.Json.h>
#include <fstream>
#include <thread>

using namespace winrt::Windows::Data::Json;

const wchar_t* currentVersion() { return WCLAR_VERSION; }

namespace {
constexpr DWORD maxManifest=64*1024, maxExe=16*1024*1024;
constexpr int day=24*60*60;
Path directory;
Path manifest,package,helper;

std::string readFile(const Path& path,DWORD limit) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    if (!input || input.tellg()<=0 || input.tellg()>limit) return {};
    std::string bytes(size_t(input.tellg()),'\0');
    input.seekg(0);
    if (!input.read(bytes.data(),bytes.size())) return {};
    return bytes;
}

bool store(const Path& file,const std::string& bytes) {
    const Path tmp=file.wstring()+L"."+to_wstring(GetCurrentProcessId())+L".tmp";
    const auto handle=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);
    if (handle==INVALID_HANDLE_VALUE) return false;
    DWORD count;
    const bool written=WriteFile(handle,bytes.data(),DWORD(bytes.size()),&count,nullptr) && count==bytes.size();
    CloseHandle(handle);
    if (written && MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

using Digest=std::array<BYTE,32>;
bool sha256(const std::string& bytes,Digest& digest) {
    BCRYPT_ALG_HANDLE alg;
    if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return false;
    const auto result=BCryptHash(alg,nullptr,0,(PUCHAR)bytes.data(),ULONG(bytes.size()),digest.data(),ULONG(digest.size()));
    BCryptCloseAlgorithmProvider(alg,0);
    return result>=0;
}

bool matches(const std::string& bytes,const Release& release) {
    Digest digest;
    if (bytes.size()!=release.size || !sha256(bytes,digest)) return false;
    constexpr wchar_t hex[]=L"0123456789ABCDEF";
    wstring value;
    for (const auto byte:digest) {
        value+=hex[byte>>4];
        value+=hex[byte&15];
    }
    return value==release.hash;
}

bool authentic(const std::string& payload,const winrt::hstring& signature) {
    Digest hash;
    BYTE sig[64];
    DWORD size=sizeof(sig);
    if (!CryptStringToBinaryW(signature.c_str(),signature.size(),CRYPT_STRING_BASE64,sig,&size,nullptr,nullptr) ||
        size!=sizeof(sig) || !sha256(payload,hash)) return false;
    const auto resource=FindResourceW(nullptr,MAKEINTRESOURCEW(ID_UPDATE_KEY),RT_RCDATA);
    if (!resource) return false;
    const auto data=static_cast<PUCHAR>(LockResource(LoadResource(nullptr,resource)));
    BCRYPT_ALG_HANDLE alg;
    if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_ECDSA_P256_ALGORITHM,nullptr,0)<0) return false;
    BCRYPT_KEY_HANDLE key;
    bool ok=false;
    if (BCryptImportKeyPair(alg,nullptr,BCRYPT_ECCPUBLIC_BLOB,&key,data,SizeofResource(nullptr,resource),0)>=0) {
        ok=BCryptVerifySignature(key,nullptr,hash.data(),ULONG(hash.size()),sig,size,0)>=0;
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(alg,0);
    return ok;
}

using Version=std::array<unsigned,3>;
Version versionOf(const wstring& text) {
    Version parts{};
    size_t offset=0;
    for (auto& part:parts) {
        const auto start=offset;
        while (offset<text.size() && text[offset]>=L'0' && text[offset]<=L'9') {
            part=part*10+(text[offset++]-L'0');
            if (part>65535) return {};
        }
        if (offset==start || (offset-start>1 && text[start]==L'0')) return {};
        if (&part!=&parts.back() && text[offset++]!=L'.') return {};
    }
    return offset==text.size()?parts:Version{};
}

Release parse(const std::string& bytes) {
    try {
        const auto envelope=JsonObject::Parse(winrt::to_hstring(bytes));
        const auto payload=envelope.GetNamedString(L"payload");
        if (!authentic(winrt::to_string(payload),envelope.GetNamedString(L"signature"))) return {};
        const auto value=JsonObject::Parse(payload);
        const auto size=value.GetNamedNumber(L"size");
        const wstring version=value.GetNamedString(L"version").c_str();
        // PaneScout clients verify this signed identifier and wait for the original restart event.
        if (value.GetNamedString(L"product")!=L"PaneScout" || versionOf(version)==Version{} ||
            size<1 || size>maxExe || size!=DWORD(size)) return {};
        return {version,value.GetNamedString(L"sha256").c_str(),value.GetNamedString(L"en").c_str(),
                value.GetNamedString(L"zh").c_str(),DWORD(size)};
    } catch (const winrt::hresult_error&) {
        return {};
    }
}

struct UpdateJob {
    std::atomic_bool cancelled=false,done=false;
    std::atomic<DWORD> received=0;
    std::string bytes;
    Release release;
    Text result=Text::UpdateOffline;
    bool manual=false;

    bool fetch(const wchar_t* host,const wstring& path,DWORD limit) {
        bytes.clear();
        received=0;
        using Http=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
        Http session(WinHttpOpen(L"Wclar/" WCLAR_VERSION,WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0),WinHttpCloseHandle);
        if (!session) return false;
        WinHttpSetTimeouts(session.get(),5000,5000,8000,10000);
        Http connection(WinHttpConnect(session.get(),host,INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
        if (!connection) return false;
        Http request(WinHttpOpenRequest(connection.get(),L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH),WinHttpCloseHandle);
        if (!request || cancelled) return false;
        DWORD policy=WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
        WinHttpSetOption(request.get(),WINHTTP_OPTION_AUTOLOGON_POLICY,&policy,sizeof(policy));
        if (!WinHttpSendRequest(request.get(),nullptr,0,nullptr,0,0,0) ||
            !WinHttpReceiveResponse(request.get(),nullptr)) return false;
        DWORD status,length=sizeof(status);
        if (!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                nullptr,&status,&length,nullptr)) return false;
        if (status==404) result=Text::UpdateMissing;
        if (status!=200) return false;
        char block[32768];
        DWORD count;
        while (!cancelled && WinHttpReadData(request.get(),block,sizeof(block),&count)) {
            if (!count) return true;
            if (bytes.size()+count>limit) return false;
            bytes.append(block,count);
            received=DWORD(bytes.size());
        }
        return false;
    }

    void execute(bool download,int route) {
        const wstring repo=L"/wangh00/Wclar/releases/";
        const auto path=repo+(download?L"download/v"+release.version+L"/Wclar.exe":L"latest/download/update.json");
        const auto get=[&](const wchar_t* host,const wstring& url) {
            if (!fetch(host,url,download?release.size:maxManifest)) return false;
            if (!download) release=parse(bytes);
            if (download?matches(bytes,release):release.size!=0) return true;
            result=Text::UpdateInvalid;
            return false;
        };
        if (!download && !route && get(L"wclar.whyyzs.de",L"/update.json")) {
            result=Text::UpdateFound;
            return;
        }
        if (cancelled) return;
        const bool ok=route==2?get(L"gh-proxy.com",L"/https://github.com"+path):get(L"github.com",path);
        if (ok) result=download?Text::UpdateReady:Text::UpdateFound;
    }
};
std::shared_ptr<UpdateJob> job;

void refresh() {
    EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM)->BOOL {
        wchar_t name[64];
        GetClassNameW(hwnd,name,ARRAYSIZE(name));
        if (!wcscmp(name,L"Wclar.Window")) InvalidateRect(hwnd,nullptr,FALSE);
        return TRUE;
    },0);
    if (updates.panel) PostMessageW(updates.panel,Updates::changed,0,0);
}

void CALLBACK checkDaily(HWND,UINT,UINT_PTR timer,DWORD) {
    KillTimer(nullptr,timer);
    const auto age=std::time(nullptr)-updates.checked;
    const int delay=age>=0 && age<day?day-int(age):0;
    if (updates.automatic && !updates.busy && !delay) updates.run(false,false);
    SetTimer(nullptr,0,(delay?delay:day)*1000,checkDaily);
}

void CALLBACK poll(HWND,UINT,UINT_PTR timer,DWORD) {
    if (!job->done) {
        if (updates.panel && updates.downloading) PostMessageW(updates.panel,Updates::changed,1,0);
        return;
    }
    KillTimer(nullptr,timer);
    const auto finished=std::move(job);
    auto& state=updates;
    state.busy=false;
    state.status=finished->cancelled?Text::Cancelled:finished->result;
    if (state.status==Text::UpdateReady) {
        state.ready=store(package,finished->bytes);
        if (!state.ready) state.status=Text::UpdateWrite;
    }
    if (state.status==Text::UpdateFound) {
        if (finished->release.version!=state.latest.version) state.later=0;
        if (versionOf(finished->release.version)>=versionOf(state.latest.version)) {
            state.latest=finished->release;
            state.ready=false;
            if (!store(manifest,finished->bytes)) state.status=Text::UpdateWrite;
        }
        if (versionOf(state.latest.version)<=versionOf(WCLAR_VERSION)) {
            state.latest={};
            state.status=Text::UpdateCurrent;
            DeleteFileW(package.c_str());
        }
        if (state.latest.size && matches(readFile(package,maxExe),state.latest)) {
            state.ready=true;
            state.status=Text::UpdateReady;
        }
        if (finished->manual) {
            state.skipped.clear();
            state.later=0;
        }
        state.save();
    }
    refresh();
    if (state.status==Text::UpdateFound && !finished->manual && state.onExit && state.notify())
        state.run(true,false);
}
}

void Updates::readOptions() {
    const auto bytes=readFile(Window::data/L"Updates"/L"options.json",4096);
    if (!bytes.empty()) {
        try {
            const auto settings=JsonObject::Parse(winrt::to_hstring(bytes));
            automatic=settings.GetNamedBoolean(L"automatic",true);
            onExit=settings.GetNamedBoolean(L"onExit",false) && automatic;
            route=std::clamp(int(settings.GetNamedNumber(L"route",0)),0,2);
            checked=std::time_t(settings.GetNamedNumber(L"checked",0));
            later=std::time_t(settings.GetNamedNumber(L"later",0));
            skipped=settings.GetNamedString(L"skip",L"").c_str();
        } catch (const winrt::hresult_error&) {
            status=Text::UpdateWrite;
        }
    }
}

void Updates::start() {
    directory=Window::data/L"Updates";
    CreateDirectoryW(directory.c_str(),nullptr);
    manifest=directory/L"update.json";
    package=directory/L"Wclar.new.exe";
    helper=directory/L"Wclar.previous.exe";
    readOptions();
    const auto cached=readFile(manifest,maxManifest);
    if (!cached.empty()) {
        latest=parse(cached);
        if (!latest.size) status=Text::UpdateInvalid;
        if (latest.size && versionOf(latest.version)<=versionOf(WCLAR_VERSION)) {
            latest={};
            status=Text::UpdateCurrent;
            DeleteFileW(package.c_str());
        }
        if (latest.size) {
            ready=matches(readFile(package,maxExe),latest);
            status=ready?Text::UpdateReady:Text::UpdateFound;
        }
    }
    if (DeleteFileW((directory/L"failed").c_str())) {
        status=Text::UpdateFailed;
        onExit=false;
        save();
    }
    SetTimer(nullptr,0,5000,checkDaily);
}

void Updates::save() {
    JsonObject options;
    options.SetNamedValue(L"automatic",JsonValue::CreateBooleanValue(automatic));
    options.SetNamedValue(L"onExit",JsonValue::CreateBooleanValue(onExit));
    options.SetNamedValue(L"route",JsonValue::CreateNumberValue(route));
    options.SetNamedValue(L"checked",JsonValue::CreateNumberValue(double(checked)));
    options.SetNamedValue(L"later",JsonValue::CreateNumberValue(double(later)));
    options.SetNamedValue(L"skip",JsonValue::CreateStringValue(skipped));
    const bool saved=store(directory/L"options.json",winrt::to_string(options.Stringify()));
    if (!saved) status=Text::UpdateWrite;
    if (saved) notifySettings(nullptr);
    refresh();
}

bool Updates::notify() const {
    return latest.size && skipped!=latest.version && std::time(nullptr)>=later;
}

int Updates::progress() const {
    return busy && downloading?int(job->received*100ULL/latest.size):0;
}

void Updates::cancel() {
    job->cancelled=true;
}

void Updates::run(bool download,bool manual) {
    if (busy) return;
    busy=true;
    downloading=download;
    status=download?Text::UpdateDownloading:Text::UpdateChecking;
    job=std::make_shared<UpdateJob>();
    job->manual=manual;
    job->release=latest;
    if (!download) {
        checked=std::time(nullptr);
        save();
    }
    std::thread([task=job,download,source=route] {
        const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        task->execute(download,source);
        if (SUCCEEDED(hr)) CoUninitialize();
        task->done=true;
    }).detach();
    SetTimer(nullptr,0,120,poll);
    refresh();
}

namespace {
Path runningImage() {
    wchar_t path[32768];
    GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    return path;
}

winrt::handle spawn(const Path& image,const wstring& options) {
    auto command=L"\""+image.wstring()+L"\" "+options;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(image.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,
                        image.parent_path().c_str(),&startup,&process)) return {};
    CloseHandle(process.hThread);
    return winrt::handle(process.hProcess);
}

wstring signalName(DWORD pid) {
    return L"Local\\PaneScout.Update."+to_wstring(pid);
}

winrt::handle signal() {
    return winrt::handle(CreateEventW(nullptr,TRUE,FALSE,signalName(GetCurrentProcessId()).c_str()));
}

// A new process alone does not guarantee that the window finished initializing.
bool launchUpdated(const Path& target) {
    const auto event=signal();
    if (!event) return false;
    const auto process=spawn(target,L"--updated "+to_wstring(GetCurrentProcessId()));
    if (!process) return false;
    const HANDLE handles[]{event.get(),process.get()};
    const auto result=WaitForMultipleObjects(2,handles,FALSE,30000);
    if (result==WAIT_OBJECT_0) return true;
    if (result!=WAIT_TIMEOUT) return false;
    if (WaitForSingleObject(event.get(),0)==WAIT_OBJECT_0) return true;
    if (TerminateProcess(process.get(),ERROR_TIMEOUT)) WaitForSingleObject(process.get(),5000);
    return false;
}
}

void updateStarted(DWORD pid) {
    winrt::handle event(OpenEventW(EVENT_MODIFY_STATE,FALSE,signalName(pid).c_str()));
    if (event) SetEvent(event.get());
}

bool Updates::install(Window& window,bool restart) {
    if (!lastWindow() || window.transfer || window.shellWorkers) {
        status=Text::UpdateBusy;
        return false;
    }
    status=Text::UpdateFailed;
    const auto image=runningImage();
    if (IsUserAnAdmin() || image.parent_path()==directory) return false;
    winrt::handle event=signal();
    if (!event) return false;
    const auto selected=parse(readFile(manifest,maxManifest));
    if (selected.version!=latest.version || selected.hash!=latest.hash || !matches(readFile(package,maxExe),latest)) {
        ready=false;
        return false;
    }
    const auto backup=readFile(image,maxExe);
    if (backup.empty() || !store(helper,backup)) return false;
    const auto lock=CreateFileW(helper.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if (lock==INVALID_HANDLE_VALUE) return false;
    winrt::handle held(lock);
    if (readFile(helper,maxExe)!=backup) return false;
    if (restart && !window.saveSession()) return false;
    const wstring mode=restart?L"--update-restart ":L"--update-exit ";
    const auto process=spawn(helper,mode+to_wstring(GetCurrentProcessId()));
    const HANDLE handles[]{event.get(),process.get()};
    if (process && WaitForMultipleObjects(2,handles,FALSE,5000)==WAIT_OBJECT_0) return true;
    if (restart) DeleteFileW((directory/L"session.json").c_str());
    return false;
}

int applyUpdate(DWORD pid,bool restart) {
    const auto folder=Window::data/L"Updates";
    const auto previous=folder/L"Wclar.previous.exe";
    if (runningImage()!=previous || IsUserAnAdmin()) return 1;
    winrt::handle parent(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    wchar_t path[32768];
    DWORD size=ARRAYSIZE(path);
    if (!parent || !QueryFullProcessImageNameW(parent.get(),0,path,&size)) return 1;
    const Path target(path);
    const auto original=readFile(previous,maxExe);
    if (original.empty() || readFile(target,maxExe)!=original || target.parent_path()==folder) return 1;
    const auto release=parse(readFile(folder/L"update.json",maxManifest));
    const auto next=folder/L"Wclar.new.exe";
    if (versionOf(release.version)<=versionOf(WCLAR_VERSION) || !matches(readFile(next,maxExe),release)) return 1;
    const auto access=CreateFileW(path,DELETE,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if (access==INVALID_HANDLE_VALUE) return 1;
    CloseHandle(access);
    updateStarted(pid);
    if (WaitForSingleObject(parent.get(),30000)!=WAIT_OBJECT_0 || readFile(target,maxExe)!=original) return 1;

    const auto replace=[&] {
        if (!MoveFileExW(next.c_str(),path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_COPY_ALLOWED|MOVEFILE_WRITE_THROUGH))
            return false;
        const auto lock=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        if (lock==INVALID_HANDLE_VALUE) return false;
        winrt::handle held(lock);
        if (!matches(readFile(target,maxExe),release)) return false;
        return !restart || launchUpdated(target);
    };
    if (replace()) return 0;
    store(folder/L"failed","1");
    if (readFile(target,maxExe)!=original && !CopyFileW(previous.c_str(),path,FALSE)) return 1;
    if (restart && readFile(target,maxExe)==original)
        spawn(target,L"--updated "+to_wstring(GetCurrentProcessId()));
    return 1;
}
