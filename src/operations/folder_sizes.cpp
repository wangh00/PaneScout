#include "folder_sizes.h"
#include "search/index.h"
#include "filesystem/watch.h"
#include <winioctl.h>
#include <fstream>
#include <bitset>

FolderSizes folderSizes;

struct SizeScan {
    HANDLE volume;
    Analysis& job;
    const std::function<void()> yieldToTransfer;
    DWORD serial=0;
    vector<BYTE> buffer;
    ULONGLONG last=GetTickCount64();

    bool proceed() {
        const auto now=GetTickCount64();
        if (now-last>=100) {
            last=now;
            yieldToTransfer();
        }
        return !job.cancelled;
    }

    bool read(DirectorySize& item,vector<Bytes>* children);
    bool extend(FolderTotal& total,std::shared_ptr<FolderIds> folders,vector<Bytes> pending);
};

namespace {
constexpr size_t maxEntries=4096, maxCacheBytes=2*1024*1024;
constexpr DWORD version=0x34535a46;
constexpr Bytes incomplete=ULLONG_MAX;
constexpr DWORD offline=FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;

size_t findDirectory(const vector<DirectorySize>& entries,Bytes id) {
    const auto it=std::lower_bound(entries.begin(),entries.end(),id,
        [](const DirectorySize& entry,Bytes value){return entry.id<value;});
    return it!=entries.end() && it->id==id?size_t(it-entries.begin()):entries.size();
}
}

// A subdirectory's ID comes from its parent's listing. No path strings are kept in the queue.
bool SizeScan::read(DirectorySize& item,vector<Bytes>* children) {
    if (buffer.empty()) buffer.resize(64*1024);
    FILE_ID_DESCRIPTOR descriptor{};
    descriptor.dwSize=sizeof(descriptor);
    descriptor.Type=FileIdType;
    descriptor.FileId.QuadPart=item.id;
    const auto dir=OpenFileById(volume,&descriptor,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT);
    if (dir==INVALID_HANDLE_VALUE) {
        if (GetLastError()!=ERROR_ACCESS_DENIED) return false;
        item.direct=incomplete;
        return true;
    }
    Bytes bytes=0;
    bool partial=false;
    while (proceed() && GetFileInformationByHandleEx(dir,FileIdBothDirectoryInfo,buffer.data(),DWORD(buffer.size()))) {
        DWORD offset=0;
        DWORD next;
        do {
            const auto& entry=*reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data()+offset);
            next=entry.NextEntryOffset;
            offset+=next;
            const auto flags=entry.FileAttributes;
            if (visibilityOf(flags)&~job.hidden) continue;
            if (flags&FILE_ATTRIBUTE_DIRECTORY) {
                const std::wstring_view name(entry.FileName,entry.FileNameLength/sizeof(wchar_t));
                if (name==L"." || name==L"..") continue;
            }
            if (flags&(FILE_ATTRIBUTE_REPARSE_POINT|offline)) {
                partial=true;
                continue;
            }
            job.scanned.fetch_add(1,std::memory_order_relaxed);
            if (!(flags&FILE_ATTRIBUTE_DIRECTORY)) bytes+=entry.EndOfFile.QuadPart;
            if (children && (flags&FILE_ATTRIBUTE_DIRECTORY)) children->push_back(entry.FileId.QuadPart);
        } while (next);
    }
    const auto error=GetLastError();
    CloseHandle(dir);
    item.direct=partial?incomplete:bytes;
    return !job.cancelled && (error==ERROR_NO_MORE_FILES || error==ERROR_FILE_NOT_FOUND);
}

bool SizeScan::extend(FolderTotal& total,std::shared_ptr<FolderIds> folders,vector<Bytes> pending) {
    while (!pending.empty()) {
        DirectorySize item{pending.back()};
        pending.pop_back();
        if (!read(item,&pending)) return false;
        if (item.direct==incomplete) total.partial=true;
        if (item.direct!=incomplete) total.bytes+=item.direct;
        if (folders && folders->entries.size()==FolderIds::limit) folders.reset();
        if (folders) folders->entries.push_back(item);
    }
    if (folders) {
        auto& entries=folders->entries;
        std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.id<b.id;});
        entries.shrink_to_fit();
    }
    total.folders=std::move(folders);
    return true;
}

namespace {
enum class Refresh : BYTE { None, Files, Children, Deleted };

struct Candidate {
    const Path& path;
    FolderTotal total;
    vector<Refresh> updates;
    bool rebuild=false;

