#include "ui/glass.h"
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
    MessageBoxW(owner, message.c_str(), L"PaneScout", MB_OK | MB_ICONWARNING);
}

static constexpr wchar_t windowClass[] = L"PaneScout.Window";
static int windows = 0;

void updateWindowsLanguage() {
    EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM) -> BOOL {
        wchar_t name[64];
        GetClassNameW(hwnd,name,ARRAYSIZE(name));
        if (wcscmp(name,windowClass)==0)
            reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA))->updateLanguage();
        return TRUE;
    },0);
}

void launch(const Path& path) {
    const UINT dpi = GetDpiForSystem();
    const int width = std::min(GetSystemMetrics(SM_CXSCREEN) - 40, MulDiv(1200, dpi, 96));
    const int height = std::min(GetSystemMetrics(SM_CYSCREEN) - 90, MulDiv(760, dpi, 96));
    const auto hwnd = CreateWindowExW(0, windowClass, L"PaneScout", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, nullptr, GetModuleHandleW(nullptr),
        const_cast<Path*>(&path));
    if (!hwnd) {
        showError(nullptr, errorText(GetLastError()));
        return;
    }
    const MARGINS margins{1,1,1,1};
    DwmExtendFrameIntoClientArea(hwnd,&margins);
    auto& window=*reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    const auto style=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
    if (window.animate) SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style|WS_EX_LAYERED);
    const bool fade=window.animate && SetLayeredWindowAttributes(hwnd,0,0,LWA_ALPHA);
    if (window.animate && !fade) SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    if (fade) {
        RECT rect;
        GetWindowRect(hwnd,&rect);
        window.launchPosition={rect.left,rect.top};
        window.play(window.launchMotion,320);
        if (IsZoomed(hwnd) || IsIconic(hwnd) || !window.animate) window.finishLaunch();
    }
}

void Window::finishLaunch() {
    launchMotion={};
    SetLayeredWindowAttributes(hwnd,0,255,LWA_ALPHA);
    SetWindowLongPtrW(hwnd,GWL_EXSTYLE,GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&~WS_EX_LAYERED);
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_FRAME);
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
        window->create(*static_cast<Path*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete window;
        if (--windows == 0) PostQuitMessage(0);
        return DefWindowProcW(hwnd, msg, w, l);
    }
    if (window) return window->message(msg, w, l);
    return DefWindowProcW(hwnd, msg, w, l);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    OleInitialize(nullptr);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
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
    RegisterClassExW(&wc);
    int argc;
    const auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    launch(argc > 1 ? absolutePath(args[1], std::filesystem::current_path()) : Path{});
    LocalFree(args);
    MSG msg;
    while (windows && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
            const auto root = GetAncestor(msg.hwnd, GA_ROOT);
            auto window = reinterpret_cast<Window*>(GetWindowLongPtrW(root, GWLP_USERDATA));
            if (window && window->key(msg)) continue;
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
