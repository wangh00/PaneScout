#include "ui/glass.h"
#include "ui/menu.h"
#include "update.h"
#include "ids.h"
#include <objidl.h>
#include <gdiplus.h>
#include <uxtheme.h>
#include <dwmapi.h>

wstring controlText(HWND control) {
    wstring result(GetWindowTextLengthW(control) + 1, 0);
    result.resize(GetWindowTextW(control, result.data(), static_cast<int>(result.size())));
    return result;
}

void showError(HWND owner, const wstring& message) {
    MessageBoxW(owner, message.c_str(), L"Wclar", MB_OK | MB_ICONWARNING);
}

static constexpr wchar_t windowClass[] = L"Wclar.Window";
static int windows = 0;
static HWND broker;
static wstring brokerClass;
static HANDLE writerMutex;
static std::deque<Path> launches;
static constexpr UINT openWindow=WM_APP+27;
static bool started=false;

bool lastWindow() {
    if (windows!=1 || !launches.empty() || !cacheWriter) return false;
    const auto first=FindWindowExW(HWND_MESSAGE,nullptr,brokerClass.c_str(),nullptr);
    return first==broker && !FindWindowExW(HWND_MESSAGE,first,brokerClass.c_str(),nullptr);
}

static void claimWriter() {
    if (cacheWriter) return;
    const auto result=WaitForSingleObject(writerMutex,0);
    if (result!=WAIT_OBJECT_0 && result!=WAIT_ABANDONED) return;
    cacheWriter=true;
    updates.start();
    if (updates.panel) PostMessageW(updates.panel,Updates::changed,0,0);
}

void notifySettings(HWND source) {
    HWND target=nullptr;
    while ((target=FindWindowExW(HWND_MESSAGE,target,brokerClass.c_str(),nullptr)))
        PostMessageW(target,SettingsChanged,reinterpret_cast<WPARAM>(source),0);
}

static constexpr ULONG_PTR openFolder=0x50534301;

static LRESULT CALLBACK brokerProcedure(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==SettingsChanged) {
        if (!w) {
            if (cacheWriter) return 0;
            updates.readOptions();
            if (updates.panel) PostMessageW(updates.panel,Updates::changed,0,0);
            return 0;
        }
        EnumThreadWindows(GetCurrentThreadId(),[](HWND target,LPARAM source)->BOOL {
            wchar_t name[64];
            GetClassNameW(target,name,ARRAYSIZE(name));
            if (target!=reinterpret_cast<HWND>(source) && !wcscmp(name,windowClass))
                PostMessageW(target,SettingsChanged,0,0);
            return TRUE;
        },LPARAM(w));
        return 0;
    }
    if (msg==openWindow) {
        if (!started || launches.empty()) return 0;
        auto path=std::move(launches.front());
        launches.pop_front();
        return launch(path);
    }
    if (msg!=WM_COPYDATA) return DefWindowProcW(hwnd,msg,w,l);
    const auto& packet=*reinterpret_cast<const COPYDATASTRUCT*>(l);
    if (packet.dwData!=openFolder || packet.cbData<sizeof(wchar_t) ||
        packet.cbData%sizeof(wchar_t) || packet.cbData>32768*sizeof(wchar_t)) return FALSE;
    const auto text=static_cast<const wchar_t*>(packet.lpData);
    const auto length=packet.cbData/sizeof(wchar_t);
    if (wcsnlen(text,length)!=length-1) return FALSE;
    const Path folder(text);
    if (!folder.empty() && !folder.is_absolute()) return FALSE;
    launches.push_back(folder);
    if (started) PostMessageW(hwnd,openWindow,0,0);
    return TRUE;
}

