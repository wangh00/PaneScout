#include "folder_sizes.h"
#include "search/index.h"
#include "filesystem/watch.h"
#include <winioctl.h>
#include <fstream>

FolderSizes folderSizes;

namespace {
constexpr size_t maxEntries=4096, maxCacheBytes=2*1024*1024;
constexpr DWORD version=0x32535a46;

enum class Policy { Visible, Hover, Manual };

Policy policy(const SizeRequest& request) {
    if (request.manual) return Policy::Visible;
    const auto root=request.job->root.root_path();
    if (root.empty()) return Policy::Hover;
    const auto drive=GetDriveTypeW(root.c_str());
    if (drive==DRIVE_REMOTE || PathIsNetworkPathW(root.c_str()))
        return request.allowNetwork && request.mode<=SizeMode::Automatic?Policy::Visible:Policy::Manual;
    if (drive!=DRIVE_FIXED) return Policy::Manual;
    if (request.mode==SizeMode::Hover) return Policy::Hover;
    if (request.mode==SizeMode::Automatic || request.allowHdd) return Policy::Visible;
    const auto volume=CreateFileW((L"\\\\.\\"+root.root_name().wstring()).c_str(),0,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if (volume==INVALID_HANDLE_VALUE) return Policy::Hover;
    STORAGE_PROPERTY_QUERY query{StorageDeviceSeekPenaltyProperty,PropertyStandardQuery};
    DEVICE_SEEK_PENALTY_DESCRIPTOR info{};
    DWORD bytes;
    const auto ok=DeviceIoControl(volume,IOCTL_STORAGE_QUERY_PROPERTY,&query,sizeof(query),
                                  &info,sizeof(info),&bytes,nullptr);
    CloseHandle(volume);
    return ok && bytes>=sizeof(info) && !info.IncursSeekPenalty?Policy::Visible:Policy::Hover;
}
}

void FolderSizes::open(const Path& data) {
    if (worker.joinable()) return;
    file=data/L"FolderSize"/L"totals.bin";
    worker=std::thread(&FolderSizes::run,this);
}

FolderSizes::~FolderSizes() {
    if (!worker.joinable()) return;
    {
        std::lock_guard guard(lock);
        stopping=true;
        if (active) active->cancelled=true;
    }
    wake.notify_one();
    worker.join();
}

void FolderSizes::submit(SizeRequest request) {
    std::lock_guard guard(lock);
    std::erase_if(requests,[](const auto& item){ return item.job->cancelled.load(); });
    requests.insert(request.manual?requests.begin():requests.end(),std::move(request));
    wake.notify_one();
}

void FolderSizes::transfer(bool started) {
    std::lock_guard guard(lock);
    if (started) ++transfers;
    if (!started) --transfers;
    wake.notify_one();
}

FolderTotal FolderSizes::get(const Path& path,bool hidden) {
    std::lock_guard guard(lock);
    const auto it=totals.find(path);
    if (it==totals.end() || it->second.hidden!=hidden) return {};
    return it->second;
}

void FolderSizes::put(const Path& path,FolderTotal total) {
    auto [it,inserted]=totals.try_emplace(path);
    if (inserted) cacheBytes+=path.native().size()*sizeof(wchar_t);
    cacheBytes-=it->second.idBytes();
    cacheBytes+=total.idBytes();
    it->second=std::move(total);
    if (totals.size()<=maxEntries && cacheBytes<=maxCacheBytes) return;
    vector<ULONGLONG> ages;
    for (const auto& pair:totals) ages.push_back(pair.second.measured);
    const auto cutoff=ages.begin()+ages.size()/4;
    std::nth_element(ages.begin(),cutoff,ages.end());
    for (auto i=totals.begin();i!=totals.end() && (totals.size()>maxEntries*3/4 || cacheBytes>maxCacheBytes*3/4);) {
        if (i->second.measured>*cutoff) { ++i; continue; }
        cacheBytes-=i->first.native().size()*sizeof(wchar_t)+i->second.idBytes();
        i=totals.erase(i);
    }
}

void FolderSizes::remember(const Path& path,FolderTotal total) {
    std::lock_guard guard(lock);
    put(path,total);
    dirty=true;
    wake.notify_one();
}

void FolderSizes::invalidate(const Path& path) {
    std::lock_guard guard(lock);
    for (auto i=totals.begin();i!=totals.end();) {
        if (!under(path,i->first) && !under(i->first,path)) { ++i; continue; }
        cacheBytes-=i->first.native().size()*sizeof(wchar_t)+i->second.idBytes();
        i=totals.erase(i);
        dirty=true;
    }
    if (dirty) wake.notify_one();
}

void FolderSizes::clear() {
    std::lock_guard guard(lock);
    if (active) active->cancelled=true;
    for (auto& request:requests) request.job->cancelled=true;
    requests.clear();
    totals.clear();
    cacheBytes=0;
    dirty=true;
    wake.notify_one();
}

void FolderSizes::load() {
    std::ifstream input(file,std::ios::binary|std::ios::ate);
    if (!input) return;
    diskBytes=Bytes(input.tellg());
    if (diskBytes>maxCacheBytes+maxEntries*64) return;
    input.seekg(0);
    DWORD magic;
    if (!input.read(reinterpret_cast<char*>(&magic),sizeof(magic)) || magic!=version) return;
    for (size_t i=0;i<maxEntries;++i) {
        DWORD length;
        FolderTotal total;
        auto folders=std::make_shared<FolderIds>();
        DWORD count;
        BYTE hidden;
        if (!input.read(reinterpret_cast<char*>(&length),sizeof(length)) || !length || length>32767) break;
        wstring name(length,0);
        if (!input.read(reinterpret_cast<char*>(name.data()),length*sizeof(wchar_t)) ||
            !input.read(reinterpret_cast<char*>(&total.bytes),sizeof(total.bytes)) ||
            !input.read(reinterpret_cast<char*>(&hidden),sizeof(hidden)) ||
            !input.read(reinterpret_cast<char*>(&total.journal),sizeof(total.journal)) ||
            !input.read(reinterpret_cast<char*>(&total.cursor),sizeof(total.cursor)) ||
            !input.read(reinterpret_cast<char*>(&folders->volume),sizeof(folders->volume)) ||
            !input.read(reinterpret_cast<char*>(&count),sizeof(count)) || !count || count>FolderIds::limit) break;
        folders->ids.resize(count);
        if (!input.read(reinterpret_cast<char*>(folders->ids.data()),count*sizeof(Bytes))) break;
        total.measured=1;
        total.hidden=hidden!=0;
        total.folders=std::move(folders);
        std::lock_guard guard(lock);
        if (dirty) return;
        put(name,std::move(total));
    }
}

void FolderSizes::save(const Totals& snapshot) {
    if (std::none_of(snapshot.begin(),snapshot.end(),[](const auto& item){return bool(item.second.folders);})) {
        if (DeleteFileW(file.c_str())) diskBytes=0;
        return;
    }
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(),error);
    if (error) return;
    const Path tmp=file.native()+L"."+to_wstring(GetCurrentProcessId())+L".tmp";
    std::ofstream output(tmp,std::ios::binary|std::ios::trunc);
    output.write(reinterpret_cast<const char*>(&version),sizeof(version));
    for (const auto& [path,total]:snapshot) {
        if (!total.folders) continue;
        const DWORD length=DWORD(path.native().size());
        const BYTE hidden=total.hidden;
        output.write(reinterpret_cast<const char*>(&length),sizeof(length));
        output.write(reinterpret_cast<const char*>(path.c_str()),length*sizeof(wchar_t));
        output.write(reinterpret_cast<const char*>(&total.bytes),sizeof(total.bytes));
        output.write(reinterpret_cast<const char*>(&hidden),sizeof(hidden));
        output.write(reinterpret_cast<const char*>(&total.journal),sizeof(total.journal));
        output.write(reinterpret_cast<const char*>(&total.cursor),sizeof(total.cursor));
        output.write(reinterpret_cast<const char*>(&total.folders->volume),sizeof(total.folders->volume));
        const auto count=DWORD(total.folders->ids.size());
        output.write(reinterpret_cast<const char*>(&count),sizeof(count));
        output.write(reinterpret_cast<const char*>(total.folders->ids.data()),total.idBytes());
    }
    const auto size=output.tellp();
    output.close();
    if (output && MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING)) {
        diskBytes=Bytes(size);
        return;
    }
    DeleteFileW(tmp.c_str());
}

