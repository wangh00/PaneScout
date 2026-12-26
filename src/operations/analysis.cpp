#include "analysis.h"
#include "filesystem/remote.h"
#include <unordered_map>

using SpaceItem=std::shared_ptr<const SpaceFile>;

static bool larger(const SpaceItem& a,const SpaceItem& b) {
    return a->size>b->size;
}

void SpaceGroup::add(const SpaceItem& file,size_t limit) {
    if (ranked.size()==limit) {
        if (file->size<=ranked.front()->size) return;
        std::pop_heap(ranked.begin(),ranked.end(),larger);
        ranked.pop_back();
    }
    ranked.push_back(file);
    std::push_heap(ranked.begin(),ranked.end(),larger);
}

void SpaceGroup::merge(const SpaceGroup& group,size_t limit) {
    bytes+=group.bytes;
    count+=group.count;
    for (const auto& file:group.ranked) add(file,limit);
}

void SpaceStats::merge(const SpaceStats& stats) {
    all.merge(stats.all,topLimit);
    for (size_t i=0;i<groups.size();++i) groups[i].merge(stats.groups[i],groupLimit);
}

namespace {
using Kind=SpaceKind;
constexpr Bytes mb=1024*1024;

Kind fileKind(LPCWSTR name) {
    const auto dot=wcsrchr(name,L'.');
    if (!dot) return Kind::Other;
    wchar_t ext[12]{};
    const auto length=wcslen(dot+1);
    if (length>=std::size(ext)) return Kind::Other;
    for (size_t i=0;i<length;++i) {
        const auto ch=dot[i+1];
        ext[i]=ch>=L'A' && ch<=L'Z'?wchar_t(ch+32):ch;
    }
    static const auto types=[] {
        std::unordered_map<std::wstring_view,Kind> map;
        const auto put=[&](Kind kind,std::initializer_list<LPCWSTR> extensions) {
            for (auto key:extensions) map.emplace(key,kind);
        };
        put(Kind::Video,{L"mp4",L"mkv",L"avi",L"mov",L"webm",L"wmv",L"flv",L"m4v",L"mpeg",L"mpg",L"m2ts"});
        put(Kind::Image,{L"jpg",L"jpeg",L"png",L"gif",L"webp",L"bmp",L"svg",L"heic",L"raw",L"dng",L"psd",L"tif",L"tiff",L"avif"});
        put(Kind::Audio,{L"mp3",L"wav",L"flac",L"aac",L"ogg",L"m4a",L"wma",L"opus"});
        put(Kind::Archive,{L"zip",L"rar",L"7z",L"tar",L"gz",L"xz",L"bz2",L"zst",L"tgz",L"cab"});
        put(Kind::Installer,{L"msi",L"msix",L"msixbundle",L"appx",L"iso",L"img",L"apk",L"wim"});
        put(Kind::Document,{L"doc",L"docx",L"xls",L"xlsx",L"ppt",L"pptx",L"pdf",L"txt",L"rtf",L"md",L"csv",L"epub"});
        put(Kind::Code,{L"cpp",L"c",L"h",L"hpp",L"py",L"pyc",L"js",L"ts",L"tsx",L"java",L"cs",L"go",L"rs",L"obj",L"pdb",L"lib"});
        put(Kind::Program,{L"exe",L"dll",L"sys",L"com",L"ocx"});
        return map;
    }();
    const auto it=types.find(ext);
    return it==types.end()?Kind::Other:it->second;
}

struct ReviewRules {
    Path downloads=knownFolder(FOLDERID_Downloads);
    wstring temp;
    Bytes now;
    ReviewRules() {
        wchar_t path[MAX_PATH+1];
        const auto n=GetTempPathW(DWORD(std::size(path)),path);
        if (n && n<std::size(path)) temp.assign(path,n-1);
        FILETIME time;
        GetSystemTimeAsFileTime(&time);
        now=Bytes(time.dwHighDateTime)<<32 | time.dwLowDateTime;
    }
};
}

void SkipDetails::append(const SkipDetails& other) {
    const auto count=std::min(limit-items.size(),other.items.size());
    items.insert(items.end(),other.items.begin(),other.items.begin()+count);
}

struct SpaceCollector {
    const ReviewRules& rules;
    SpaceStats delta;
    SkipDetails details;
    std::shared_ptr<Analysis> child;
    bool protectedPath=false, downloads=false, temporary=false, dependencies=false;