static bool startInstance(HINSTANCE instance,const Path& profile,const Path& folder,bool separate) {
    const auto id=to_wstring(std::hash<wstring>{}(lower(profile.native())));
    brokerClass=L"Wclar.Instance."+id;
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr,exe,ARRAYSIZE(exe));
    const auto title=to_wstring(std::hash<wstring>{}(lower(exe)))+(IsUserAnAdmin()?L".admin":L".user");
    const auto mutex=CreateMutexW(nullptr,FALSE,(L"Local\\Wclar.Start."+id).c_str());
    const auto wait=WaitForSingleObject(mutex,5000);
    if (wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED) {
        CloseHandle(mutex);
        showError(nullptr,errorText(ERROR_BUSY));
        return false;
    }
    const auto unlock=[](HANDLE handle){ReleaseMutex(handle);CloseHandle(handle);};
    const std::unique_ptr<void,decltype(unlock)> startup(mutex,unlock);
    if (!separate && !Window::resume) {
        const auto target=FindWindowExW(HWND_MESSAGE,nullptr,brokerClass.c_str(),title.c_str());
        if (target) {
            DWORD pid;
            GetWindowThreadProcessId(target,&pid);
            const auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
            wchar_t image[32768];
            DWORD length=ARRAYSIZE(image);
            const bool matches=process && QueryFullProcessImageNameW(process,0,image,&length) && !_wcsicmp(exe,image);
            if (process) CloseHandle(process);
            if (matches) {
                AllowSetForegroundWindow(pid);
                COPYDATASTRUCT packet{openFolder,DWORD((folder.native().size()+1)*sizeof(wchar_t)),
                                      const_cast<wchar_t*>(folder.c_str())};
                DWORD_PTR opened=0;
                if (!SendMessageTimeoutW(target,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&packet),
                    SMTO_ABORTIFHUNG|SMTO_BLOCK,5000,&opened) || !opened)
                    showError(nullptr,errorText(ERROR_BUSY));
                return false;
            }
        }
    }
    if (!Window::initializeData(profile)) return false;
    WNDCLASSW channel{};
    channel.lpfnWndProc=brokerProcedure;
    channel.hInstance=instance;
    channel.lpszClassName=brokerClass.c_str();
    RegisterClassW(&channel);
    broker=CreateWindowExW(0,brokerClass.c_str(),separate?L"independent":title.c_str(),0,
                           0,0,0,0,HWND_MESSAGE,nullptr,instance,nullptr);
    if (!broker) {
        showError(nullptr,errorText(GetLastError()));
        return false;
    }
    writerMutex=CreateMutexW(nullptr,FALSE,(L"Local\\Wclar.Writer."+id).c_str());
    return true;
}

void applyTheme(int mode) {
    Window::theme=mode;
    DWORD light=1,len=sizeof(light);
    if (!mode) RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&len);
    night=mode==2 || (!mode && !light);
    white=night?RGB(28,29,32):RGB(255,255,255);
    ink=night?RGB(240,241,243):RGB(24,24,24);
    muted=night?RGB(176,180,189):RGB(98,98,98);
    line=night?RGB(64,67,73):RGB(228,228,228);
    panel=night?RGB(35,36,40):RGB(247,247,247);
    pale=night?RGB(53,55,61):RGB(238,238,238);
    accent=night?RGB(252,252,253):RGB(10,10,10);
    EnumThreadWindows(GetCurrentThreadId(),[](HWND target,LPARAM)->BOOL {
        wchar_t name[64];
        GetClassNameW(target,name,ARRAYSIZE(name));
        if (wcscmp(name,windowClass)) return TRUE;
        auto& w=*reinterpret_cast<Window*>(GetWindowLongPtrW(target,GWLP_USERDATA));
        if (!w.results) return TRUE;
        w.backdropLayout={};
        w.clearListFrame();
        for (const auto list:{w.panes[0].list,w.panes[1].list,w.log,w.results}) {
            ListView_SetBkColor(list,white);
            ListView_SetTextColor(list,ink);
            ListView_SetTextBkColor(list,white);
        }
        const BOOL dark=night;
        DwmSetWindowAttribute(target,20,&dark,sizeof(dark));
        RedrawWindow(target,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        return TRUE;
    },0);
}

