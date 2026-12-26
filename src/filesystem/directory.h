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
#include <functional>
#include <deque>
#include <filesystem>
#include <memory>
#include <map>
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
    wstring content;
    bool flat=false;
};

struct MediaInfo {
    ULONG width=0,height=0;
    Bytes duration=0;
    void read(const Path& path,DWORD flags);
    wstring dimensionsText() const;
    wstring durationText() const;
};

struct ColumnValue : MediaInfo {
    wstring text;
    Bytes number=0;
    void load(const Entry& entry,int column,bool withMedia);
};
using MediaValues=std::unordered_map<const Entry*,ColumnValue>;

struct Scan;
struct RowFilters {
    struct Filter {
        int option;
        wstring value;
        bool operator==(const Filter&) const = default;
    };
    std::map<int,Filter> filters;
    wstring filter;
    bool operator==(const RowFilters&) const = default;
    bool matchesProperties(const Entry& entry) const;
    bool accepts(const Entry& entry,Bytes now,Bytes size,const MediaInfo* info) const;
};

struct Batch {
    std::shared_ptr<Batch> remainder;
    MediaValues media;
    void loadColumn(const Entry* item,int column,bool withMedia,const MediaInfo* cached=nullptr);
    bool owns(const Entry* item) const;
    void relocateColumn(const Entry* from,const Entry* to,MediaValues& destination);
    std::unordered_set<wstring> otherTypes;
    wstring status, hint;
    ChangedPaths replaced;
    bool offline=false;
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
    size_t lookahead=0;
    std::atomic_size_t requestedLimit=0;
    std::shared_ptr<struct IndexMatches> matches;
    RowFilters criteria;
    struct Excerpt { wstring text; size_t start,length; };
    mutable std::map<Path,Excerpt> excerpts;
    std::function<bool(const Entry&)> contentFilter;
    bool textQuery=false;
    std::atomic_bool unreachable=false;
    unsigned hidden=0;
    Bytes folderBytes(const Entry& entry) const;
    std::unordered_map<wstring,std::unordered_map<wstring,unsigned>> tagged;
    bool useSizeTotals=false;
    Path sizeCache;
    std::shared_ptr<Watch> pendingWatch;
    bool watchingSizes=false, localSizes=false, checkedSizeFilter=false;
    ULONGLONG sizeTime() const { return watchingSizes?opened:GetTickCount64(); }
    ChangedPaths changes;
    bool overflow=false;
    ULONGLONG opened=GetTickCount64();
    bool network=false, mediaFilter=false;
    HANDLE cancelled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic_bool stopSearch = false;
    mutable std::mutex lock;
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
    bool cacheEntries=true;
    HRESULT apartment=E_FAIL;
    FILETIME clock{};
    std::array<const wstring*,64> recentTypes{};
    void noteType(std::wstring_view name);
    void retain(Entry& entry,const Entry* original);
    vector<MediaInfo> filteredMedia;
    MediaInfo candidateMedia;
    const bool filterMedia=scan.criteria.filters.contains(7) || scan.criteria.filters.contains(8);
    const bool filterProperties=!scan.criteria.filters.empty() && scan.criteria.filters.rbegin()->first>=9;
    bool accepts(const Entry& entry);
    void prepare();
    bool finish(bool mixFolders=false);
    ~SearchPage() { if (SUCCEEDED(apartment)) CoUninitialize(); }
    void consider(Entry& entry);
};

bool containsText(const Entry& entry,const wstring& content,Scan& scan,unsigned& skipped);
void mergeChanges(vector<const Entry*>& rows,Batch& changes,int column,bool descending,bool mixed);
bool sortRows(vector<const Entry*>& rows, int column, bool descending, HANDLE cancelled, bool mixFolders=false,
              const MediaValues* media=nullptr);
bool matchesName(const wstring& name,const wstring& filter);
wstring attributeText(DWORD flags);
bool smbUnreachable(const Path& path);
bool networkSnapshot(const Path& root,unsigned hidden,DWORD error,Batch* listing=nullptr);
void readDirectory(HWND window, int side, std::shared_ptr<Scan> scan, Path root,
                   unsigned hidden, int column, bool descending, bool recursive, Query query, bool downloads);