void FolderSizes::verify(HANDLE volume,const Analysis& job,int hovered,Bytes journal,LONGLONG cursor) {
    Catalog changes{job.root};
    changes.journal=journal;
    changes.cursor=cursor;
    std::unordered_map<Bytes,LONGLONG> changed;
    Totals candidates;
    for (size_t i=0;i<job.rows.size();++i) {
        if (hovered>=0 && int(i)!=hovered) continue;
        const auto& row=job.rows[i];
        const auto total=get(row.path,job.hidden);
        if (!total.folders || total.journal!=journal || total.cursor>cursor ||
            total.cursor<cursor-16*1024*1024 || total.completeAt(GetTickCount64())) continue;
        candidates.emplace(row.path,total);
        changes.cursor=std::min(changes.cursor,total.cursor);
        for (const auto id:total.folders->ids) changed.emplace(id,-1);
    }
    if (candidates.empty()) return;
    const auto note=[&](Bytes parent,Bytes fileId,LONGLONG usn) {
        for (const auto id:{parent,fileId}) {
            const auto it=changed.find(id);
            if (it!=changed.end()) it->second=usn;
        }
    };
    if (!readJournal(volume,changes,note,[&](size_t){return !job.cancelled;})) return;
    for (const auto& [path,total]:candidates) {
        if (job.cancelled) return;
        const auto& ids=total.folders->ids;
        if (std::any_of(ids.begin(),ids.end(),[&](Bytes id){return changed.at(id)>=total.cursor;})) continue;
        DWORD serial;
        Bytes id;
        if (!identity(path,serial,id) || serial!=total.folders->volume || id!=ids.front()) continue;
        std::lock_guard guard(lock);
        const auto it=totals.find(path);
        if (job.cancelled || it==totals.end() || it->second.folders!=total.folders) continue;
        it->second.measured=GetTickCount64();
        it->second.cursor=changes.cursor;
    }
}