    void note(Bytes parent,Bytes fileId,DWORD attributes,DWORD reason,unsigned hidden) {
        const auto& entries=total.folders->entries;
        const auto p=findDirectory(entries,parent);
        if (!(attributes&FILE_ATTRIBUTE_DIRECTORY)) {
            if (p<entries.size() && updates[p]==Refresh::None) updates[p]=Refresh::Files;
            return;
        }
        const auto i=findDirectory(entries,fileId);
        if (p<entries.size() && updates[p]!=Refresh::Deleted) updates[p]=Refresh::Children;
        if (i==entries.size()) return;
        if (reason&USN_REASON_FILE_DELETE) {
            updates[i]=Refresh::Deleted;
            return;
        }
        constexpr DWORD moved=USN_REASON_RENAME_OLD_NAME|USN_REASON_RENAME_NEW_NAME|USN_REASON_REPARSE_POINT_CHANGE;
        if ((reason&moved) || (visibilityOf(attributes)&~hidden) || (attributes&offline))
            rebuild=true;
    }

    bool refresh(SizeScan& scan) {
        DWORD serial;
        Bytes id;
        if (total.folders->volume!=scan.serial || !identity(path,serial,id) ||
            serial!=scan.serial || id!=total.folders->root) return false;
        const auto& entries=total.folders->entries;
        vector<Bytes> pending;
        std::shared_ptr<FolderIds> updated;
        bool removed=false;
        total.partial=false;
        for (size_t i=0;i<entries.size();++i) {
            auto item=entries[i];
            if (updates[i]==Refresh::None && item.direct!=incomplete) continue;
            const bool deleted=updates[i]==Refresh::Deleted;
            if (!deleted) {
                const bool discover=updates[i]==Refresh::Children || item.direct==incomplete;
                if (!scan.read(item,discover?&pending:nullptr)) return false;
                if (item.direct==incomplete) total.partial=true;
                if (item.direct==entries[i].direct) continue;
            }
            if (!updated) updated=std::make_shared<FolderIds>(*total.folders);
            if (entries[i].direct!=incomplete) total.bytes-=entries[i].direct;
            if (deleted) {
                updated->entries[i].id=0;
                removed=true;
                continue;
            }
            updated->entries[i]=item;
            if (item.direct!=incomplete) total.bytes+=item.direct;
        }
        std::erase_if(pending,[&](Bytes child){return findDirectory(entries,child)!=entries.size();});
        if (!pending.empty() && !updated) updated=std::make_shared<FolderIds>(*total.folders);
        if (!updated) return true;
        if (removed) std::erase_if(updated->entries,[](const DirectorySize& item){return !item.id;});
        if (!pending.empty()) return scan.extend(total,std::move(updated),std::move(pending));
        if (removed) updated->entries.shrink_to_fit();
        total.folders=std::move(updated);
        return true;
    }
};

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
    return lowSeekCost(root)?Policy::Visible:Policy::Hover;
}
}