    void enter(const Path& folder) {
        const auto path=folder.c_str();
        const auto within=[](LPCWSTR target,std::wstring_view base) {
            if (base.empty() || _wcsnicmp(target,base.data(),base.size())) return false;
            return !target[base.size()] || target[base.size()]==L'\\';
        };
        const auto subpath=path+folder.root_path().native().size();
        protectedPath=false;
        for (const auto system:{L"Windows",L"Program Files",L"Program Files (x86)",L"ProgramData",
                               L"System Volume Information",L"$Recycle.Bin",L"Recovery"}) {
            if (!within(subpath,system)) continue;
            protectedPath=true;
            return;
        }
        downloads=within(path,rules.downloads.native());
        temporary=within(path,rules.temp);
        dependencies=StrStrIW(path,L"\\node_modules\\") || StrStrIW(path,L"\\__pycache__\\") ||
            !_wcsicmp(PathFindFileNameW(path),L"node_modules") || !_wcsicmp(PathFindFileNameW(path),L"__pycache__");
    }

    Kind review(LPCWSTR name,Bytes size,FILETIME modified,DWORD flags,Kind type) const {
        if (!size || protectedPath || (flags&(FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_OFFLINE))) return Kind::Count;
        if (dependencies) return Kind::Dependencies;
        if (temporary) return Kind::Temporary;
        if (size>=10*mb) {
            const auto ext=PathFindExtensionW(name);
            if (!_wcsicmp(ext,L".log") || !_wcsicmp(ext,L".dmp")) return Kind::Logs;
        }
        if (type==Kind::Archive && size>500*mb) return Kind::LargeArchive;
        const Bytes time=Bytes(modified.dwHighDateTime)<<32 | modified.dwLowDateTime;
        if (!time || time>=rules.now) return Kind::Count;
        const auto age=rules.now-time;
        constexpr Bytes day=86400ull*10000000;
        if (downloads && age>90*day) {
            if (type==Kind::Installer || !_wcsicmp(PathFindExtensionW(name),L".exe")) return Kind::OldInstaller;
            return Kind::OldDownload;
        }
        if (size>100*mb && age>180*day) return Kind::OldLarge;
        return Kind::Count;
    }

    void file(const Path& folder,LPCWSTR name,Bytes size,FILETIME modified,DWORD flags) {
        const auto type=fileKind(name);
        const auto suggestion=review(name,size,modified,flags,type);
        SpaceItem item;
        const auto record=[&](SpaceGroup& group,size_t limit) {
            ++group.count;
            group.bytes+=size;
            if (!size || (group.ranked.size()==limit && size<=group.ranked.front()->size)) return;
            if (!item) item=std::make_shared<SpaceFile>(folder/name,size,modified);
            group.add(item,limit);
        };
        record(delta.all,SpaceStats::topLimit);
        record(delta.groups[size_t(type)],SpaceStats::groupLimit);
        if (suggestion!=Kind::Count) record(delta.groups[size_t(suggestion)],SpaceStats::groupLimit);
    }

    void skip(const Path& path,DWORD error,DWORD tag=0,bool partial=false) {
        if (details.items.size()==SkipDetails::limit) return;
        details.items.push_back(std::make_shared<SkippedPath>(path,error,tag,partial));
    }

