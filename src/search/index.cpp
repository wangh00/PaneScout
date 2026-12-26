#include "index.h"
#include "filesystem/watch.h"
#include "operations/analysis.h"
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace {
struct BackgroundIndex {
    BackgroundIndex() {
        SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN);
        THREAD_POWER_THROTTLING_STATE eco{THREAD_POWER_THROTTLING_CURRENT_VERSION,
            THREAD_POWER_THROTTLING_EXECUTION_SPEED,THREAD_POWER_THROTTLING_EXECUTION_SPEED};
        SetThreadInformation(GetCurrentThread(),ThreadPowerThrottling,&eco,sizeof(eco));
    }
    ~BackgroundIndex() {
        THREAD_POWER_THROTTLING_STATE normal{THREAD_POWER_THROTTLING_CURRENT_VERSION};
        SetThreadInformation(GetCurrentThread(),ThreadPowerThrottling,&normal,sizeof(normal));
        SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_END);
    }
};

struct FileHeader {
    uint32_t version=0x4d464d07;
    DWORD serial;
    Bytes journal;
    LONGLONG cursor;
    uint32_t folders, skipped, rootLength, mft;
};

struct GroupHeader {
    Bytes id;
    uint32_t length, items, characters, hidden;
};

Path cacheFile(const Path& cache,const Path& root,const wstring& rules={}) {
    Bytes hash=14695981039346656037ULL;
    for (auto c:lower(root.wstring())) hash=(hash^c)*1099511628211ULL;
    if (!rules.empty()) hash^=std::hash<wstring>{}(rules);
    return cache/(to_wstring(hash)+L".mfi");
}

