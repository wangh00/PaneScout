#pragma once
#include "analysis.h"
#include <unordered_map>

struct FolderTotal {
    Bytes bytes=0;
    ULONGLONG measured=0;
    bool hidden=false, partial=false;
    Bytes journal=0;
    LONGLONG cursor=0;
    std::shared_ptr<const FolderIds> folders;

    size_t idBytes() const { return folders?folders->ids.size()*sizeof(Bytes):0; }

    bool completeAt(ULONGLONG opened) const {
        return !partial && measured>1 && (measured>=opened || opened-measured<60000);
    }
};

struct SizeRequest {
    std::shared_ptr<Analysis> job;
    SizeMode mode;
    bool allowHdd, allowNetwork, manual;
    int hovered;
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
    std::thread worker;

    void run();
    void load();
    void verify(HANDLE volume,const Analysis& job,int hovered,Bytes journal,LONGLONG cursor);
    void save(const Totals& snapshot);
    void put(const Path& path,FolderTotal total);
public:
    void open(const Path& data);
    void submit(SizeRequest request);
    FolderTotal get(const Path& path,bool hidden);
    void remember(const Path& path,FolderTotal total);
    void invalidate(const Path& path);
    std::atomic<Bytes> diskBytes=0;
    void clear();
    void transfer(bool started);
    ~FolderSizes();
};

extern FolderSizes folderSizes;