bool lowSeekCost(const Path& root) {
    const auto volume=CreateFileW((L"\\\\.\\"+root.root_name().wstring()).c_str(),0,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if (volume==INVALID_HANDLE_VALUE) return false;
    STORAGE_PROPERTY_QUERY query{StorageDeviceSeekPenaltyProperty,PropertyStandardQuery};
    DEVICE_SEEK_PENALTY_DESCRIPTOR info{};
    DWORD bytes;
    const auto ok=DeviceIoControl(volume,IOCTL_STORAGE_QUERY_PROPERTY,&query,sizeof(query),
                                  &info,sizeof(info),&bytes,nullptr);
    CloseHandle(volume);
    return ok && bytes>=sizeof(info) && !info.IncursSeekPenalty;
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

FolderTotal FolderSizes::get(const Path& path,unsigned hidden) {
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
    vector<Totals::iterator> oldest;
    oldest.reserve(totals.size());
    for (auto i=totals.begin();i!=totals.end();++i)
        if (i!=it) oldest.push_back(i);
    std::sort(oldest.begin(),oldest.end(),[](auto a,auto b){return a->second.measured<b->second.measured;});
    for (auto i:oldest) {
        if (cacheBytes<=maxCacheBytes) break;
        cacheBytes-=i->second.idBytes();
        i->second.folders.reset();
    }
    const auto target=totals.size()>maxEntries ? maxEntries*3/4 : maxEntries;
    for (auto i:oldest) {
        if (totals.size()<=target && cacheBytes<=maxCacheBytes) break;
        cacheBytes-=i->first.native().size()*sizeof(wchar_t)+i->second.idBytes();
        totals.erase(i);
    }
}

void FolderSizes::remember(const Path& path,FolderTotal total) {
    std::lock_guard guard(lock);
    const auto it=totals.find(path);
    if (it!=totals.end() && it->second.folders && it->second.hidden==total.hidden &&
        it->second.bytes==total.bytes && it->second.partial==total.partial) {
        it->second.measured=total.measured;
        return;
    }
    put(path,std::move(total));
    dirty=true;
    wake.notify_one();
}

void FolderSizes::invalidate(const Path& path) {
    std::lock_guard guard(lock);
    if (active) {
        const auto row=active->checked.load();
        if (row) {
            const auto& folder=active->rows[row-1].path;
            if (under(path,folder) || under(folder,path)) invalidatedRow=row;
        }
    }
    for (auto i=totals.begin();i!=totals.end();) {
        if (!under(path,i->first) && !under(i->first,path)) { ++i; continue; }
        if (i->second.folders) {
            i->second.measured=1;
            ++i;
            continue;
        }
        cacheBytes-=i->first.native().size()*sizeof(wchar_t);
        i=totals.erase(i);
    }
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
    if (!input.read(reinterpret_cast<char*>(&magic),sizeof(magic)) || (magic!=version && magic!=0x33535a46)) return;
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
            !input.read(reinterpret_cast<char*>(&folders->root),sizeof(folders->root)) ||
            !input.read(reinterpret_cast<char*>(&count),sizeof(count)) || !count || count>FolderIds::limit) break;
        auto& entries=folders->entries;
        entries.resize(count);
        if (!input.read(reinterpret_cast<char*>(entries.data()),count*sizeof(DirectorySize))) break;
        if (!std::is_sorted(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.id<b.id;})) break;
        total.partial=std::any_of(entries.begin(),entries.end(),[](const auto& item){return item.direct==incomplete;});
        total.measured=1;
        total.hidden=magic!=version && hidden?HiddenFiles|ProtectedFiles:hidden;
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
        const BYTE hidden=BYTE(total.hidden);
        output.write(reinterpret_cast<const char*>(&length),sizeof(length));
        output.write(reinterpret_cast<const char*>(path.c_str()),length*sizeof(wchar_t));
        output.write(reinterpret_cast<const char*>(&total.bytes),sizeof(total.bytes));
        output.write(reinterpret_cast<const char*>(&hidden),sizeof(hidden));
        output.write(reinterpret_cast<const char*>(&total.journal),sizeof(total.journal));
        output.write(reinterpret_cast<const char*>(&total.cursor),sizeof(total.cursor));
        output.write(reinterpret_cast<const char*>(&total.folders->volume),sizeof(total.folders->volume));
        output.write(reinterpret_cast<const char*>(&total.folders->root),sizeof(total.folders->root));
        const auto count=DWORD(total.folders->entries.size());
        output.write(reinterpret_cast<const char*>(&count),sizeof(count));
        output.write(reinterpret_cast<const char*>(total.folders->entries.data()),total.idBytes());
    }
    const auto size=output.tellp();
    output.close();
    if (output && MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING)) {
        diskBytes=Bytes(size);
        return;
    }
    DeleteFileW(tmp.c_str());
}

void FolderSizes::verify(SizeScan& scan,int hovered,Bytes journal,LONGLONG first,LONGLONG cursor) {
    const auto& job=scan.job;
    Catalog changes{job.root};
    changes.journal=journal;
    changes.cursor=cursor;
    vector<Candidate> candidates;
    for (size_t i=0;i<job.rows.size();++i) {
        if (hovered>=0 && int(i)!=hovered) continue;
        const auto& path=job.rows[i].path;
        const auto total=get(path,job.hidden);
        if (!total.folders || total.journal!=journal || total.cursor>cursor || total.cursor<first) continue;
        if (total.measured>1 && GetTickCount64()-total.measured<60000) continue;
        changes.cursor=std::min(changes.cursor,total.cursor);
        candidates.push_back({path,total,vector<Refresh>(total.folders->entries.size())});
    }
    if (candidates.empty()) return;
    // Reject unrelated volume activity cheaply. Matching slots still require the full NTFS ID.
    std::bitset<256*1024> slots;
    for (const auto& candidate:candidates)
        for (const auto& item:candidate.total.folders->entries) slots.set(item.id%slots.size());
    const auto note=[&](Bytes parent,Bytes fileId,LONGLONG usn,DWORD attributes,DWORD reason) {
        if (!slots[parent%slots.size()] &&
            (!(attributes&FILE_ATTRIBUTE_DIRECTORY) || !slots[fileId%slots.size()])) return;
        for (auto& candidate:candidates) {
            if (!candidate.rebuild && usn>=candidate.total.cursor)
                candidate.note(parent,fileId,attributes,reason,job.hidden);
        }
    };
    if (!readJournal(scan.volume,changes,note,[&](size_t){return scan.proceed();})) return;
    for (auto& candidate:candidates) {
        if (job.cancelled) return;
        const auto previous=candidate.total.folders;
        if (candidate.rebuild || !candidate.refresh(scan)) continue;
        const bool touched=std::any_of(candidate.updates.begin(),candidate.updates.end(),
            [](Refresh update){return update!=Refresh::None;});
        std::lock_guard guard(lock);
        const auto it=totals.find(candidate.path);
        if (job.cancelled || it==totals.end() || it->second.folders!=previous) continue;
        auto& total=candidate.total;
        const bool updated=total.folders!=previous;
        if (updated || touched || changes.cursor-total.cursor>=4*1024*1024) dirty=true;
        total.measured=GetTickCount64();
        total.cursor=changes.cursor;
        put(candidate.path,std::move(total));
    }
}