void updateWindowsLanguage() {
    EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM) -> BOOL {
        wchar_t name[64];
        GetClassNameW(hwnd,name,ARRAYSIZE(name));
        if (wcscmp(name,windowClass)==0)
            reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA))->updateLanguage();
        return TRUE;
    },0);
}

struct LaunchRequest {
    const Path& path;
    const Tab* tab;
};

bool launch(const Path& path,const Tab* detached) {
    LaunchRequest request{path,detached};
    const UINT dpi = GetDpiForSystem();
    const int width = std::min(GetSystemMetrics(SM_CXSCREEN) - 40, MulDiv(1200, dpi, 96));
    const int height = std::min(GetSystemMetrics(SM_CYSCREEN) - 90, MulDiv(760, dpi, 96));
    const auto hwnd = CreateWindowExW(0, windowClass, L"Wclar", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, nullptr, GetModuleHandleW(nullptr),
        &request);
    if (!hwnd) {
        showError(nullptr, errorText(GetLastError()));
        return false;
    }
    const MARGINS margins{1,1,1,1};
    DwmExtendFrameIntoClientArea(hwnd,&margins);
    auto& window=*reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    const auto style=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
    SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style|WS_EX_LAYERED);
    const bool layered=SetLayeredWindowAttributes(hwnd,0,0,LWA_ALPHA);
    if (!layered) SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_FRAME|RDW_UPDATENOW);
    window.firstFrame=false;
    if (!layered) return true;
    if (!window.animate || IsZoomed(hwnd) || IsIconic(hwnd)) {
        window.finishLaunch();
        return true;
    }
    RECT rect;
    GetWindowRect(hwnd,&rect);
    window.launchPosition={rect.left,rect.top};
    window.play(window.launchMotion,320);
    return true;
}

void Window::finishLaunch() {
    launchMotion={};
    SetLayeredWindowAttributes(hwnd,0,255,LWA_ALPHA);
    SetWindowLongPtrW(hwnd,GWL_EXSTYLE,GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&~WS_EX_LAYERED);
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_FRAME|RDW_UPDATENOW);
}

