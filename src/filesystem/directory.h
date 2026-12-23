#pragma once
#include "app/language.h"
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unordered_set>

using std::wstring;
using std::vector;
using std::to_wstring;
using Path = std::filesystem::path;
using Bytes = unsigned long long;
using ChangedPaths = std::unordered_set<wstring>;
enum class SizeMode { Smart, Automatic, Hover, Manual, Off };
constexpr UINT FolderChanged = WM_APP + 11;
constexpr UINT DirectoryReady = WM_APP + 1;
constexpr UINT DirectoryChanged = WM_APP + 2;
constexpr UINT PreviewReady = WM_APP + 3;
constexpr UINT TransferReady = WM_APP + 4;
constexpr UINT TransferProgress = WM_APP + 5;

bool identity(const Path& path,DWORD& volume,Bytes& id,BY_HANDLE_FILE_INFORMATION* details=nullptr);
wstring errorText(DWORD code);
wstring formatSize(Bytes bytes);
wstring formatTime(FILETIME time);
wstring lower(wstring value);
Path absolutePath(wstring text, const Path& base);
Path knownFolder(REFKNOWNFOLDERID id);

struct Entry {
    wstring name;
    std::shared_ptr<const Path> folder;
    FILETIME modified;
    Bytes size;
    DWORD attributes;

    Path path() const { return *folder / name; }
    bool directory() const { return attributes & FILE_ATTRIBUTE_DIRECTORY; }
    LPCWSTR extension() const { return PathFindExtensionW(name.c_str()); }
};

struct Query {
    wstring name, extensions;
    Bytes minimum = 0, maximum = 0;
    unsigned days = 0;
};

struct Batch {
    wstring status, hint;
    vector<std::pair<Path,Bytes>> folderTotals;
    bool includeHidden=false;
    vector<Entry> items;
    vector<const Entry*> order;
    size_t scanned = 0;
    unsigned skipped = 0;
    DWORD error = 0;
    bool finished = false, limited = false, stopped = false;
};

struct Scan {
    Path sizeCache;
    ChangedPaths changes;
    bool overflow=false;
    ULONGLONG opened=GetTickCount64();
    bool network=false;
    HANDLE cancelled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic_bool stopSearch = false;
    std::mutex lock;
    std::condition_variable space;
    std::deque<Batch> pending;
    vector<vector<Entry>> storage;

    ~Scan() { CloseHandle(cancelled); }
    void cancel();
    void changed(HWND window,int side,ChangedPaths paths,bool lost);
    bool send(HWND window, int side, Batch batch);
};

bool sortRows(vector<const Entry*>& rows, int column, bool descending, HANDLE cancelled, bool mixFolders=false);
void readDirectory(HWND window, int side, std::shared_ptr<Scan> scan, Path root,
                   bool hidden, int column, bool descending, bool recursive, Query query, bool downloads);
