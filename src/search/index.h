#pragma once
#include "filesystem/directory.h"
#include <functional>
#include <unordered_set>

struct SearchRequest {
    std::shared_ptr<Scan> scan;
    wstring text;
    int column;
    bool descending;
    unsigned hidden;
    bool searchesContent() const;
};

struct Pane;
void searchContent(HWND window,int side,Path root,SearchRequest request);

struct FastSearch : std::enable_shared_from_this<FastSearch> {
    struct Client {
        const Pane* pane;
        HWND window;
        int side;
        SearchRequest request;
        bool pending;
    };
    Path cache;
    wstring exclusions;
    vector<Path> roots;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic_bool stopping = false;
    std::mutex lock;
    vector<Client> clients;
    bool rebuildRequested=false;

    ~FastSearch() { CloseHandle(wake); }
    static std::shared_ptr<FastSearch> acquire(const Path& cache,vector<Path> roots,const wstring& exclusions={});
    bool matches(const vector<Path>& paths) const;
    void submit(const Pane* pane,HWND window,int side,SearchRequest next,bool rebuild);
    void detach(const Pane* pane);
    void run(bool rebuild);
};

#pragma pack(push,4)
struct IndexedName {
    Bytes size;
    FILETIME modified;
    DWORD attributes;
    uint32_t mask;
    uint32_t offset;
};
#pragma pack(pop)
static_assert(sizeof(IndexedName)==28);

struct FolderIndex {
    Path path;
    Bytes id = 0;
    unsigned hidden = 0;
    uint32_t nameMask = 0;
    vector<IndexedName> items;
    vector<wchar_t> names;
    size_t pathKey = std::hash<wstring>{}(lower(path.wstring()));

    std::wstring_view name(const IndexedName& item) const {
        const auto end=&item==&items.back()?names.size():size_t((&item+1)->offset);
        return {names.data()+item.offset,end-item.offset};
    }
    void add(std::wstring_view name, DWORD attributes, Bytes size, FILETIME modified);
};

struct Catalog {
    Path root;
    vector<FolderIndex> folders;
    Bytes journal = 0;
    LONGLONG cursor = 0;
    DWORD serial = 0;
    size_t count = 0;
    unsigned skipped = 0;
    wstring issue;
    bool mft = false;
    vector<Path> exclusions;
    bool skips(const Path& folder) const;
};

struct IndexMatches {
    struct Group {
        const FolderIndex* folder;
        size_t end;
    };
    vector<Group> groups;
    vector<uint32_t> positions;
    Batch page(const SearchRequest& request,const std::atomic_bool& stopping) const;
};

struct NarrowSearch {
    wstring text;
    unsigned hidden{};
    vector<IndexMatches::Group> groups;
    vector<uint32_t> positions;
};

using Pulse = std::function<bool(size_t)>;
bool enumerateMft(HANDLE volume, Catalog& index, const Path& excluded, const Pulse& pulse);
bool beginJournal(HANDLE volume,Catalog& index,LONGLONG* first=nullptr);
using JournalVisitor=std::function<void(Bytes,Bytes,LONGLONG,DWORD,DWORD)>;
bool readJournal(HANDLE volume,Catalog& index,const JournalVisitor& visit,const Pulse& pulse);
bool journalChanges(HANDLE volume, Catalog& index, std::unordered_set<Bytes>& modified, const Pulse& pulse);
Batch findNames(const vector<Catalog>& indexes,const SearchRequest& request,const std::atomic_bool& stopping,
                const FastSearch::Client* initial=nullptr,NarrowSearch* previous=nullptr);