    void publish(SpaceBatch& batch) {
        if (!details.items.empty()) {
            batch.details.append(details);
            if (child) child->details.append(details);
            details.items.clear();
        }
        if (!delta.all.count) return;
        batch.stats.merge(delta);
        if (child) child->stats.merge(delta);
        delta={};
    }
};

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
DWORD readFolder(Analysis& job,const Path& folder,size_t& skipped,Visit visit,SpaceCollector* collector=nullptr) {
    WIN32_FIND_DATAW data;
    const auto search=FindFirstFileExW((folder/L"*").c_str(),FindExInfoBasic,&data,
                                      FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
    if (search==INVALID_HANDLE_VALUE) {
        const auto code=GetLastError();
        if (code==ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
        if (collector) collector->skip(folder,code);
        return code;
    }
    do {
        if (job.cancelled) break;
        if (!wcscmp(data.cFileName,L".") || !wcscmp(data.cFileName,L"..")) continue;
        const auto flags=data.dwFileAttributes;
        if (visibilityOf(flags)&~job.hidden) continue;
        if (flags&FILE_ATTRIBUTE_REPARSE_POINT || (job.tool!=Tool::Space && (flags&offline))) {
            if (collector) collector->skip(folder/data.cFileName,0,data.dwReserved0);
            ++skipped;
            continue;
        }
        job.scanned.fetch_add(1,std::memory_order_relaxed);
        const Bytes bytes=(flags&FILE_ATTRIBUTE_DIRECTORY)?0:(Bytes(data.nFileSizeHigh)<<32)|data.nFileSizeLow;
        visit(data.cFileName,bytes,flags,data.ftLastWriteTime);
    } while (FindNextFileW(search,&data));
    const auto error=GetLastError();
    FindClose(search);
    if (error==ERROR_NO_MORE_FILES || job.cancelled) return ERROR_SUCCESS;
    if (collector) collector->skip(folder,error,0,true);
    return error;
}

template<class Visit>
void enumerate(Analysis& job,const Path& root,Remote* remote,Visit visit) {
    vector<Path> stack{root};
    while (!stack.empty() && !job.cancelled) {
        auto folder=std::move(stack.back());
        stack.pop_back();
        if (isRemote(folder)) {
            for (const auto& row:remote->list(folder)) {
                if (visibilityOf(row.attributes)&~job.hidden) continue;
                if (!job.exclude.empty() && PathMatchSpecW(row.name.c_str(),job.exclude.c_str())) continue;
                ++job.scanned;
                if (!row.etag.empty()) job.remoteTags.emplace(row.path(),row.etag);
                visit(row.path(),row.size,row.attributes,row.modified);
                if (row.directory()) stack.push_back(row.path());
            }
            continue;
        }
        const auto error=readFolder(job,folder,job.skipped,[&](LPCWSTR name,Bytes size,DWORD flags,FILETIME modified) {
            if (!job.exclude.empty() && PathMatchSpecW(name,job.exclude.c_str())) return;
            auto path=folder/name;
            visit(path,size,flags,modified);
            if (flags&FILE_ATTRIBUTE_DIRECTORY) stack.push_back(std::move(path));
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
    const ReviewRules rules;
    SpaceCollector direct{rules};
    direct.enter(job.root);
    ULARGE_INTEGER capacity{},free{};
    if (GetDiskFreeSpaceExW(job.root.c_str(),nullptr,&capacity,&free)) {
        std::lock_guard guard(job.batchLock);
        job.pending.capacity=capacity.QuadPart;
        job.pending.free=free.QuadPart;
    }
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
        direct.publish(job.pending);
    };
    const auto error=readFolder(job,job.root,skipped,[&](LPCWSTR name,Bytes size,DWORD flags,FILETIME modified) {
        ToolRow row{job.root/name,{},size,0,flags};
        if (row.directory()) {
            roots.push_back({row.path,index});
            row.state=SizeState::Pending;
        }
        if (!row.directory()) direct.file(job.root,name,size,modified,flags);
        batch.push_back(std::move(row));
        ++index;
        if (batch.size()==512) publish();
    },&direct);
    publish();
    if (error) {
        job.issue=job.root.wstring()+L"  "+errorText(error);
        return;
    }
    if (job.cancelled) return;

    std::atomic_size_t next=0;
    const auto scan=[&] {
        while (!job.cancelled) {
            const auto i=next.fetch_add(1);
            if (i>=roots.size()) return;
            const auto& root=roots[i];
            SpaceCollector collector{rules};
            collector.child=std::make_shared<Analysis>();
            SpaceUpdate update{root.index};
            const auto send=[&] {
                std::lock_guard guard(job.batchLock);
                job.pending.changes.push_back(update);
                collector.publish(job.pending);
            };
            send();
            job.measure(root.path,update,send,&collector);
            if (job.cancelled) return;
            update.state=update.skipped?SizeState::Partial:SizeState::Complete;
            send();

            // Keep the three most expensive first-level scans for immediate drill-down.
            auto& child=collector.child;
            if (!child) continue;
            child->tool=Tool::Space;
            child->root=root.path;
            child->hidden=job.hidden;
            child->total=update.bytes;
            child->skipped=update.skipped;
            child->links=update.links;
            child->capacity=capacity.QuadPart;
            child->free=free.QuadPart;
            child->ready=true;
            std::lock_guard guard(job.batchLock);
            auto& children=job.children;
            children.push_back(std::move(child));
            std::sort(children.begin(),children.end(),[](const auto& a,const auto& b) {
                return a->stats.all.count>b->stats.all.count;
            });
            if (children.size()>3) children.pop_back();
        }
    };
    vector<std::jthread> workers;
    const auto drive=job.root.root_path();
    if (roots.size()>1 && GetDriveTypeW(drive.c_str())==DRIVE_FIXED && lowSeekCost(drive)) {
        for (size_t i=1;i<std::min<size_t>(3,roots.size());++i) workers.emplace_back(scan);
    }
    scan();
}

void compareTrees(Analysis& job,vector<BYTE>& buffers) {
    const bool remoteLeft=isRemote(job.root);
    std::unique_ptr<Remote> remote;
    if (remoteLeft || isRemote(job.right)) {
        remote=std::make_unique<Remote>(remoteLeft?job.root:job.right,[&]{return !job.cancelled;});
        job.remoteRevision=remote->revision();
    }
    std::unordered_map<wstring,size_t> left;
    enumerate(job,job.root,remote.get(),[&](const Path& path,Bytes size,DWORD flags,FILETIME modified) {
        left.emplace(lower(path.lexically_relative(job.root).wstring()),job.rows.size());
        job.rows.push_back({path,{},size,0,flags,0,Difference::Left});
        job.rows.back().modified=modified;
    });
    if (!job.issue.empty() || job.cancelled) return;
    enumerate(job,job.right,remote.get(),[&](const Path& path,Bytes size,DWORD flags,FILETIME modified) {
        const auto it=left.find(lower(path.lexically_relative(job.right).wstring()));
        if (it==left.end()) {
            job.rows.push_back({{},path,0,size,flags,0,Difference::Right});
            job.rows.back().otherModified=modified;
            return;
        }
        auto& row=job.rows[it->second];
        left.erase(it);
        row.other=path;
        row.otherModified=modified;
        row.second=size;
        row.difference=Difference::Type;
        if (row.directory()!=bool(flags&FILE_ATTRIBUTE_DIRECTORY)) return;
        row.difference=Difference::Equal;
        if (row.directory()) return;
        ++job.checked;
        if (job.quick) {
            if (row.size!=size || CompareFileTime(&row.modified,&modified)!=0)
                row.difference=Difference::Content;
            return;
        }
        if (remote && row.size==size) {
            Reader local(remoteLeft?path:row.path,size);
            row.difference=Difference::Unreadable;
            if (local.file!=INVALID_HANDLE_VALUE)
                row.difference=remote->matches(remoteLeft?row.path:path,local.file,size)?Difference::Equal:Difference::Content;
            return;
        }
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

void Analysis::measure(const Path& startFolder,SpaceUpdate& update,const std::function<void()>& send,SpaceCollector* collector) {
    struct PendingFolder { Path path; size_t branch; };
    auto gate=diskReadGate(startFolder);
    vector<PendingFolder> stack{{startFolder,SIZE_MAX}};
    auto last=GetTickCount64();
    const auto progress=[&] {
        const auto now=GetTickCount64();
        if (now-last<150) return;
        last=now;
        send();
    };
    while (!stack.empty() && !cancelled) {
        const auto current=std::move(stack.back());
        stack.pop_back();
        const auto& folder=current.path;
        const bool first=current.branch==SIZE_MAX;
        const auto before=update.bytes, skippedBefore=update.skipped;
        if (collector) collector->enter(folder);
        std::unique_lock<std::mutex> turn;
        if (gate) turn=std::unique_lock(*gate);
        const auto code=readFolder(*this,folder,update.skipped,[&](LPCWSTR name,Bytes bytes,DWORD flags,FILETIME modified) {
            size_t branch=first?0:current.branch;
            if (first && collector && collector->child) {
                auto& rows=collector->child->rows;
                branch=rows.size();
                if (branch<2048) rows.push_back({folder/name,{},bytes,0,flags});
                if (branch==2048) collector->child.reset();
            }
            if (flags&FILE_ATTRIBUTE_DIRECTORY) {
                stack.push_back({folder/name,branch});
                return;
            }
            if (collector) collector->file(folder,name,bytes,modified,flags);
            update.bytes+=bytes;
            ++update.files;
            if (update.files%1024==0) progress();
        },collector);
        if (gate) turn.unlock();
        const auto linkCount=update.skipped-skippedBefore;
        update.links+=linkCount;
        if (code) ++update.skipped;
        if (first && code && collector) collector->child.reset();
        if (!first && collector && collector->child) {
            auto& row=collector->child->rows[current.branch];
            row.size+=update.bytes-before;
            row.links+=unsigned(linkCount);
            row.skipped+=unsigned(update.skipped-skippedBefore);
            if (row.skipped) row.state=SizeState::Partial;
        }
        if (first) send();
        progress();
    }
}

void Analysis::retryFolders(vector<Path> paths) {
    const ReviewRules rules;
    SpaceCollector collector{rules};
    for (size_t i=0;i<paths.size() && !cancelled;++i) {
        const auto& path=paths[i];
        SpaceUpdate update{i};
        const auto flags=GetFileAttributesW(path.c_str());
        if (flags==INVALID_FILE_ATTRIBUTES) {
            collector.skip(path,GetLastError());
            ++update.skipped;
        }
        if (flags!=INVALID_FILE_ATTRIBUTES && (flags&FILE_ATTRIBUTE_REPARSE_POINT)) {
            collector.skip(path,0);
            ++update.skipped;
            ++update.links;
        }
        if (!update.skipped && !(flags&FILE_ATTRIBUTE_DIRECTORY)) {
            collector.skip(path,ERROR_DIRECTORY);
            ++update.skipped;
        }
        if (!update.skipped) measure(path,update,[]{},&collector);
        pending.changes.push_back(update);
        ++checked;
    }
    collector.publish(pending);
    ready=true;
}

void TextComparison::align(const std::atomic_bool& cancelled) {
    const auto& left=lines[0];
    const auto& right=lines[1];
    const int n=int(left.size()),m=int(right.size());
    rows.reserve(std::max(n,m));
    int start=0;
    while (start<n && start<m && left[start]==right[start]) {
        rows.push_back({start,start,false});
        ++start;
    }
    int a=n,b=m;
    while (a>start && b>start && left[a-1]==right[b-1]) {
        --a;
        --b;
    }

    // Hunt–Szymanski: align common lines without allocating a rectangular diff matrix.
    struct Match { int left,right,previous; };
    vector<Match> matches;
    vector<int> tails;
    std::unordered_map<std::wstring_view,vector<int>> positions;
    for (int j=start;j<b && !cancelled;++j) positions[right[j]].push_back(j);
    const size_t maxRepeats=std::clamp(1000000/std::max(1,a-start),8,256);
    for (int i=start;i<a && !cancelled;++i) {
        const auto found=positions.find(left[i]);
        if (found==positions.end() || found->second.size()>maxRepeats) continue;
        const auto& offsets=found->second;
        for (auto pos=offsets.rbegin();pos!=offsets.rend();++pos) {
            const auto end=std::lower_bound(tails.begin(),tails.end(),*pos,
                [&](int index,int j){return matches[index].right<j;});
            if (end!=tails.end() && matches[*end].right==*pos) continue;
            matches.push_back({i,*pos,end==tails.begin()?-1:*(end-1)});
            const int index=int(matches.size())-1;
            if (end==tails.end()) {
                tails.push_back(index);
                continue;
            }
            *end=index;
        }
    }
    if (cancelled) return;
    for (int i=int(tails.size())-1;i>0;--i) tails[i-1]=matches[tails[i]].previous;
    int x=start,y=start;
    const auto gap=[&](int stopLeft,int stopRight) {
        while (x<stopLeft && y<stopRight) {
            const bool changed=left[x]!=right[y];
            rows.push_back({x++,y++,changed});
            modified+=changed;
        }
        while (x<stopLeft) {
            rows.push_back({x++,-1,true});
            ++removed;
        }
        while (y<stopRight) {
            rows.push_back({-1,y++,true});
            ++inserted;
        }
    };
    for (const auto index:tails) {
        gap(matches[index].left,matches[index].right);
        rows.push_back({x++,y++,false});
    }
    gap(a,b);
    while (x<n) rows.push_back({x++,y++,false});
}

void Analysis::run() {
    if (tool==Tool::TextDiff) {
        text=std::make_unique<TextComparison>();
        for (int side=0;side<2 && !cancelled;++side) {
            const auto& path=side?right:root;
            const auto status=text->read(side,path,cancelled);
            if (status==Text::Completed) continue;
            issue=path.filename().native()+L"    "+tr(status);
            break;
        }
        if (issue.empty() && !cancelled) text->align(cancelled);
        ready=true;
        return;
    }
    if (tool==Tool::Space) {
        measureSpace(*this);
        ready=true;
        return;
    }
    if (tool==Tool::Tags) {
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
        try {
            compareTrees(*this,buffers);
        } catch (const RemoteError& error) {
            issue=error.message;
        }
    }
    if (cancelled || !issue.empty()) rows.clear();
    ready=true;
}
