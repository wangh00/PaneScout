#include "folder_sizes.h"
#include "filesystem/watch.h"
#include <winioctl.h>
#include <fstream>

FolderSizes folderSizes;

namespace {
constexpr size_t maxEntries=4096, maxCharacters=1024*1024;
constexpr DWORD version=0x31535a46;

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
    const auto [it,inserted]=totals.insert_or_assign(path,total);
    if (inserted) characters+=it->first.native().size();
    if (totals.size()<=maxEntries && characters<=maxCharacters) return;
    vector<ULONGLONG> ages;
    for (const auto& pair:totals) ages.push_back(pair.second.measured);
    const auto cutoff=ages.begin()+ages.size()/4;
    std::nth_element(ages.begin(),cutoff,ages.end());
    for (auto i=totals.begin();i!=totals.end() && (totals.size()>maxEntries*3/4 || characters>maxCharacters*3/4);) {
        if (i->second.measured>*cutoff) { ++i; continue; }
        characters-=i->first.native().size();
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
        characters-=i->first.native().size();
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
    characters=0;
    dirty=true;
    wake.notify_one();
}

void FolderSizes::load() {
    std::ifstream input(file,std::ios::binary|std::ios::ate);
    if (!input) return;
    diskBytes=Bytes(input.tellg());
    input.seekg(0);
    DWORD magic;
    if (!input.read(reinterpret_cast<char*>(&magic),sizeof(magic)) || magic!=version) return;
    for (size_t i=0;i<maxEntries;++i) {
        DWORD length;
        Bytes bytes;
        BYTE hidden;
        if (!input.read(reinterpret_cast<char*>(&length),sizeof(length)) || !length || length>32767) break;
        wstring name(length,0);
        if (!input.read(reinterpret_cast<char*>(name.data()),length*sizeof(wchar_t)) ||
            !input.read(reinterpret_cast<char*>(&bytes),sizeof(bytes)) ||
            !input.read(reinterpret_cast<char*>(&hidden),sizeof(hidden))) break;
        std::lock_guard guard(lock);
        if (dirty) return;
        put(name,{bytes,1,bool(hidden)});
    }
}

void FolderSizes::save(const Totals& snapshot) {
    if (snapshot.empty()) {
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
        if (total.partial || !path.is_absolute()) continue;
        const DWORD length=DWORD(path.native().size());
        const BYTE hidden=total.hidden;
        output.write(reinterpret_cast<const char*>(&length),sizeof(length));
        output.write(reinterpret_cast<const char*>(path.c_str()),length*sizeof(wchar_t));
        output.write(reinterpret_cast<const char*>(&total.bytes),sizeof(total.bytes));
        output.write(reinterpret_cast<const char*>(&hidden),sizeof(hidden));
    }
    const auto size=output.tellp();
    output.close();
    if (output && MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING)) {
        diskBytes=Bytes(size);
        return;
    }
    DeleteFileW(tmp.c_str());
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
            job.measure(path,update,yieldToTransfer);
            std::lock_guard result(lock);
            if (job.cancelled) break;
            put(path,{update.bytes,GetTickCount64(),job.hidden,update.skipped!=0});
            dirty=true;
        }
        job.ready=true;
        guard.lock();
        active.reset();
    }
}