LRESULT CALLBACK windowProcedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    auto window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg==WM_NCCALCSIZE) {
        if (IsZoomed(hwnd)) {
            auto& rect=*reinterpret_cast<RECT*>(l);
            const auto dpi=GetDpiForWindow(hwnd);
            const int padding=GetSystemMetricsForDpi(SM_CXPADDEDBORDER,dpi);
            InflateRect(&rect,-GetSystemMetricsForDpi(SM_CXSIZEFRAME,dpi)-padding,
                             -GetSystemMetricsForDpi(SM_CYSIZEFRAME,dpi)-padding);
        }
        return 0;
    }
    if (msg==WM_NCACTIVATE) return DefWindowProcW(hwnd,msg,w,-1);
    if (msg == WM_CREATE) {
        ++windows;
        window = new Window;
        window->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
        const auto& request=*static_cast<LaunchRequest*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        window->create(request.path,request.tab);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete window;
        if (--windows == 0 && launches.empty()) {
            DestroyWindow(broker);
            PostQuitMessage(0);
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
    if ((msg==WM_ACTIVATE && LOWORD(w)!=WA_INACTIVE) || msg==WM_CLOSE) claimWriter();
    if (msg==WM_CLOSE && window && updates.onExit && updates.ready && !updates.busy &&
        !window->transfer && !window->shellWorkers && lastWindow() && updates.notify())
        updates.install(*window,false);
    if (window) return window->message(msg, w, l);
    return DefWindowProcW(hwnd, msg, w, l);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc;
    const auto args=CommandLineToArgvW(GetCommandLineW(),&argc);
    const wstring arg=argc>1?args[1]:L"";
    if (arg==L"--create-symlink") {
        if (argc!=4) {
            LocalFree(args);
            return ERROR_INVALID_PARAMETER;
        }
        const Path link=args[2],source=args[3];
        LocalFree(args);
        if (!link.is_absolute() || !source.is_absolute() || !validName(link.filename().native()))
            return ERROR_INVALID_NAME;
        return int(createSymbolicLink(link,source,0));
    }
    OleInitialize(nullptr);
    if (argc==4 && arg==L"--shell-menu") {
        const auto mapping=reinterpret_cast<HANDLE>(_wcstoui64(args[2],nullptr,10));
        const auto length=_wcstoui64(args[3],nullptr,10);
        LocalFree(args);
        const auto result=runShellMenu(mapping,length);
        OleUninitialize();
        return result;
    }
    const bool separate=arg==L"--new-process";
    const wstring path=separate?(argc>2?args[2]:L""):arg;
    const DWORD pid=argc==3?wcstoul(args[2],nullptr,10):0;
    LocalFree(args);
    const auto profile=knownFolder(FOLDERID_Profile);
    if (profile.empty()) {
        showError(nullptr,tr(Text::ProfileUnavailable));
        OleUninitialize();
        return 1;
    }
    if (pid && (arg==L"--update-restart" || arg==L"--update-exit")) {
        Window::data=profile/L".wclar";
        const auto code=applyUpdate(pid,arg==L"--update-restart");
        OleUninitialize();
        return code;
    }
    Window::resume=pid && arg==L"--updated";
    const auto initial=!path.empty() && !Window::resume?absolutePath(path,std::filesystem::current_path()):Path{};
    if (!startInstance(instance,profile,initial,separate)) {
        OleUninitialize();
        return 0;
    }
    claimWriter();
    if (!cacheWriter) updates.readOptions();
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_HOTKEY_CLASS};
    InitCommonControlsEx(&controls);
    BufferedPaintInit();
    ULONG_PTR token;
    Gdiplus::GdiplusStartupInput options;
    Gdiplus::GdiplusStartup(&token, &options, nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = windowProcedure;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    LoadIconMetric(instance,MAKEINTRESOURCEW(ID_APP_ICON),LIM_LARGE,&wc.hIcon);
    LoadIconMetric(instance,MAKEINTRESOURCEW(ID_APP_ICON),LIM_SMALL,&wc.hIconSm);
    wc.lpszClassName = windowClass;
    const auto mainClass=RegisterClassExW(&wc);
    Window::independent=separate;
    Window::restoreStartup=!separate && initial.empty() && !Window::resume;
    launch(initial);
    while (!Window::startup.empty()) {
        if (!launch({})) break;
    }
    Window::startup.clear();
    started=true;
    for (size_t i=0;i<launches.size();++i) PostMessageW(broker,openWindow,0,0);
    if (windows && pid && arg==L"--updated") {
        updateStarted(pid);
        DeleteFileW((Window::data/L"Updates"/L"session.json").c_str());
    }
    MSG msg;
    while ((windows || !launches.empty()) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message==WM_XBUTTONDOWN || msg.message==WM_XBUTTONUP) {
            const auto root=GetAncestor(msg.hwnd,GA_ROOT);
            if (root!=msg.hwnd && GetClassLongPtrW(root,GCW_ATOM)==mainClass) {
                auto& window=*reinterpret_cast<Window*>(GetWindowLongPtrW(root,GWLP_USERDATA));
                if (window.tool==Tool::Shell && window.shellPage!=RecyclePage) {
                    if (msg.message==WM_XBUTTONUP) window.message(msg.message,msg.wParam,msg.lParam);
                    continue;
                }
            }
        }
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            const auto root = GetAncestor(msg.hwnd, GA_ROOT);
            if (GetClassLongPtrW(root,GCW_ATOM)==mainClass) {
                auto window=reinterpret_cast<Window*>(GetWindowLongPtrW(root,GWLP_USERDATA));
                if (window && window->key(msg)) continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DestroyIcon(wc.hIcon);
    DestroyIcon(wc.hIconSm);
    Gdiplus::GdiplusShutdown(token);
    BufferedPaintUnInit();
    OleUninitialize();
    return 0;
}
