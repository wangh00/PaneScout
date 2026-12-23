#pragma once
#include "menu.h"
#include <winrt/base.h>

constexpr int actionCount=3;
enum class ShellMode { Suggestions, Native, Extended };
struct ShellChannel;

struct ShellSession {
    winrt::handle process,signal;
    ShellChannel* channel=nullptr;
    vector<Path> paths;
    DWORD pid=0;
    int received=0;
    HBITMAP icons[actionCount]{};
    ~ShellSession();

    static std::shared_ptr<ShellSession> start(Window& window,POINT point,ShellMode mode,vector<Path>&& paths);
    void choose(int action);
    bool receive(Popup* rows,int& count);
};

struct Archiver {
    Path program;
    LPCWSTR name,extension;
};
vector<Archiver> installedArchivers();
void compressWith(Window& owner,const Archiver& app,int option,const vector<Path>& paths,const wstring& stem);
