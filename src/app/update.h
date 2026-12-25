#pragma once
#include "ui/window.h"
#include <ctime>

struct Release {
    wstring version, hash, en, zh;
    DWORD size=0;
};

struct Updates {
    Release latest;
    bool automatic=true, onExit=false, ready=false, busy=false, downloading=false;
    int route=0;
    std::time_t checked=0, later=0;
    wstring skipped;
    Text status=Text::UpdateIdle;
    HWND panel{};
    static constexpr UINT changed=WM_APP+25;

    void readOptions();
    void start();
    void save();
    void run(bool download,bool manual);
    void cancel();
    int progress() const;
    bool notify() const;
    bool install(Window& window,bool restart);
};
inline Updates updates;
const wchar_t* currentVersion();
int applyUpdate(DWORD pid,bool restart);
void updateStarted(DWORD pid);
bool lastWindow();