void FolderSizes::run() {
    SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN);
    load();
    std::unique_lock guard(lock);
    while (true) {
        wake.wait(guard,[&]{return stopping || dirty || (!requests.empty() && !transfers);});
        if (dirty && (requests.empty() || stopping || transfers)) {
            if (!stopping) wake.wait_for(guard,std::chrono::milliseconds(500),
                [&]{return stopping || (!requests.empty() && !transfers);});
            const auto snapshot=totals;
            dirty=false;
            guard.unlock();
            save(snapshot);
            guard.lock();
        }
        if (stopping) break;
        if (requests.empty() || transfers) continue;
        const auto request=std::move(requests.front());
        requests.pop_front();
        active=request.job;
        auto& job=*active;
        guard.unlock();
        const auto plan=job.cancelled?Policy::Manual:policy(request);
        const auto root=job.root.root_path();
        Catalog checkpoint{root};
        if (plan!=Policy::Manual && (plan!=Policy::Hover || request.hovered>=0) &&
            root.root_name().native().size()==2 && GetDriveTypeW(root.c_str())==DRIVE_FIXED) {
            const auto volume=CreateFileW(root.c_str(),FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            if (volume!=INVALID_HANDLE_VALUE) {
                if (beginJournal(volume,checkpoint) && !request.manual)
                    verify(volume,job,plan==Policy::Hover?request.hovered:-1,checkpoint.journal,checkpoint.cursor);
                CloseHandle(volume);
            }
        }
        const auto yieldToTransfer=[&] {
            std::unique_lock pause(lock);
            while (transfers && !job.cancelled) wake.wait_for(pause,std::chrono::milliseconds(200));
        };
        for (size_t i=0;i<job.rows.size() && !job.cancelled;++i) {
            if (plan==Policy::Manual) break;
            if (plan==Policy::Hover && request.hovered!=int(i)) continue;
            yieldToTransfer();
            if (job.cancelled) break;
            const auto& path=job.rows[i].path;
            const auto previous=get(path,job.hidden);
            if (!request.manual && previous.measured>1 && GetTickCount64()-previous.measured<60000) continue;
            job.checked=i+1;
            SpaceUpdate update{i};
            auto folders=checkpoint.journal?std::make_shared<FolderIds>():nullptr;
            job.measure(path,update,yieldToTransfer,folders.get());
            FolderTotal total{update.bytes,GetTickCount64(),job.hidden,update.skipped!=0};
            if (!total.partial && folders && !folders->ids.empty()) {
                total.journal=checkpoint.journal;
                total.cursor=checkpoint.cursor;
                total.folders=std::move(folders);
            }
            std::lock_guard result(lock);
            if (job.cancelled) break;
            put(path,std::move(total));
            dirty=true;
        }
        job.ready=true;
        guard.lock();
        active.reset();
    }
}
