#include "folder_sizes.h"
#include "size_tree.h"
#include "filesystem/watch.h"
#include <winioctl.h>

FolderSizes folderSizes;

constexpr Bytes incomplete=ULLONG_MAX;
constexpr DWORD offline=FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;

struct SizeScan {
    HANDLE volume;
    Analysis& job;
    const std::function<void()> yieldToTransfer;
    std::mutex* gate=nullptr;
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

    bool read(Bytes id,Bytes& direct,vector<Bytes>& children);
    bool measure(SizeTree& tree,Bytes root,const CachedDirectory& cachedRoot,bool force,FolderTotal& result);
};

bool SizeScan::read(Bytes id,Bytes& direct,vector<Bytes>& children) {
    if (buffer.empty()) buffer.resize(64*1024);
    std::unique_lock<std::mutex> turn;
    if (gate) turn=std::unique_lock(*gate);
    FILE_ID_DESCRIPTOR descriptor{};
    descriptor.dwSize=sizeof(descriptor);
    descriptor.Type=FileIdType;
    descriptor.FileId.QuadPart=id;
    const auto dir=OpenFileById(volume,&descriptor,FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT);
    if (dir==INVALID_HANDLE_VALUE) {
        if (GetLastError()!=ERROR_ACCESS_DENIED) return false;
        direct=incomplete;
        return true;
    }
    Bytes bytes=0;
    bool partial=false;
    DWORD error=ERROR_CANCELLED;
    while (!job.cancelled) {
        if (!GetFileInformationByHandleEx(dir,FileIdBothDirectoryInfo,buffer.data(),DWORD(buffer.size()))) {
            error=GetLastError();
            break;
        }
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
            if (flags&FILE_ATTRIBUTE_DIRECTORY) children.push_back(entry.FileId.QuadPart);
        } while (next);
        if (GetTickCount64()-last<100) continue;
        if (gate) turn.unlock();
        if (!proceed()) break;
        if (gate) turn.lock();
    }
    CloseHandle(dir);
    direct=partial?incomplete:bytes;
    return !job.cancelled && (error==ERROR_NO_MORE_FILES || error==ERROR_FILE_NOT_FOUND);
}


bool SizeScan::measure(SizeTree& tree,Bytes root,const CachedDirectory& cachedRoot,bool force,FolderTotal& result) {
    struct Frame {
        Bytes id,parent,direct=0,sum=0;
        vector<Bytes> children;
        size_t next=0;
        bool partial=false;
    };
    vector<Frame> stack;
    const auto start=[&](Bytes id,Bytes parent,const CachedDirectory& cached) {
        auto& frame=stack.emplace_back(Frame{id,parent});
        if (!force && cached.state==CachedDirectory::Descendants) {
            frame.direct=cached.direct;
            tree.children(id,frame.children);
            if (cached.parent!=parent) tree.attach(id,parent);
            return true;
        }
        if (!read(id,frame.direct,frame.children)) return false;
        frame.partial=frame.direct==incomplete;
        if (frame.partial) frame.direct=0;
        if (cached.state!=CachedDirectory::Missing) std::sort(frame.children.begin(),frame.children.end());
        tree.prepare(id,parent,cached,frame.children);
        return true;
    };
    const auto parent=cachedRoot.parent;
    if (!start(root,parent,cachedRoot)) return false;
    while (!stack.empty() && proceed()) {
        auto& frame=stack.back();
        if (frame.next<frame.children.size()) {
            const auto child=frame.children[frame.next++];
            const auto cached=tree.get(child);
            if (!force && cached.state==CachedDirectory::Clean) {
                if (cached.parent!=frame.id) tree.attach(child,frame.id);
                frame.sum+=cached.total;
                continue;
            }
            if (!start(child,frame.id,cached)) return false;
            continue;
        }
        const auto bytes=frame.direct+frame.sum;
        const auto partial=frame.partial;
        if (!partial) tree.put(frame.id,frame.parent,frame.direct,bytes);
        stack.pop_back();
        if (stack.empty()) {
            result.bytes=bytes;
            result.partial=partial;
            if (!partial) tree.propagate(parent);
            return true;
        }
        stack.back().sum+=bytes;
        stack.back().partial|=partial;
    }
    return false;
}

