#include "index.h"
#include <fstream>
#include <unordered_map>

namespace {
struct FileHeader {
    uint32_t version=0x4d464d04;
    DWORD serial;
    Bytes journal;
    LONGLONG cursor;
    uint32_t folders, skipped, rootLength, mft;
};

struct GroupHeader {
    Bytes id;
    uint32_t length, items, characters, hidden;
};

Path cacheFile(const Path& cache,const Path& root) {
    Bytes hash=14695981039346656037ULL;
    for (auto c:lower(root.wstring())) hash=(hash^c)*1099511628211ULL;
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

bool under(const Path& path,const Path& directory) {
    const auto& base=directory.native();
    const auto& value=path.native();
    return value.size()>=base.size() && !_wcsnicmp(base.c_str(),value.c_str(),base.size()) &&
           (value.size()==base.size() || base.back()==L'\\' || value[base.size()]==L'\\');
}

bool load(const Path& file,Catalog& index,bool volumeAccess) {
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
    if (!read(&header,1) || header.version!=FileHeader{}.version || header.serial!=index.serial ||
        (header.mft && !volumeAccess) || header.rootLength!=index.root.native().size() ||
        !header.folders || header.folders>left/sizeof(GroupHeader)) return false;
    wstring root(header.rootLength,0);
    if (!read(root.data(),root.size()) || _wcsicmp(root.c_str(),index.root.c_str())) return false;
    vector<FolderIndex> folders;
    size_t count=0;
    for (uint32_t i=0;i<header.folders;++i) {
        GroupHeader group;
        if (!read(&group,1) || group.length>32767 ||
            group.items*sizeof(IndexedName)+group.characters*2ULL>Bytes(left)) return false;
        wstring directory(group.length,0);
        if (!read(directory.data(),group.length) || directory.find(L'\0')!=wstring::npos) return false;
        FolderIndex folder{directory,group.id,bool(group.hidden)};
        if (!under(folder.path,index.root) || folder.path.lexically_normal()!=folder.path) return false;
        folder.items.resize(group.items);
        folder.names.resize(group.characters);
        if (!read(folder.items.data(),group.items) || !read(folder.names.data(),group.characters)) return false;
        for (const auto& item:folder.items) {
            if (!item.length || item.length>255 || Bytes(item.offset)+item.length>group.characters) return false;
            const auto name=folder.name(item);
            if (name==L"." || name==L".." || name.find_first_of(L"\\/:",0,4)!=name.npos) return false;
        }
        count+=folder.items.size();
        folders.push_back(std::move(folder));
    }
    if (left!=0) return false;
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
    while (!pending.empty()) {
        auto folder=std::move(pending.back());
        pending.pop_back();
        if (!pulse(index.count)) return false;
        if (under(folder.path,excluded)) continue;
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
                                           existing.hidden || bool(item.attributes&FILE_ATTRIBUTE_HIDDEN)});
                    }
                    continue;
                }
            }
        }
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
                if ((data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && !(data.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) {
                    const auto path=folder.path/data.cFileName;
                    if (under(path,excluded)) continue;
                    pending.push_back({path,0,folder.hidden || bool(data.dwFileAttributes&FILE_ATTRIBUTE_HIDDEN)});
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

bool update(Catalog& index,const ChangedPaths& paths,const Path& excluded,const Pulse& pulse) {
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
            next.items.push_back(item);
            next.items.back().offset=offset;
        }
        for (const auto& [key,path]:files) {
            WIN32_FIND_DATAW data;
            const auto find=FindFirstFileExW(path.c_str(),FindExInfoBasic,&data,FindExSearchNameMatch,nullptr,0);
            if (find==INVALID_HANDLE_VALUE) continue;
            FindClose(find);
            addItem(next,data);
            if ((data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && !(data.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                pending.push_back({folder.path/data.cFileName,0,folder.hidden || bool(data.dwFileAttributes&FILE_ATTRIBUTE_HIDDEN)});
        }
        index.count=index.count-folder.items.size()+next.items.size();
        folder=std::move(next);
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

struct Watch {
    HANDLE directory=INVALID_HANDLE_VALUE;
    OVERLAPPED operation{};
    alignas(DWORD) BYTE buffer[65536];
    bool active=false;

    ~Watch() {
        if (directory==INVALID_HANDLE_VALUE) return;
        if (active) {
            CancelIoEx(directory,&operation);
            DWORD bytes;
            GetOverlappedResult(directory,&operation,&bytes,TRUE);
        }
        CloseHandle(directory);
        CloseHandle(operation.hEvent);
    }
    void arm() {
        ResetEvent(operation.hEvent);
        active=ReadDirectoryChangesW(directory,buffer,sizeof(buffer),TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_DIR_NAME|FILE_NOTIFY_CHANGE_SIZE|
            FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_ATTRIBUTES,nullptr,&operation,nullptr);
    }
    void open(const Path& path) {
        directory=CreateFileW(path.c_str(),FILE_LIST_DIRECTORY,FILE_SHARE_WRITE|FILE_SHARE_READ|FILE_SHARE_DELETE,
                              nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OVERLAPPED,nullptr);
        if (directory==INVALID_HANDLE_VALUE) return;
        operation.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        arm();
    }
    bool collect(const Path& root,const Path& excluded,ChangedPaths& paths) {
        DWORD bytes;
        const bool ok=GetOverlappedResult(directory,&operation,&bytes,FALSE);
        active=false;
        if (!ok) return false;
        for (DWORD offset=0;offset<bytes;) {
            const auto change=reinterpret_cast<FILE_NOTIFY_INFORMATION*>(buffer+offset);
            const auto path=root/wstring(change->FileName,change->FileNameLength/sizeof(wchar_t));
            if (!under(path,excluded)) paths.insert(path.wstring());
            if (!change->NextEntryOffset) break;
            offset+=change->NextEntryOffset;
        }
        arm();
        return bytes!=0;
    }
};
}


void FastSearch::submit(SearchRequest next) {
    std::lock_guard guard(lock);
    request=std::move(next);
    SetEvent(wake);
}

void FastSearch::run(bool rebuild) {
    std::error_code error;
    std::filesystem::create_directories(cache,error);
    vector<Catalog> catalogs;
    vector<std::unique_ptr<Watch>> watches;
    vector<ChangedPaths> changes(roots.size());
    vector<bool> overflow(roots.size()),dirty(roots.size());
    wstring stage;
    size_t partial=0;
    bool writable=!error;
    bool cached=false, incremental=false;
    auto lastResults=GetTickCount64();
    auto lastPulse=GetTickCount64();
    const auto publish=[&](bool results) {
        SearchRequest current;
        {
            std::lock_guard guard(lock);
            current=request;
        }
        Batch batch;
        if (results) {
            lastResults=GetTickCount64();
            batch=findNames(catalogs,current,stopping);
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
        batch.status+=stage.empty() ? L"已索引 "+to_wstring(total)+L" 项" : stage+L"  "+to_wstring(partial)+L" 项";
        if (stage.empty() && cached) batch.status+=incremental?L"    USN 已同步":L"    已加载缓存";
        if (mft) batch.status+=L"    NTFS";
        if (skipped) batch.status+=L"    跳过 "+to_wstring(skipped)+L" 个目录";
        for (const auto& index:catalogs) {
            if (index.issue.empty()) continue;
            batch.status+=L"    "+index.root.wstring()+L" "+index.issue;
            if (catalogs.size()==1) batch.hint=index.issue;
        }
        if (!writable) batch.status+=L"    无法保存索引，仅在内存中使用";
        if (results && !stage.empty() && !total && batch.items.empty()) batch.hint=L"正在建立索引，可继续输入…";
        current.scan->send(window,side,std::move(batch));
    };
    const auto pulse=[&](size_t count) {
        if (stopping) return false;
        const auto now=GetTickCount64();
        if (now-lastPulse<40) return true;
        partial=count;
        if (WaitForSingleObject(wake,0)==WAIT_OBJECT_0) publish(true);
        if (now-lastPulse>=220) {
            publish(now-lastResults>=800 && !stage.empty());
            lastPulse=now;
        }
        return !stopping;
    };
    const auto persist=[&](size_t i) {
        const auto& index=catalogs[i];
        if (writable && !index.folders.empty() && !stopping)
            writable=save(cacheFile(cache,index.root),index);
        dirty[i]=false;
    };
    const auto build=[&](size_t i,bool force) {
        auto& index=catalogs[i];
        const auto& root=roots[i];
        if (GetFileAttributesW(root.c_str())==INVALID_FILE_ATTRIBUTES) {
            const auto reason=GetLastError();
            index=Catalog{root};
            index.issue=errorText(reason);
            return;
        }
        if (under(root,cache)) {
            index.issue=L"索引存储目录已排除";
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
        if (!force && serial && load(cacheFile(cache,root),index,bool(owner))) {
            cached=true;
            stage=L"正在核对索引";
            partial=index.count;
            publish(true);
            if (index.journal && !index.folders.empty()) {
                std::unordered_set<Bytes> modified;
                if (journalChanges(index.mft?volume:directory,index,modified,pulse)) {
                    incremental=true;
                    if (modified.empty()) return;
                    if (!walk(index,{{root}},cache,pulse,&modified)) return;
                    persist(i);
                    return;
                }
            }
        }
        Catalog fresh{root};
        fresh.serial=serial;
        stage=L"正在索引 "+root.wstring();
        partial=0;
        publish(false);
        if (owner && enumerateMft(volume,fresh,cache,pulse)) {
            index=std::move(fresh);
            persist(i);
            return;
        }
        if (stopping) return;
        fresh=Catalog{root};
        fresh.serial=serial;
        if (journal) beginJournal(directory,fresh);
        if (index.folders.empty()) {
            index=std::move(fresh);
            if (!walk(index,{{root}},cache,pulse)) return;
            persist(i);
            return;
        }
        stage=L"正在校准 "+root.wstring();
        std::unordered_set<Bytes> changed;
        for (const auto& folder:index.folders) changed.insert(folder.id);
        index.mft=false;
        index.journal=fresh.journal;
        index.cursor=fresh.cursor;
        if (!walk(index,{{root}},cache,pulse,&changed)) return;
        persist(i);
    };

    WaitForSingleObject(wake,0);
    for (size_t i=0;i<roots.size() && !stopping;++i) {
        auto& watch=watches.emplace_back(std::make_unique<Watch>());
        watch->open(roots[i]);
        catalogs.push_back({roots[i]});
        build(i,rebuild);
        if (!watch->active && catalogs.back().issue.empty()) catalogs.back().issue=L"无法监听，请用 F5 刷新";
        if (stopping) return;
        stage.clear();
        publish(true);
    }
    ULONGLONG applyAt=0,saveAt=0;
    while (!stopping) {
        vector<HANDLE> events{wake};
        vector<size_t> drives;
        for (size_t i=0;i<watches.size();++i) {
            if (!watches[i]->active) continue;
            events.push_back(watches[i]->operation.hEvent);
            drives.push_back(i);
        }
        const auto now=GetTickCount64();
        const auto due=applyAt && saveAt ? std::min(applyAt,saveAt) : std::max(applyAt,saveAt);
        const DWORD delay=due?DWORD(std::max(due,now)-now):INFINITE;
        const auto event=WaitForMultipleObjects(DWORD(events.size()),events.data(),FALSE,delay);
        if (stopping || event==WAIT_FAILED) return;
        if (event==WAIT_OBJECT_0) publish(true);
        if (event>WAIT_OBJECT_0 && event<events.size()) {
            const auto i=drives[event-1];
            if (!watches[i]->collect(roots[i],cache,changes[i]) || changes[i].size()>4096) overflow[i]=true;
            if (!applyAt && (overflow[i] || !changes[i].empty())) applyAt=GetTickCount64()+140;
        }
        if (applyAt && GetTickCount64()>=applyAt) {
            applyAt=0;
            for (size_t i=0;i<roots.size();++i) {
                if (overflow[i]) {
                    build(i,true);
                    overflow[i]=false;
                    stage.clear();
                }
                if (!changes[i].empty()) {
                    if (update(catalogs[i],changes[i],cache,pulse) && !catalogs[i].journal) dirty[i]=true;
                    changes[i].clear();
                }
            }
            if (stopping) return;
            publish(true);
            if (std::find(dirty.begin(),dirty.end(),true)!=dirty.end()) saveAt=GetTickCount64()+3000;
        }
        if (saveAt && GetTickCount64()>=saveAt) {
            for (size_t i=0;i<roots.size();++i) if (dirty[i]) persist(i);
            saveAt=0;
        }
    }
}
