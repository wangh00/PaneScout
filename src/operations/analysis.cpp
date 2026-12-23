#include "analysis.h"
#include <unordered_map>

namespace {
constexpr DWORD offline=FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;
constexpr DWORD blockSize=128*1024;

struct Reader {
    HANDLE file;
    explicit Reader(const Path& path,Bytes size) :
        file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                         FILE_FLAG_SEQUENTIAL_SCAN|FILE_FLAG_OPEN_REPARSE_POINT,nullptr)) {
        if (file==INVALID_HANDLE_VALUE) return;
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileInformationByHandle(file,&info) &&
            !(info.dwFileAttributes&(offline|FILE_ATTRIBUTE_REPARSE_POINT)) &&
            ((Bytes(info.nFileSizeHigh)<<32)|info.nFileSizeLow)==size) return;
        CloseHandle(file);
        file=INVALID_HANDLE_VALUE;
    }
    ~Reader() { if (file!=INVALID_HANDLE_VALUE) CloseHandle(file); }
    bool read(BYTE* buffer,DWORD length) const {
        DWORD actual;
        return ReadFile(file,buffer,length,&actual,nullptr) && actual==length;
    }
};

Difference compareFiles(const Path& a,const Path& b,Bytes size,Analysis& job,vector<BYTE>& buffers) {
    Reader first(a,size),second(b,size);
    if (first.file==INVALID_HANDLE_VALUE || second.file==INVALID_HANDLE_VALUE) return Difference::Unreadable;
    auto left=buffers.data(),right=left+blockSize;
    while (size>0) {
        const DWORD n=DWORD(std::min<Bytes>(size,blockSize));
        if (job.cancelled || !first.read(left,n) || !second.read(right,n)) return Difference::Unreadable;
        if (memcmp(left,right,n)) return Difference::Content;
        size-=n;
    }
    return Difference::Equal;
}

template<class Visit>
DWORD readFolder(Analysis& job,const Path& folder,size_t& skipped,Visit visit) {
    WIN32_FIND_DATAW data;
    const auto search=FindFirstFileExW((folder/L"*").c_str(),FindExInfoBasic,&data,
                                      FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
    if (search==INVALID_HANDLE_VALUE) {
        const auto code=GetLastError();
        return code==ERROR_FILE_NOT_FOUND?ERROR_SUCCESS:code;
    }
    do {
        if (job.cancelled) break;
        if (!wcscmp(data.cFileName,L".") || !wcscmp(data.cFileName,L"..")) continue;
        const auto flags=data.dwFileAttributes;
        if (!job.hidden && (flags&FILE_ATTRIBUTE_HIDDEN)) continue;
        if (flags&FILE_ATTRIBUTE_REPARSE_POINT || (job.tool!=Tool::Space && (flags&offline))) {
            ++skipped;
            continue;
        }
        job.scanned.fetch_add(1,std::memory_order_relaxed);
        const Bytes bytes=(flags&FILE_ATTRIBUTE_DIRECTORY)?0:(Bytes(data.nFileSizeHigh)<<32)|data.nFileSizeLow;
        visit(data.cFileName,bytes,flags);
    } while (FindNextFileW(search,&data));
    const auto error=GetLastError();
    FindClose(search);
    return error==ERROR_NO_MORE_FILES || job.cancelled?ERROR_SUCCESS:error;
}

template<class Visit>
void enumerate(Analysis& job,const Path& root,Visit visit) {
    vector<Path> stack{root};
    while (!stack.empty() && !job.cancelled) {
        auto folder=std::move(stack.back());
        stack.pop_back();
        const auto error=readFolder(job,folder,job.skipped,[&](LPCWSTR name,Bytes size,DWORD flags) {
            auto path=folder/name;
            visit(path,size,flags);
            if (flags&FILE_ATTRIBUTE_DIRECTORY) stack.push_back(std::move(path));
            if (!(flags&FILE_ATTRIBUTE_DIRECTORY)) ++job.files;
        });
        if (!error) continue;
        if (folder==root) {
            job.issue=root.wstring()+L"  "+errorText(error);
            return;
        }
        ++job.skipped;
    }
}

void measureSpace(Analysis& job) {
    struct Folder { Path path; size_t index; };
    vector<Folder> roots;
    vector<ToolRow> batch;
    size_t index=0, skipped=0;
    const auto publish=[&] {
        std::lock_guard guard(job.batchLock);
        for (auto& row:batch) job.pending.added.push_back(std::move(row));
        batch.clear();
        job.pending.skipped+=skipped;
        skipped=0;
    };
    const auto error=readFolder(job,job.root,skipped,[&](LPCWSTR name,Bytes size,DWORD flags) {
        ToolRow row{job.root/name,{},size,0,flags};
        if (row.directory()) {
            roots.push_back({row.path,index});
            row.state=SizeState::Pending;
        }
        if (!row.directory()) row.count=1;
        batch.push_back(std::move(row));
        ++index;
        if (batch.size()==512) publish();
    });
    publish();
    if (error) {
        job.issue=job.root.wstring()+L"  "+errorText(error);
        return;
    }
    if (job.cancelled) return;
    ULARGE_INTEGER capacity{},free{};
    if (GetDiskFreeSpaceExW(job.root.c_str(),nullptr,&capacity,&free)) {
        job.capacity=capacity.QuadPart;
        job.free=free.QuadPart;
    }

    std::atomic_size_t next=0;
    const auto scan=[&] {
        while (!job.cancelled) {
            const auto i=next.fetch_add(1);
            if (i>=roots.size()) return;
            const auto& root=roots[i];
            SpaceUpdate update{root.index};
            const auto send=[&] {
                std::lock_guard guard(job.batchLock);
                job.pending.changes.push_back(update);
            };
            send();
            job.measure(root.path,update,send);
            if (job.cancelled) return;
            update.state=update.skipped?SizeState::Partial:SizeState::Complete;
            send();
        }
    };
    // 仅在本地固定磁盘并行处理互不重叠的一级目录，网络盘保持串行。
    vector<std::jthread> workers;
    if (roots.size()>1 && GetDriveTypeW(job.root.root_path().c_str())==DRIVE_FIXED) {
        for (size_t i=1;i<std::min<size_t>(3,roots.size());++i) workers.emplace_back(scan);
    }
    scan();
}

void compareTrees(Analysis& job,vector<BYTE>& buffers) {
    std::unordered_map<wstring,size_t> left;
    enumerate(job,job.root,[&](const Path& path,Bytes size,DWORD flags) {
        left.emplace(lower(path.lexically_relative(job.root).wstring()),job.rows.size());
        job.rows.push_back({path,{},size,0,flags,0,Difference::Left});
    });
    if (!job.issue.empty() || job.cancelled) return;
    enumerate(job,job.right,[&](const Path& path,Bytes size,DWORD flags) {
        const auto it=left.find(lower(path.lexically_relative(job.right).wstring()));
        if (it==left.end()) {
            job.rows.push_back({{},path,0,size,flags,0,Difference::Right});
            return;
        }
        auto& row=job.rows[it->second];
        left.erase(it);
        row.other=path;
        row.second=size;
        row.difference=Difference::Type;
        if (row.directory()!=bool(flags&FILE_ATTRIBUTE_DIRECTORY)) return;
        row.difference=Difference::Equal;
        if (row.directory()) return;
        ++job.checked;
        row.difference=row.size!=size ? Difference::Content : compareFiles(row.path,path,size,job,buffers);
    });
    if (job.cancelled || !job.issue.empty()) return;
    std::erase_if(job.rows,[](const auto& row) {return row.directory() && row.difference==Difference::Equal;});
    for (const auto& row:job.rows) {
        if (row.difference!=Difference::Equal) ++job.differences;
        if (row.difference==Difference::Unreadable) ++job.skipped;
    }
    std::sort(job.rows.begin(),job.rows.end(),[](const auto& a,const auto& b) {
        if (a.difference!=b.difference) return a.difference>b.difference;
        return a.path.empty()?a.other<b.other:a.path<b.path;
    });
}

}