namespace {
enum class Policy { Visible, Hover, Manual };

Policy policy(const SizeRequest& request) {
    if (request.work!=SizeWork::Automatic) return Policy::Visible;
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

std::mutex* diskReadGate(const Path& path) {
    const int drive=PathGetDriveNumberW(path.c_str());
    if (drive<0) return nullptr;
    struct Drive {
        std::mutex gate;
        std::atomic<ULONGLONG> checked{};
        std::atomic_bool slow{};
    };
    static Drive drives[26];
    auto& state=drives[drive];
    const auto now=GetTickCount64();
    if (now>=state.checked) {
        const auto root=path.root_path();
        const auto type=GetDriveTypeW(root.c_str());
        state.slow=(type==DRIVE_FIXED && !lowSeekCost(root)) || type==DRIVE_REMOVABLE;
        state.checked=now+30000;
    }
    return state.slow?&state.gate:nullptr;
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
    file=data/L"FolderSize"/L"tree.db";
    hasTree=true;
    worker=std::thread(&FolderSizes::run,this);
}

FolderSizes::~FolderSizes() {
    if (!worker.joinable()) return;
    {
        std::lock_guard guard(lock);
        stopping=true;
        for (auto& request:batch) request.job->cancelled=true;
    }
    wake.notify_one();
    worker.join();
}

void FolderSizes::submit(SizeRequest request) {
    std::lock_guard guard(lock);
    std::erase_if(requests,[](const auto& item){return item.job->cancelled.load();});
    requests.insert(request.work==SizeWork::Automatic?requests.end():requests.begin(),std::move(request));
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
    const auto cost=[](const Path& key) {
        return key.native().size()*sizeof(wchar_t)+sizeof(FolderTotal)+sizeof(Path)+64;
    };
    auto [it,added]=totals.insert_or_assign(path,total);
    if (added) cacheBytes+=cost(path);
    if (cacheBytes<=1024*1024) return;
    vector<Totals::iterator> oldest;
    for (auto i=totals.begin();i!=totals.end();++i)
        if (i!=it) oldest.push_back(i);
    std::sort(oldest.begin(),oldest.end(),[](auto a,auto b){return a->second.measured<b->second.measured;});
    for (auto i:oldest) {
        if (cacheBytes<=768*1024) break;
        cacheBytes-=cost(i->first);
        totals.erase(i);
    }
}

void FolderSizes::remember(const Path& path,FolderTotal total) {
    std::lock_guard guard(lock);
    put(path,total);
}

void FolderSizes::invalidate(const Path& path,bool removed) {
    std::lock_guard guard(lock);
    if (removed) {
        for (auto& request:batch)
            if (under(request.job->root,path)) request.job->cancelled=true;
        for (auto& request:requests)
            if (under(request.job->root,path)) request.job->cancelled=true;
        wake.notify_one();
    }
    // A single journal checkpoint covers all panes, including rows still waiting their turn.
    for (const auto& request:batch) {
        for (auto& row:request.job->rows) {
            if (under(path,row.path) || under(row.path,path)) row.state=SizeState::Pending;
        }
    }
    for (auto& [key,total]:totals) {
        if (under(path,key) || under(key,path)) total.measured=removed?0:1;
    }
}

void FolderSizes::clear() {
    std::lock_guard guard(lock);
    for (auto& request:batch) request.job->cancelled=true;
    for (auto& request:requests) request.job->cancelled=true;
    requests.clear();
    totals.clear();
    cacheBytes=0;
    clearing=true;
    wake.notify_one();
}

void FolderSizes::putVisible(const SizeRequest& request,size_t row,FolderTotal total) {
    std::lock_guard guard(lock);
    if (request.job->cancelled) return;
    total.hidden=request.job->hidden;
    const auto& item=request.job->rows[row];
    total.measured=item.state==SizeState::Pending?1:GetTickCount64();
    put(item.path,total);
}

void FolderSizes::process(SizeTree* tree,HANDLE volume,DWORD serial) {
    for (const auto& request:batch) {
        auto& job=*request.job;
        if (job.ready || job.cancelled) continue;
        const auto pause=[&] {
            std::unique_lock guard(lock);
            while (transfers && !job.cancelled) wake.wait_for(guard,std::chrono::milliseconds(200));
        };
        const auto plan=policy(request);
        const bool check=request.work==SizeWork::CheckCache;
        const bool manual=request.work==SizeWork::Manual;
        SizeScan scan{volume,job,pause,diskReadGate(job.root)};
        for (size_t i=0;i<job.rows.size() && !job.cancelled;++i) {
            if (plan==Policy::Manual || (check && !tree)) break;
            if (plan==Policy::Hover && request.hovered!=int(i)) continue;
            pause();
            if (job.cancelled) break;
            const auto& path=job.rows[i].path;
            const auto previous=get(path,job.hidden);
            if (previous.measured>1 && (previous.measured>request.queued ||
                (!manual && previous.currentAt(GetTickCount64(),request.opened)))) continue;
            job.checked=i+1;
            FolderTotal total;
            DWORD drive;
            Bytes id;
            if (tree && identity(path,drive,id) && drive==serial) {
                const auto node=tree->get(id);
                if (!manual && node.state==CachedDirectory::Clean) {
                    total.bytes=node.total;
                    putVisible(request,i,total);
                    continue;
                }
                if (check) continue;
                if (scan.measure(*tree,id,node,manual,total)) {
                    putVisible(request,i,total);
                    continue;
                }
            }
            if (check || job.cancelled) continue;
            SpaceUpdate update{i};
            job.measure(path,update,pause);
            total.bytes=update.bytes;
            total.partial=update.skipped!=0;
            putVisible(request,i,total);
        }
        job.ready=true;
    }
}

void FolderSizes::run() {
    SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN);
    SizeTree tree;
    const auto updateBytes=[&] {
        std::error_code error;
        const auto size=std::filesystem::file_size(file,error);
        diskBytes=error?0:size;
        hasTree=!error;
    };
    updateBytes();
    std::unique_lock guard(lock);
    for (;;) {
        wake.wait(guard,[&]{return stopping || clearing || (!requests.empty() && !transfers);});
        if (clearing) {
            clearing=false;
            guard.unlock();
            tree.close();
            if (cacheWriter) {
                DeleteFileW(file.c_str());
                DeleteFileW((file.parent_path()/L"totals.bin").c_str());
            }
            updateBytes();
            guard.lock();
            continue;
        }
        if (stopping) break;
        const auto root=requests.front().job->root.root_path();
        const auto hidden=requests.front().job->hidden;
        for (auto it=requests.begin();it!=requests.end();) {
            if (hidden!=it->job->hidden || root!=it->job->root.root_path()) {
                ++it;
                continue;
            }
            batch.push_back(std::move(*it));
            it=requests.erase(it);
        }
        guard.unlock();
        const auto pending=[&](size_t) {
            return std::any_of(batch.begin(),batch.end(),[](const SizeRequest& r) {
                return !r.job->cancelled && !r.job->ready;
            });
        };
        Catalog journal{root};
        const auto close=[](HANDLE handle){CloseHandle(handle);};
        std::unique_ptr<void,decltype(close)> volume(nullptr,close);
        if (cacheWriter && pending(0) && root.root_name().native().size()==2 &&
            GetDriveTypeW(root.c_str())==DRIVE_FIXED) {
            const auto handle=CreateFileW(root.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            if (handle!=INVALID_HANDLE_VALUE) volume.reset(handle);
        }
        BY_HANDLE_FILE_INFORMATION info{};
        LONGLONG first;
        if (volume && GetFileInformationByHandle(volume.get(),&info) && beginJournal(volume.get(),journal,&first)) {
            try {
                tree.begin(file,info.dwVolumeSerialNumber,hidden);
                const auto synced=tree.sync(volume.get(),journal,first,pending);
                if (!synced) tree.rollback();
                if (synced) {
                    if (!tree.linkedParents.empty()) {
                        std::lock_guard cacheGuard(lock);
                        for (const auto& parent:tree.linkedParents) {
                            for (auto path=parent;path.has_relative_path();path=path.parent_path()) {
                                auto found=totals.find(path);
                                if (found==totals.end()) continue;
                                found->second.measured=1;
                                linksChanged=true;
                            }
                        }
                    }
                    hasTree=true;
                    process(&tree,volume.get(),info.dwVolumeSerialNumber);
                    tree.commit(journal);
                }
            } catch (SizeTree::Error) {
                tree.close();
            }
            updateBytes();
        }
        if (pending(0)) process(nullptr,INVALID_HANDLE_VALUE,0);
        guard.lock();
        batch.clear();
    }
}
