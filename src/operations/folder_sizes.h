#pragma once
#include "analysis.h"
#include <unordered_map>

struct FolderTotal {
    Bytes bytes=0;
    ULONGLONG measured=0;
    unsigned hidden=0;
    bool partial=false;

    bool freshAt(ULONGLONG reference) const {
        return measured>1 && (measured>=reference || reference-measured<60000);
    }

    bool currentAt(ULONGLONG reference,ULONGLONG opened) const {
        return measured>=opened && freshAt(reference);
    }

    bool visibleIn(const Scan& scan,const Entry& entry) const {
        return !partial && entry.canMeasure() && currentAt(scan.sizeTime(),scan.localSizes?scan.opened:0);
    }
};

enum class SizeWork { Automatic, Manual, CheckCache, VerifyManual };

struct SizeRequest {
    std::shared_ptr<Analysis> job;
    SizeMode mode;
    bool allowHdd, allowNetwork;
    SizeWork work;
    int hovered;
    ULONGLONG opened=0;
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
    bool clearing=false, stopping=false;
    unsigned transfers=0;
    vector<SizeRequest> batch;
    std::thread worker;

    void run();
    void process(class SizeTree* tree,HANDLE volume,DWORD serial);
    void putVisible(const SizeRequest& request,size_t row,FolderTotal total);
    void put(const Path& path,FolderTotal total);
public:
    void open(const Path& data);
    void submit(SizeRequest request);
    FolderTotal get(const Path& path,unsigned hidden);
    void remember(const Path& path,FolderTotal total);
    void invalidate(const Path& path,bool removed=false);
    std::atomic_bool hasTree=false,linksChanged=false;
    std::atomic<Bytes> diskBytes=0;
    void clear();
    void transfer(bool started);
    ~FolderSizes();
};

extern FolderSizes folderSizes;