void FolderSizes::run() {
    SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN);
    load();
    std::unique_lock guard(lock);
    while (true) {
        wake.wait(guard,[&]{return stopping || dirty || (!requests.empty() && !transfers);});
        if (!cacheWriter) dirty=false;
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
        invalidatedRow=0;
        auto& job=*active;
        guard.unlock();
        const auto plan=job.cancelled?Policy::Manual:policy(request);
        const auto yieldToTransfer=[&] {
            std::unique_lock pause(lock);
            while (transfers && !job.cancelled) wake.wait_for(pause,std::chrono::milliseconds(200));
        };
        SizeScan scan{INVALID_HANDLE_VALUE,job,yieldToTransfer};
        const auto root=job.root.root_path();
        Catalog checkpoint{root};
        const auto close=[](HANDLE handle){CloseHandle(handle);};
        std::unique_ptr<void,decltype(close)> volume(nullptr,close);
        if (plan!=Policy::Manual && (plan!=Policy::Hover || request.hovered>=0) &&
            root.root_name().native().size()==2 && GetDriveTypeW(root.c_str())==DRIVE_FIXED) {
            const auto handle=CreateFileW(root.c_str(),FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            if (handle!=INVALID_HANDLE_VALUE) {
                volume.reset(handle);
                BY_HANDLE_FILE_INFORMATION info{};
                LONGLONG first;
                if (GetFileInformationByHandle(handle,&info) && beginJournal(handle,checkpoint,&first)) {
                    scan.volume=handle;
                    scan.serial=info.dwVolumeSerialNumber;
                    if (!request.manual || request.verifyOnly)
                        verify(scan,plan==Policy::Hover?request.hovered:-1,checkpoint.journal,first,checkpoint.cursor);
                }
            }
        }
        for (size_t i=0;i<job.rows.size() && !job.cancelled;++i) {
            if (plan==Policy::Manual || request.verifyOnly) break;
            if (plan==Policy::Hover && request.hovered!=int(i)) continue;
            yieldToTransfer();
            if (job.cancelled) break;
            const auto& path=job.rows[i].path;
            const auto previous=get(path,job.hidden);
            if (previous.measured>1 && (previous.measured>request.queued ||
                (!request.manual && GetTickCount64()-previous.measured<60000))) continue;
            job.checked=i+1;
            FolderTotal total;
            bool measured=false;
            if (checkpoint.journal) {
                auto folders=std::make_shared<FolderIds>();
                if (identity(path,folders->volume,folders->root) && folders->volume==scan.serial) {
                    const auto id=folders->root;
                    measured=scan.extend(total,std::move(folders),{id});
                }
            }
            if (!measured) {
                if (job.cancelled) break;
                SpaceUpdate update{i};
                job.measure(path,update,yieldToTransfer);
                total.bytes=update.bytes;
                total.partial=update.skipped!=0;
            }
            total.hidden=job.hidden;
            total.measured=GetTickCount64();
            if (total.folders) {
                total.journal=checkpoint.journal;
                total.cursor=checkpoint.cursor;
            }
            std::lock_guard result(lock);
            if (job.cancelled) break;
            // A write during enumeration requires a journal check before this result is shown.
            if (invalidatedRow==i+1) total.measured=1;
            put(path,std::move(total));
            dirty=true;
        }
        job.ready=true;
        guard.lock();
        active.reset();
    }
}
