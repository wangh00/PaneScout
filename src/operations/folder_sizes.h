#pragma once
#include "analysis.h"
#include <unordered_map>

struct DirectorySize {
    Bytes id;
    Bytes direct;
};

struct FolderIds {
    static constexpr size_t limit=96*1024;
    DWORD volume=0;
    Bytes root=0;
    vector<DirectorySize> entries;
};

struct FolderTotal {
    Bytes bytes=0;
    ULONGLONG measured=0;
    unsigned hidden=0;
    bool partial=false;
    Bytes journal=0;
    LONGLONG cursor=0;
    std::shared_ptr<const FolderIds> folders;

    size_t idBytes() const { return folders?folders->entries.size()*sizeof(DirectorySize):0; }

    bool completeAt(ULONGLONG opened) const {
        return !partial && measured>1 && (measured>=opened || opened-measured<60000);
    }
};

struct SizeScan;

struct SizeRequest {
    std::shared_ptr<Analysis> job;
    SizeMode mode;
    bool allowHdd, allowNetwork, manual;
    int hovered;
    bool verifyOnly=false;
    ULONGLONG queued=GetTickCount64();
};

class FolderSizes {
    using Totals=std::unordered_map<Path,FolderTotal>;
    Totals totals;
    size_t cacheBytes=0;
    std::mutex lock;
    std::condition_variable wake;
    std::deque<SizeRequest> requests;
    Path file;
    bool dirty=false, stopping=false;
    unsigned transfers=0;
    std::shared_ptr<Analysis> active;
    size_t invalidatedRow=0;
    std::thread worker;

    void run();
    void load();
    void verify(SizeScan& scan,int hovered,Bytes journal,LONGLONG first,LONGLONG cursor);
    void save(const Totals& snapshot);
    void put(const Path& path,FolderTotal total);
public:
    void open(const Path& data);
    void submit(SizeRequest request);
    FolderTotal get(const Path& path,unsigned hidden);
    void remember(const Path& path,FolderTotal total);
    void invalidate(const Path& path);
    std::atomic<Bytes> diskBytes=0;
    void clear();
    void transfer(bool started);
    ~FolderSizes();
};

extern FolderSizes folderSizes;