bool save(const Path& file,const Catalog& index) {
    const auto temporary=file.wstring()+L"."+to_wstring(GetCurrentProcessId())+L"."+
                         to_wstring(GetCurrentThreadId())+L".tmp";
    std::ofstream output(Path(temporary),std::ios::binary|std::ios::trunc);
    if (!output) return false;
    const auto write=[&](const auto* data,size_t count) {
        output.write(reinterpret_cast<const char*>(data),count*sizeof(*data));
    };
    FileHeader header{};
    header.serial=index.serial;
    header.journal=index.journal;
    header.mft=index.mft;
    header.cursor=index.cursor;
    header.folders=uint32_t(index.folders.size());
    header.skipped=index.skipped;
    header.rootLength=uint32_t(index.root.native().size());
    write(&header,1);
    write(index.root.c_str(),header.rootLength);
    for (const auto& folder:index.folders) {
        const GroupHeader group{folder.id,uint32_t(folder.path.native().size()),uint32_t(folder.items.size()),
                                uint32_t(folder.names.size()),folder.hidden};
        write(&group,1);
        write(folder.path.c_str(),group.length);
        write(folder.items.data(),group.items);
        write(folder.names.data(),group.characters);
    }
    output.close();
    if (output && MoveFileExW(temporary.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temporary.c_str());
    return false;
}

bool load(const Path& file,Catalog& index,bool volumeAccess,bool& migrated) {
    std::ifstream input(file,std::ios::binary|std::ios::ate);
    if (!input) return false;
    auto left=std::streamoff(input.tellg());
    input.seekg(0);
    const auto read=[&](auto* data,size_t count) {
        const auto bytes=std::streamoff(sizeof(*data)*count);
        if (bytes>left) return false;
        left-=bytes;
        return bool(input.read(reinterpret_cast<char*>(data),bytes));
    };
    FileHeader header;
    if (!read(&header,1)) return false;
    const bool legacyHidden=header.version==0x4d464d04;
    const bool legacyLength=legacyHidden || header.version==0x4d464d05;
    migrated=legacyLength || header.version==0x4d464d06;
    struct LegacyItem { IndexedName item; uint32_t length; };
    const auto recordSize=legacyLength?sizeof(LegacyItem):sizeof(IndexedName);
    if ((!migrated && header.version!=FileHeader{}.version) || header.serial!=index.serial ||
        (header.mft && !volumeAccess) || header.rootLength!=index.root.native().size() ||
        !header.folders || header.folders>left/sizeof(GroupHeader)) return false;
    wstring root(header.rootLength,0);
    if (!read(root.data(),root.size()) || _wcsicmp(root.c_str(),index.root.c_str())) return false;
    vector<FolderIndex> folders;
    std::unordered_map<Path,unsigned> hiddenFolders;
    size_t count=0;
    for (uint32_t i=0;i<header.folders;++i) {
        GroupHeader group;
        if (!read(&group,1) || group.length>32767 ||
            group.items*recordSize+group.characters*2ULL>Bytes(left) || group.items>group.characters ||
            group.characters>group.items*255ULL) return false;
        wstring directory(group.length,0);
        if (!read(directory.data(),group.length) || directory.find(L'\0')!=wstring::npos) return false;
        FolderIndex folder{directory,group.id,group.hidden};
        if (!under(folder.path,index.root) || folder.path.lexically_normal()!=folder.path) return false;
        folder.items.resize(group.items);
        folder.names.resize(group.characters);
        if (legacyLength) {
            vector<LegacyItem> records(group.items);
            if (!read(records.data(),group.items)) return false;
            for (size_t n=0;n<records.size();++n) {
                const auto end=n+1<records.size()?records[n+1].item.offset:group.characters;
                if (Bytes(records[n].item.offset)+records[n].length!=end) return false;
                folder.items[n]=records[n].item;
            }
        }
        if (!legacyLength && !read(folder.items.data(),group.items)) return false;
        if (!folder.items.empty() && folder.items.front().offset) return false;
        if (!read(folder.names.data(),group.characters)) return false;
        for (const auto& item:folder.items) {
            const auto end=&item==&folder.items.back()?group.characters:(&item+1)->offset;
            if (end<=item.offset || end>group.characters || end-item.offset>255) return false;
            const auto name=folder.name(item);
            if (!migrated) folder.nameMask|=item.mask;
            if (name==L"." || name==L".." || name.find_first_of(L"\\/:",0,4)!=name.npos) return false;
            if (legacyHidden && (item.attributes&FILE_ATTRIBUTE_DIRECTORY) && (item.attributes&FILE_ATTRIBUTE_HIDDEN))
                hiddenFolders.emplace(folder.path/name,visibilityOf(item.attributes));
        }
        if (migrated) {
            FolderIndex updated{folder.path,folder.id,folder.hidden};
            updated.items.reserve(group.items);
            updated.names.reserve(group.characters);
            for (const auto& item:folder.items)
                updated.add(folder.name(item),item.attributes,item.size,item.modified);
            folder=std::move(updated);
        }
        count+=folder.items.size();
        folders.push_back(std::move(folder));
    }
    if (left!=0) return false;
    if (legacyHidden) {
        // 旧索引只记下是否经过隐藏目录，使用已有目录项还原沿途各级的属性。
        for (auto& folder:folders) {
            if (!folder.hidden) continue;
            unsigned flags=0;
            for (auto path=folder.path;path!=index.root && path.has_relative_path();path=path.parent_path()) {
                const auto it=hiddenFolders.find(path);
                if (it!=hiddenFolders.end()) flags|=it->second;
            }
            if (flags) folder.hidden=flags;
        }
    }
    index.folders=std::move(folders);
    index.count=count;
    index.skipped=header.skipped;
    index.journal=header.journal;
    index.mft=header.mft!=0;
    index.cursor=header.cursor;
    return true;
}

void addItem(FolderIndex& folder,const WIN32_FIND_DATAW& data) {
    folder.add(data.cFileName,data.dwFileAttributes,(Bytes(data.nFileSizeHigh)<<32)|data.nFileSizeLow,data.ftLastWriteTime);
}

bool walk(Catalog& index,vector<FolderIndex> pending,const Path& excluded,const Pulse& pulse,
          const std::unordered_set<Bytes>* modified=nullptr) {
    std::unordered_multimap<size_t,size_t> previous;
    if (modified) {
        for (size_t i=0;i<index.folders.size();++i)
            previous.emplace(index.folders[i].pathKey,i);
        index.skipped=0;
    }
    auto gate=diskReadGate(index.root);
    while (!pending.empty()) {
        auto folder=std::move(pending.back());
        pending.pop_back();
        if (!pulse(index.count)) return false;
        if (under(folder.path,excluded) || index.skips(folder.path)) continue;
        auto position=index.folders.size();
        if (modified) {
            const auto range=previous.equal_range(folder.pathKey);
            const auto found=std::find_if(range.first,range.second,[&](const auto& entry) {
                return index.folders[entry.second].path==folder.path;
            });
            if (found!=range.second) {
                position=found->second;
                previous.erase(found);
                auto& existing=index.folders[position];
                if (existing.id && !modified->contains(existing.id)) {
                    existing.hidden=folder.hidden;
                    for (const auto& item:existing.items) {
                        if (!(item.attributes&FILE_ATTRIBUTE_DIRECTORY) || item.attributes&FILE_ATTRIBUTE_REPARSE_POINT) continue;
                        pending.push_back({existing.path/existing.name(item),0,
                                           existing.hidden | visibilityOf(item.attributes)});
                    }
                    continue;
                }
            }
        }
        std::unique_lock<std::mutex> turn;
        if (gate) turn=std::unique_lock(*gate);
        if (index.journal) {
            const auto handle=CreateFileW(folder.path.c_str(),FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            if (handle!=INVALID_HANDLE_VALUE) {
                BY_HANDLE_FILE_INFORMATION info{};
                if (GetFileInformationByHandle(handle,&info)) folder.id=(Bytes(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
                CloseHandle(handle);
            }
        }
        WIN32_FIND_DATAW data;
        const auto find=FindFirstFileExW((folder.path/L"*").c_str(),FindExInfoBasic,&data,
                                         FindExSearchNameMatch,nullptr,FIND_FIRST_EX_LARGE_FETCH);
        if (find==INVALID_HANDLE_VALUE) {
            const auto error=GetLastError();
            if (error!=ERROR_FILE_NOT_FOUND) {
                ++index.skipped;
                if (folder.path==index.root) index.issue=errorText(error);
                folder.path.clear();
            }
        }
        if (find!=INVALID_HANDLE_VALUE) {
            do {
                if (!wcscmp(data.cFileName,L".") || !wcscmp(data.cFileName,L"..")) continue;
                if (data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) {
                    const auto path=folder.path/data.cFileName;
                    if (under(path,excluded) || index.skips(path)) continue;
                    if (!(data.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                        pending.push_back({path,0,folder.hidden | visibilityOf(data.dwFileAttributes)});
                }
                addItem(folder,data);
                if ((folder.items.size()&2047)==0 && !pulse(index.count+folder.items.size())) {
                    FindClose(find);
                    return false;
                }
            } while (FindNextFileW(find,&data));
            if (GetLastError()!=ERROR_NO_MORE_FILES) ++index.skipped;
            FindClose(find);
        }
        index.count+=folder.items.size();
        folder.items.shrink_to_fit();
        folder.names.shrink_to_fit();
        if (position==index.folders.size()) {
            if (!folder.path.empty()) index.folders.push_back(std::move(folder));
            continue;
        }
        index.count-=index.folders[position].items.size();
        index.folders[position]=std::move(folder);
    }
    if (modified) {
        for (const auto& [hash,pos]:previous) {
            index.count-=index.folders[pos].items.size();
            index.folders[pos].path.clear();
        }
        std::erase_if(index.folders,[](const FolderIndex& folder){return folder.path.empty();});
    }
    return true;
}

bool update(Catalog& index,const ChangedPaths& paths,const Path& excluded,const Pulse& pulse,
            const std::pair<Path,Path>& renamed={}) {
    std::unordered_map<wstring,std::unordered_map<wstring,Path>> groups;
    for (const auto& value:paths) {
        const Path path(value);
        if (!under(path,index.root) || under(path,excluded)) continue;
        groups[lower(path.parent_path().wstring())][lower(path.filename().wstring())]=path;
    }
    if (groups.empty()) return false;
    std::unordered_set<size_t> targets;
    for (const auto& group:groups) targets.insert(std::hash<wstring>{}(group.first));
    vector<Path> removed;
    vector<FolderIndex> pending;
    for (auto& folder:index.folders) {
        if (!targets.contains(folder.pathKey)) continue;
        const auto changes=groups.find(lower(folder.path.wstring()));
        if (changes==groups.end()) continue;
        const auto& files=changes->second;
        FolderIndex next{folder.path,folder.id,folder.hidden};
        next.items.reserve(folder.items.size()+files.size());
        next.names.reserve(folder.names.size());
        for (const auto& item:folder.items) {
            const auto name=folder.name(item);
            if (files.contains(lower(wstring(name)))) {
                if (item.attributes&FILE_ATTRIBUTE_DIRECTORY) removed.push_back(folder.path/name);
                continue;
            }
            const auto offset=uint32_t(next.names.size());
            next.names.insert(next.names.end(),name.begin(),name.end());
            next.nameMask|=item.mask;
            next.items.push_back(item);
            next.items.back().offset=offset;
        }
        for (const auto& [key,path]:files) {
            WIN32_FIND_DATAW data;
            const auto find=FindFirstFileExW(path.c_str(),FindExInfoBasic,&data,FindExSearchNameMatch,nullptr,0);
            if (find==INVALID_HANDLE_VALUE) continue;
            FindClose(find);
            if ((data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && index.skips(path)) continue;
            addItem(next,data);
            if ((data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && !(data.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                pending.push_back({folder.path/data.cFileName,0,folder.hidden | visibilityOf(data.dwFileAttributes)});
        }
        index.count=index.count-folder.items.size()+next.items.size();
        folder=std::move(next);
    }
    if (removed.size()==1 && pending.size()==1 && !index.skipped) {
        const auto& from=removed.front();
        const auto& to=pending.front().path;
        const auto original=std::ranges::find(index.folders,from,&FolderIndex::path);
        const bool nested=std::ranges::any_of(paths,[&](const auto& value) {
            const Path changed(value);
            return (changed!=from && under(changed,from)) || (changed!=to && under(changed,to));
        });
        const bool rulesChanged=std::ranges::any_of(index.exclusions,[&](const Path& rule) {
            return rule.is_absolute() && (under(rule,from) || under(rule,to));
        });
        if (!nested && !rulesChanged && original!=index.folders.end() && original->hidden==pending.front().hidden) {
            DWORD serial;
            Bytes id;
            const bool same=original->id?identity(to,serial,id) && id==original->id && (!index.serial || serial==index.serial)
                :renamed.first==from && renamed.second==to;
            if (same) {
                for (auto& node:index.folders) {
                    if (!under(node.path,from)) continue;
                    node.path=to.native()+node.path.native().substr(from.native().size());
                    node.pathKey=std::hash<wstring>{}(lower(node.path.native()));
                }
                return true;
            }
        }
    }
    if (!removed.empty()) {
        std::erase_if(index.folders,[&](const auto& folder) {
            for (const auto& path:removed) {
                if (!under(folder.path,path)) continue;
                index.count-=folder.items.size();
                return true;
            }
            return false;
        });
        std::erase_if(pending,[&](const auto& folder) {
            for (const auto& parent:removed)
                if (folder.path.native().size()>parent.native().size() && under(folder.path,parent)) return true;
            return false;
        });
    }
    return walk(index,std::move(pending),excluded,pulse);
}


}


bool Catalog::skips(const Path& folder) const {
    return std::ranges::any_of(exclusions,[&](const Path& rule) {
        if (rule.is_absolute()) return under(folder,rule);
        return !_wcsicmp(folder.filename().c_str(),rule.c_str());
    });
}

bool FastSearch::matches(const vector<Path>& paths) const {
    return std::equal(roots.begin(),roots.end(),paths.begin(),paths.end(),
        [](const Path& a,const Path& b){return !_wcsicmp(a.c_str(),b.c_str());});
}

std::shared_ptr<FastSearch> FastSearch::acquire(const Path& cache,vector<Path> roots,const wstring& exclusions) {
    // Only the UI thread attaches panes. Workers keep the index alive until the last pane leaves.
    static vector<std::weak_ptr<FastSearch>> engines;
    std::erase_if(engines,[](const auto& item){return item.expired();});
    for (const auto& item:engines) {
        auto engine=item.lock();
        if (engine && !engine->stopping && engine->exclusions==exclusions && engine->matches(roots)) return engine;
    }
    auto engine=std::make_shared<FastSearch>();
    engine->cache=cache;
    engine->exclusions=exclusions;
    engine->roots=std::move(roots);
    engines.emplace_back(engine);
    return engine;
}

void FastSearch::submit(const Pane* pane,HWND window,int side,SearchRequest next,bool rebuild) {
    std::lock_guard guard(lock);
    const bool start=clients.empty();
    auto client=std::find_if(clients.begin(),clients.end(),[&](const Client& c){
        return c.pane==pane;
    });
    if (client==clients.end()) client=clients.emplace(clients.end(),Client{pane,window,side});
    client->request=std::move(next);
    client->pending=true;
    if (start) {
        std::thread(&FastSearch::run,shared_from_this(),rebuild).detach();
        return;
    }
    rebuildRequested|=rebuild;
    SetEvent(wake);
}

void FastSearch::detach(const Pane* pane) {
    std::lock_guard guard(lock);
    std::erase_if(clients,[&](const Client& c){return c.pane==pane;});
    if (!clients.empty()) return;
    stopping=true;
    SetEvent(wake);
}

static void collectFolderTotals(const Catalog& index,const SearchRequest& request,Batch& batch) {
    if (!index.exclusions.empty() || index.mft || index.skipped || !index.issue.empty() || request.scan->sizeCache.empty()) return;
    const auto start=index.root.native().size()+(index.root.has_filename()?1:0);
    std::unordered_map<std::wstring_view,Bytes> totals;
    size_t checked=0;
    for (const auto& folder:index.folders) {
        if (folder.path==index.root || (folder.hidden&~request.hidden)) continue;
        const std::wstring_view path=folder.path.native();
        Bytes bytes=0;
        for (const auto& item:folder.items) {
            if ((++checked&2047)==0 && request.scan->stopSearch) return;
            if (visibilityOf(item.attributes)&~request.hidden) continue;
            constexpr DWORD skip=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|
                                 FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;
            if (item.size==ULLONG_MAX || (item.attributes&skip)) {
                bytes=ULLONG_MAX;
                break;
            }
            if (!(item.attributes&FILE_ATTRIBUTE_DIRECTORY)) bytes+=item.size;
        }
        for (auto pos=start;;++pos) {
            pos=path.find(L'\\',pos);
            const auto child=path.substr(0,pos);
            const bool top=child.find(L'\\',start)==wstring::npos;
            if (totals.size()<(top?8192u:4096u) || totals.contains(child)) {
                auto& sum=totals[child];
                if (bytes==ULLONG_MAX) sum=ULLONG_MAX;
                if (sum!=ULLONG_MAX) sum+=bytes;
            }
            if (pos==wstring::npos || (totals.size()>=4096 && !totals.contains(child))) break;
        }
    }
    batch.includeHidden=request.hidden;
    const auto data=request.scan->sizeCache.parent_path();
    for (const auto& [path,bytes]:totals) {
        if (bytes==ULLONG_MAX || under(data,Path(path)) || under(Path(path),data)) continue;
        batch.folderTotals.emplace_back(Path(path),bytes);
    }
}

void FastSearch::run(bool rebuild) {
    vector<Path> rules;
    std::wistringstream input(exclusions);
    for (wstring item;std::getline(input,item,L';');) {
        const auto begin=item.find_first_not_of(L" \t");
        if (begin==item.npos) continue;
        auto path=Path(item.substr(begin,item.find_last_not_of(L" \t")-begin+1)).lexically_normal();
        if (!path.has_filename() && path.has_relative_path()) path=path.parent_path();
        rules.push_back(std::move(path));
    }
    std::error_code error;
    std::filesystem::create_directories(cache,error);
    vector<Catalog> catalogs;
    vector<std::unique_ptr<Watch>> watches(roots.size());
    ULONGLONG retryAt=0;
    vector<ChangedPaths> changes(roots.size());
    vector<std::pair<Path,Path>> renamed(roots.size());
    vector<bool> overflow(roots.size()),dirty(roots.size());
    wstring stage;
    size_t partial=0;
    bool writable=!error;
    bool cached=false, incremental=false;
    auto lastResults=GetTickCount64();
    auto lastPulse=GetTickCount64();
    vector<Client> targets;
    NarrowSearch previous;
    const auto deliver=[&](const Client& client,bool results,const Catalog* completed,unsigned& collected,bool paging) {
        const auto& current=client.request;
        if (current.scan->stopSearch) return;
        Batch batch;
        if (results) {
            lastResults=GetTickCount64();
            auto& scan=*current.scan;
            const auto requested=scan.requestedLimit.load();
            const bool more=requested>scan.resultLimit;
            if (more) {
                scan.resultLimit=requested;
                scan.lookahead=std::min(requested,8*searchPage);
            }
            // Only an idle worker can reuse positions. Index updates publish a fresh search.
            batch=paging && more && scan.matches ? scan.matches->page(current,stopping)
                : findNames(catalogs,current,stopping,client.pending?&client:nullptr,paging?&previous:nullptr);
            if (!batch.finished) return;
        }
        size_t total=0,skipped=0;
        bool mft=false;
        for (const auto& index:catalogs) {
            total+=index.count;
            skipped+=index.skipped;
            mft|=index.mft;
        }
        if (!batch.status.empty()) batch.status+=L"    ";
        batch.status+=stage.empty() ? tr(Text::Indexed)+to_wstring(total)+tr(Text::Items) : stage+L"  "+to_wstring(partial)+tr(Text::Items);
        if (stage.empty() && cached) batch.status+=incremental?tr(Text::Synced):tr(Text::CacheLoaded);
        if (mft) batch.status+=L"    NTFS";
        if (skipped) batch.status+=tr(Text::Skip)+to_wstring(skipped)+tr(Text::Directories);
        for (const auto& index:catalogs) {
            if (index.issue.empty()) continue;
            batch.status+=L"    "+index.root.wstring()+L" "+index.issue;
            if (catalogs.size()==1) batch.hint=index.issue;
        }
        if (!writable) batch.status+=tr(Text::MemoryOnly);
        if (results && !stage.empty() && !total && batch.items.empty()) batch.hint=tr(Text::IndexBuilding);
        if (completed && !current.scan->sizeCache.empty() && !(collected&(1u<<current.hidden))) {
            collectFolderTotals(*completed,current,batch);
            if (!current.scan->stopSearch) collected|=1u<<current.hidden;
        }
        current.scan->send(client.window,client.side,std::move(batch));
    };
    enum class Audience { All, Pending, IdleRequests };
    const auto publish=[&](bool results,const Catalog* completed=nullptr,Audience audience=Audience::All) {
        if (audience!=Audience::IdleRequests) previous={};
        const bool pendingOnly=audience!=Audience::All;
        {
            std::lock_guard guard(lock);
            if (pendingOnly && rebuildRequested) return;
            for (auto& client:clients) {
                if (pendingOnly && !client.pending) continue;
                targets.push_back(client);
                if (results) client.pending=false;
            }
        }
        unsigned collected=0;
        for (const auto& client:targets) deliver(client,results,completed,collected,audience==Audience::IdleRequests);
        targets.clear();
    };
    const auto pulse=[&](size_t count) {
        if (stopping) return false;
        const auto now=GetTickCount64();
        if (now-lastPulse<40) return true;
        partial=count;
        if (WaitForSingleObject(wake,0)==WAIT_OBJECT_0) publish(true,nullptr,Audience::Pending);
        if (now-lastPulse>=220) {
            publish(now-lastResults>=800 && !stage.empty());
            lastPulse=now;
        }
        return !stopping;
    };
    const auto persist=[&](size_t i) {
        const auto& index=catalogs[i];
        if (cacheWriter && writable && !index.folders.empty() && !stopping)
            writable=save(cacheFile(cache,index.root,exclusions),index);
        dirty[i]=false;
    };
    const auto build=[&](size_t i,bool force) {
        BackgroundIndex priority;
        auto& index=catalogs[i];
        const auto& root=roots[i];
        if (GetFileAttributesW(root.c_str())==INVALID_FILE_ATTRIBUTES) {
            const auto reason=GetLastError();
            index=Catalog{root};
            index.issue=errorText(reason);
            return;
        }
        index.exclusions=rules;
        if (under(root,cache) || index.skips(root)) {
            index.issue=tr(Text::IndexExcluded);
            return;
        }
        wchar_t fs[32]{};
        DWORD serial=0;
        GetVolumeInformationW(root.root_path().c_str(),nullptr,0,&serial,nullptr,nullptr,fs,ARRAYSIZE(fs));
        HANDLE volume=INVALID_HANDLE_VALUE;
        if (root==root.root_path() && !_wcsicmp(fs,L"NTFS") && root.root_name().native().size()==2) {
            const auto device=L"\\\\.\\"+root.root_name().wstring();
            volume=CreateFileW(device.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
        }
        const auto close=[](void* handle){CloseHandle(handle);};
        std::unique_ptr<void,decltype(close)> owner(volume==INVALID_HANDLE_VALUE?nullptr:volume,close);
        const auto directory=!_wcsicmp(fs,L"NTFS") ?
            CreateFileW(root.root_path().c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr) : INVALID_HANDLE_VALUE;
        std::unique_ptr<void,decltype(close)> journal(directory==INVALID_HANDLE_VALUE?nullptr:directory,close);
        index.serial=serial;
        bool migrated=false;
        if (!force && serial && load(cacheFile(cache,root,exclusions),index,bool(owner),migrated)) {
            cached=true;
            stage=tr(Text::Checking);
            partial=index.count;
            publish(true);
            if (index.journal && !index.folders.empty()) {
                std::unordered_set<Bytes> modified;
                if (journalChanges(index.mft?volume:directory,index,modified,pulse)) {
                    incremental=true;
                    if (modified.empty()) {
                        if (migrated) persist(i);
                        return;
                    }
                    if (!walk(index,{{root}},cache,pulse,&modified)) return;
                    persist(i);
                    return;
                }
            }
        }
        Catalog fresh{root};
        fresh.exclusions=rules;
        fresh.serial=serial;
        stage=tr(Text::Indexing)+root.wstring();
        partial=0;
        publish(false);
        if (owner && enumerateMft(volume,fresh,cache,pulse)) {
            index=std::move(fresh);
            persist(i);
            return;
        }
        if (stopping) return;
        fresh=Catalog{root};
        fresh.exclusions=rules;
        fresh.serial=serial;
        if (journal) beginJournal(directory,fresh);
        if (index.folders.empty()) {
            index=std::move(fresh);
            if (!walk(index,{{root}},cache,pulse)) return;
            persist(i);
            return;
        }
        stage=tr(Text::Reconciling)+root.wstring();
        std::unordered_set<Bytes> changed;
        for (const auto& folder:index.folders) changed.insert(folder.id);
        index.mft=false;
        index.journal=fresh.journal;
        index.cursor=fresh.cursor;
        if (!walk(index,{{root}},cache,pulse,&changed)) return;
        persist(i);
    };

    std::unique_ptr<Watch> parent;
    const bool trackParent=roots.size()==1 && roots.front().has_relative_path() && !PathIsNetworkPathW(roots.front().c_str());
    const auto reconnect=[&](size_t i,bool force,bool retry) {
        if (trackParent) {
            parent=std::make_unique<Watch>();
            parent->filter=FILE_NOTIFY_CHANGE_DIR_NAME;
            parent->open(roots[i].parent_path(),false);
        }
        auto watch=std::make_unique<Watch>();
        watch->open(roots[i]);
        if (!watch->active) {
            retryAt=GetTickCount64()+5000;
            if (retry) return false;
        }
        watches[i]=std::move(watch);
        changes[i].clear();
        renamed[i]={};
        dirty[i]=overflow[i]=false;
        catalogs[i]=Catalog{roots[i]};
        build(i,force);
        if (!watches[i]->active && catalogs[i].issue.empty()) catalogs[i].issue=tr(Text::WatchError);
        return true;
    };
    for (size_t i=0;i<roots.size() && !stopping;++i) {
        catalogs.emplace_back(roots[i]);
        reconnect(i,rebuild,false);
        if (stopping) return;
        stage.clear();
        publish(true,&catalogs.back());
    }
    ULONGLONG applyAt=0,saveAt=0;
    while (!stopping) {
        {
            std::lock_guard guard(lock);
            rebuild=rebuildRequested;
            rebuildRequested=false;
        }
        if (rebuild) {
            cached=incremental=false;
            for (size_t i=0;i<roots.size() && !stopping;++i) {
                reconnect(i,true,false);
                stage.clear();
                if (!stopping) publish(true,&catalogs[i]);
            }
            continue;
        }
        vector<HANDLE> events{wake};
        vector<size_t> drives;
        for (size_t i=0;i<watches.size();++i) {
            if (!watches[i]->active) continue;
            events.push_back(watches[i]->operation.hEvent);
            drives.push_back(i);
        }
        const auto parentEvent=events.size();
        if (parent && parent->active) events.push_back(parent->operation.hEvent);
        const auto now=GetTickCount64();
        ULONGLONG due=retryAt;
        for (auto at:{applyAt,saveAt}) if (at && (!due || at<due)) due=at;
        const DWORD delay=due?DWORD(std::max(due,now)-now):INFINITE;
        const auto event=WaitForMultipleObjects(DWORD(events.size()),events.data(),FALSE,delay);
        if (stopping || event==WAIT_FAILED) return;
        if (event==WAIT_OBJECT_0) publish(true,nullptr,Audience::IdleRequests);
        if (event==parentEvent && event<events.size()) {
            ChangedPaths parentChanges;
            if (!parent->collect(roots.front().parent_path(),{},parentChanges) ||
                std::ranges::any_of(parentChanges,[&](const wstring& path){return !_wcsicmp(path.c_str(),roots.front().c_str());})) {
                overflow.front()=true;
                if (!applyAt) applyAt=GetTickCount64()+140;
            }
        }
        if (event>WAIT_OBJECT_0 && event<parentEvent) {
            const auto i=drives[event-1];
            if (!watches[i]->collect(roots[i],cache,changes[i],true,&renamed[i]) || !watches[i]->active || changes[i].size()>4096) overflow[i]=true;
            if (!applyAt && (overflow[i] || !changes[i].empty())) applyAt=GetTickCount64()+140;
        }
        if (applyAt && GetTickCount64()>=applyAt) {
            applyAt=0;
            for (size_t i=0;i<roots.size();++i) {
                if (roots.size()==1) {
                    std::lock_guard guard(lock);
                    for (const auto& client:clients) {
                        const auto& scan=client.request.scan;
                        if (!scan->sizeCache.empty()) scan->changed(client.window,client.side,changes[i],overflow[i]);
                    }
                }
                if (overflow[i]) {
                    reconnect(i,true,false);
                    stage.clear();
                }
                if (!changes[i].empty()) {
                    BackgroundIndex priority;
                    if (update(catalogs[i],changes[i],cache,pulse,renamed[i]) && !catalogs[i].journal) dirty[i]=true;
                    changes[i].clear();
                    renamed[i]={};
                }
            }
            if (stopping) return;
            publish(true);
            if (std::find(dirty.begin(),dirty.end(),true)!=dirty.end()) saveAt=GetTickCount64()+3000;
        }
        if (retryAt && GetTickCount64()>=retryAt) {
            retryAt=0;
            previous={};
            for (size_t i=0;i<roots.size() && !stopping;++i) {
                if (watches[i]->active || !reconnect(i,true,true)) continue;
                stage.clear();
                if (!stopping) publish(true,&catalogs[i]);
            }
        }
        if (saveAt && GetTickCount64()>=saveAt) {
            for (size_t i=0;i<roots.size();++i) if (dirty[i]) persist(i);
            saveAt=0;
        }
    }
}
