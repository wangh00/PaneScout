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
#include <unordered_map>

using std::wstring;
using std::vector;
using std::to_wstring;
using Path = std::filesystem::path;
using Bytes = unsigned long long;
using ChangedPaths = std::unordered_set<wstring>;
inline std::atomic_bool cacheWriter=false;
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

enum Visibility : unsigned { HiddenFiles=1, ProtectedFiles=2 };

inline unsigned visibilityOf(DWORD attributes) {
    if (!(attributes&FILE_ATTRIBUTE_HIDDEN)) return 0;
    return attributes&FILE_ATTRIBUTE_SYSTEM?ProtectedFiles:HiddenFiles;
}

struct Entry {
    wstring name;
    std::shared_ptr<const Path> folder;
    FILETIME modified;
    Bytes size;
    DWORD attributes;
    FILETIME created{};

    Path path() const { return *folder / name; }
    bool directory() const { return attributes & FILE_ATTRIBUTE_DIRECTORY; }
    bool canMeasure() const {
        constexpr DWORD skip=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|
                             FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;
        return directory() && !(attributes&skip);
    }
    LPCWSTR extension() const { return PathFindExtensionW(name.c_str()); }
};

struct Query {
    wstring name, extensions;
    Bytes minimum = 0, maximum = 0;
    unsigned days = 0;
};

struct MediaInfo {
    ULONG width=0,height=0;
    Bytes duration=0;
    void read(const Path& path,DWORD flags);
    wstring dimensionsText() const;
    wstring durationText() const;
};

using MediaValues=std::unordered_map<const Entry*,MediaInfo>;

struct Batch {
    MediaValues media;
    wstring status, hint;
    vector<std::pair<Path,Bytes>> folderTotals;
    unsigned includeHidden=0;
    vector<Entry> items;
    vector<const Entry*> order;
    size_t scanned = 0;
    unsigned skipped = 0;
    DWORD error = 0;
    bool finished = false, limited = false, stopped = false;
};

struct Watch;

inline constexpr size_t searchPage=10000;

struct Scan {
    size_t resultLimit=searchPage;
    std::unordered_map<wstring,std::unordered_map<wstring,unsigned>> tagged;
    Path sizeCache;
    std::shared_ptr<Watch> pendingWatch;
    bool watchingSizes=false, localSizes=false;
    ULONGLONG sizeTime() const { return watchingSizes?opened:GetTickCount64(); }
    ChangedPaths changes;
    bool overflow=false;
    ULONGLONG opened=GetTickCount64();
    bool network=false, mediaFilter=false, createdFilter=false;
    HANDLE cancelled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic_bool stopSearch = false;
    std::mutex lock;
    std::condition_variable space;
    std::deque<Batch> pending;
    vector<vector<Entry>> storage;

    ~Scan() { CloseHandle(cancelled); }
    void cancel();
    void changed(HWND window,int side,ChangedPaths paths,bool lost,const Path& root={});
    bool send(HWND window, int side, Batch batch);
};

// The first page stays in insertion order until an extra match makes ranking necessary.
struct SearchPage {
    Batch& batch;
    const Scan& scan;
    int column;
    bool descending;
    HRESULT apartment=E_FAIL;
    ~SearchPage() { if (SUCCEEDED(apartment)) CoUninitialize(); }
    void consider(Entry& entry);
};

bool sortBatch(Batch& batch,const Scan& scan,int column,bool descending,bool mixFolders=false);
bool sortRows(vector<const Entry*>& rows, int column, bool descending, HANDLE cancelled, bool mixFolders=false,
              const MediaValues* media=nullptr);
wstring attributeText(DWORD flags);
void readDirectory(HWND window, int side, std::shared_ptr<Scan> scan, Path root,
                   unsigned hidden, int column, bool descending, bool recursive, Query query, bool downloads);