void FolderIds::record(const Path& path) {
    DWORD serial;
    Bytes id;
    if (ids.size()==limit || !identity(path,serial,id) || (!ids.empty() && serial!=volume)) {
        ids.clear();
        return;
    }
    volume=serial;
    ids.push_back(id);
}

void Analysis::measure(const Path& startFolder,SpaceUpdate& update,const std::function<void()>& send,FolderIds* folders) {
    vector<Path> stack{startFolder};
    auto last=GetTickCount64();
    const auto progress=[&] {
        const auto now=GetTickCount64();
        if (now-last<100) return;
        last=now;
        send();
    };
    while (!stack.empty() && !cancelled) {
        auto folder=std::move(stack.back());
        stack.pop_back();
        if (folders) {
            folders->record(folder);
            if (folders->ids.empty()) folders=nullptr;
        }
        const auto code=readFolder(*this,folder,update.skipped,[&](LPCWSTR name,Bytes bytes,DWORD flags) {
            if (flags&FILE_ATTRIBUTE_DIRECTORY) {
                stack.push_back(folder/name);
                return;
            }
            update.bytes+=bytes;
            ++update.files;
            if (update.files%1024==0) progress();
        });
        if (code) ++update.skipped;
        if (folder==startFolder) send();
        progress();
    }
}

void Analysis::run() {
    if (tool==Tool::Space) {
        measureSpace(*this);
        ready=true;
        return;
    }
    if (tool==Tool::Basket) {
        for (auto& row:rows) {
            if (cancelled) break;
            WIN32_FILE_ATTRIBUTE_DATA info;
            ++scanned;
            if (!GetFileAttributesExW(row.path.c_str(),GetFileExInfoStandard,&info)) {
                row.difference=Difference::Unreadable;
                ++skipped;
                continue;
            }
            row.attributes=info.dwFileAttributes;
            row.size=(Bytes(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
        }
    }
    if (tool==Tool::Compare) {
        vector<BYTE> buffers(blockSize*2);
        compareTrees(*this,buffers);
    }
    if (cancelled || !issue.empty()) rows.clear();
    ready=true;
}
