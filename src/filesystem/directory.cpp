#include "watch.h"
#include "operations/folder_sizes.h"
#include <unordered_set>

wstring errorText(DWORD code) {
    wchar_t text[1024]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   code, 0, text, ARRAYSIZE(text), nullptr);
    return *text ? wstring(text) : tr(Text::ErrorCode) + to_wstring(code);
}

wstring formatSize(Bytes bytes) {
    if (bytes < 1024) return to_wstring(bytes) + L" B";
    double size = static_cast<double>(bytes);
    int unit = 0;
    while (size >= 1024 && unit < 5) {
        size /= 1024;
        ++unit;
    }
    const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB", L"PB"};
    wchar_t buffer[64];
    swprintf_s(buffer, L"%.1f %s", size, units[unit]);
    return buffer;
}

wstring formatTime(FILETIME time) {
    FILETIME local{};
    SYSTEMTIME date{};
    FileTimeToLocalFileTime(&time, &local);
    FileTimeToSystemTime(&local, &date);
    wchar_t text[32];
    swprintf_s(text, L"%04d/%02d/%02d  %02d:%02d", date.wYear, date.wMonth, date.wDay, date.wHour, date.wMinute);
    return text;
}

wstring lower(wstring value) {
    CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    return value;
}

Path absolutePath(wstring text, const Path& base) {
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
        text = text.substr(1, text.size() - 2);
    const auto length = ExpandEnvironmentStringsW(text.c_str(), nullptr, 0);
    wstring expanded(length, 0);
    ExpandEnvironmentStringsW(text.c_str(), expanded.data(), length);
    expanded.resize(length - 1);
    if (expanded.size() == 2 && expanded.back() == ':') expanded += L"\\";
    const auto path = (base / expanded).lexically_normal();
    return path.has_filename() ? path : path.parent_path();
}

Path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR text = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &text))) return {};
    Path result(text);
    CoTaskMemFree(text);
    return result;
}

void Scan::cancel() {
    {
        std::lock_guard guard(lock);
        stopSearch=true;
        SetEvent(cancelled);
    }
    space.notify_one();
}

bool Scan::send(HWND window, int side, Batch batch) {
    std::unique_lock guard(lock);
    space.wait(guard, [&] { return pending.size() < 8 || WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0; });
    if (WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0) return false;
    pending.push_back(std::move(batch));
    if (pending.size() == 1) PostMessageW(window, DirectoryReady, side, 0);
    return true;
}

void Scan::changed(HWND window,int side,ChangedPaths paths,bool lost,const Path& root) {
    if (!lost && paths.empty()) return;
    std::lock_guard guard(lock);
    if (WaitForSingleObject(cancelled,0)==WAIT_OBJECT_0) return;
    const bool notified=overflow || !changes.empty();
    changes.merge(paths);
    const size_t limit=localSizes?2048:32;
    if (!lost && changes.size()>limit && !root.empty()) {
        ChangedPaths branches;
        const auto first=root.native().size()+(root.native().back()!=L'\\');
        for (const auto& path:changes) {
            branches.insert(path.substr(0,path.find(L'\\',first)));
            if (branches.size()>limit) break;
        }
        changes.swap(branches);
    }
    overflow|=lost || changes.size()>limit;
    if (overflow) changes.clear();
    if (!notified) PostMessageW(window,FolderChanged,side,0);
}

static Bytes ticks(FILETIME time) {
    return (Bytes(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

Bytes Scan::folderBytes(const Entry& entry) const {
    if (!useSizeTotals && sizeCache.empty()) return ULLONG_MAX;
    const auto total=folderSizes.get(entry.path(),hidden);
    return total.visibleIn(*this,entry)?total.bytes:ULLONG_MAX;
}

bool SearchPage::accepts(const Entry& entry) {
    const auto& criteria=scan.criteria;
    if (criteria.filters.empty() && criteria.filter.empty()) return true;
    if (!clock.dwHighDateTime) GetSystemTimeAsFileTime(&clock);
    if (filterMedia) {
        if (apartment==E_FAIL) apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        candidateMedia={};
        candidateMedia.read(entry.path(),entry.attributes);
    }
    const auto size=entry.directory() && criteria.filters.contains(3)?scan.folderBytes(entry):entry.size;
    if (!criteria.accepts(entry,ticks(clock),size,&candidateMedia)) return false;
    if (filterProperties) {
        if (apartment==E_FAIL) apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        if (!criteria.matchesProperties(entry)) return false;
    }
    if (filterMedia && filteredMedia.size()<scan.resultLimit+scan.lookahead && !batch.limited)
        filteredMedia.push_back(candidateMedia);
    return true;
}

bool networkSnapshot(const Path& root,unsigned hidden,DWORD error,Batch* listing) {
    struct Snapshot { Path path; unsigned hidden; vector<Entry> entries; };
    static std::mutex lock;
    static std::deque<Snapshot> recent;
    const bool interrupted=error==ERROR_BAD_NETPATH || error==ERROR_BAD_NET_NAME || error==ERROR_NETNAME_DELETED ||
        error==ERROR_NETWORK_UNREACHABLE || error==ERROR_SEM_TIMEOUT || error==ERROR_UNEXP_NET_ERR ||
        error==ERROR_CONNECTION_UNAVAIL || error==ERROR_HOST_UNREACHABLE || error==ERROR_NOT_CONNECTED;
    std::lock_guard guard(lock);
    if (error==ERROR_ACCESS_DENIED || error==ERROR_LOGON_FAILURE || error==ERROR_NETWORK_ACCESS_DENIED) {
        std::erase_if(recent,[&](const Snapshot& s){return !_wcsicmp(s.path.c_str(),root.c_str());});
        return false;
    }
    const auto found=std::ranges::find_if(recent,[&](const Snapshot& s){
        return s.hidden==hidden && s.path==root;
    });
    if (!listing) return interrupted && found!=recent.end();
    if (interrupted) {
        if (!listing->order.empty() || found==recent.end()) return false;
        listing->items=found->entries;
        listing->offline=true;
        listing->status=tr(Text::OfflineSnapshot);
        return true;
    }
    if (found!=recent.end()) recent.erase(found);
    if (error || listing->order.empty() || listing->order.size()>4096) return false;
    auto& snapshot=recent.emplace_front(root,hidden);
    snapshot.entries.reserve(listing->order.size());
    for (const auto row:listing->order) snapshot.entries.push_back(*row);
    if (recent.size()>8) recent.pop_back();
    return false;
}

bool matchesName(const wstring& name,const wstring& filter) {
    if (wcspbrk(filter.c_str(),L"*?")) return PathMatchSpecW(name.c_str(),filter.c_str());
    return StrStrIW(name.c_str(),filter.c_str())!=nullptr;
}

void readDirectory(HWND window, int side, std::shared_ptr<Scan> scan, Path root,
                   unsigned hidden, int column, bool descending, bool recursive, Query query, bool downloads) {
    std::shared_ptr<Watch> owner;
    {
        std::lock_guard guard(scan->lock);
        owner=std::move(scan->pendingWatch);
    }
    scan->network=PathIsUNCW(root.c_str()) || PathIsNetworkPathW(root.c_str());
    // NTFS can report last-write changes while a directory is being enumerated.
    // Only the current listing needs timestamps, not the recursive size cache.
    Watch timestamps;
    if (!recursive && !scan->network && !scan->sizeCache.empty()) {
        timestamps.filter=FILE_NOTIFY_CHANGE_LAST_WRITE;
        timestamps.open(root,false);
    }
    if (owner) owner->arm();
    if (!owner) {
        owner=std::make_shared<Watch>();
        if (timestamps.active) owner->filter&=~FILE_NOTIFY_CHANGE_LAST_WRITE;
        if (!recursive) owner->open(root,!scan->network && !scan->sizeCache.empty());
    }
    auto& watch=*owner;
    scan->watchingSizes=watch.active && watch.recursive;
    const bool local=!recursive && !scan->network && GetDriveTypeW(root.root_path().c_str())==DRIVE_FIXED;
    scan->localSizes=local && !scan->sizeCache.empty();
    std::unordered_set<wstring> extensions;
    for (auto& c : query.extensions)
        if (wcschr(L",;，；|", c)) c = L' ';
    std::wistringstream parts(lower(query.extensions));
    for (wstring part; parts >> part;) {
        if (part.starts_with(L"*.")) part.erase(0, 1);
        extensions.insert(part.starts_with(L".") ? part : L"." + part);
    }
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const auto earliest = query.days ? ticks(now) - 864000000000ULL * query.days : 0;
    vector<Path> directories{root};
    Batch batch,final;
    auto& rows=final.order;
    size_t scanned = 0;
    unsigned skipped = 0;
    size_t limit = 100;
    auto nextProgress=GetTickCount64()+200;
    batch.items.reserve(limit);
    const auto flush = [&] {
        batch.scanned = scanned;
        batch.skipped = skipped;
        for (auto& entry : batch.items) rows.push_back(&entry);
        if (!scan->send(window, side, std::move(batch))) return false;
        batch = {};
        limit = !recursive && scanned>=8192?2048:512;
        batch.items.reserve(limit);
        return true;
    };
    SearchPage page{final,*scan,column,descending};
    const auto capacity=scan->resultLimit+scan->lookahead;
    while (!directories.empty() && !scan->stopSearch) {
        const auto folder = std::make_shared<const Path>(std::move(directories.back()));
        directories.pop_back();
        if (local && !page.filterProperties) {
            const auto file=CreateFileW(root.c_str(),FILE_LIST_DIRECTORY,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            if (file!=INVALID_HANDLE_VALUE) {
                const std::unique_ptr<void,decltype(&CloseHandle)> handle(file,CloseHandle);
                constexpr DWORD capacityBytes=65536;
                const auto buffer=std::make_unique_for_overwrite<BYTE[]>(capacityBytes);
                bool started=false;
                while (GetFileInformationByHandleEx(file,FileFullDirectoryInfo,buffer.get(),capacityBytes)) {
                    started=true;
                    DWORD offset=0;
                    for (;;) {
                        const auto record=reinterpret_cast<const FILE_FULL_DIR_INFO*>(buffer.get()+offset);
                        const std::wstring_view name(record->FileName,record->FileNameLength/sizeof(wchar_t));
                        const auto flags=record->FileAttributes;
                        if (name!=L"." && name!=L".." && !(visibilityOf(flags)&~hidden)) {
                            ++scanned;
                            const auto time=[](LARGE_INTEGER n){return FILETIME{n.LowPart,DWORD(n.HighPart)};};
                            auto& entry=batch.items.emplace_back(wstring(name),folder,time(record->LastWriteTime),
                                Bytes(record->EndOfFile.QuadPart),flags,time(record->CreationTime));
                            if (column==3 && entry.directory()) entry.size=scan->folderBytes(entry);
                            if (batch.items.size()==limit && !flush()) return;
                        }
                        if (!record->NextEntryOffset) break;
                        offset+=record->NextEntryOffset;
                    }
                    if (scan->stopSearch) return;
                }
                const auto code=GetLastError();
                if (code==ERROR_NO_MORE_FILES) continue;
                if (started) {
                    batch.error=code;
                    break;
                }
            }
        }
        WIN32_FIND_DATAW data;
        const HANDLE find = FindFirstFileExW((*folder / L"*").c_str(), FindExInfoBasic, &data,
                                            FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (find == INVALID_HANDLE_VALUE) {
            const auto code = GetLastError();
            if (code == ERROR_FILE_NOT_FOUND) continue;
            if (*folder == root) {
                batch.error = code;
                break;
            }
            ++skipped;
            continue;
        }
        const auto closeFind = [](void* handle) { FindClose(handle); };
        std::unique_ptr<void, decltype(closeFind)> enumeration(find, closeFind);
        do {
            if (scan->stopSearch) break;
            if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..")) continue;
            if (visibilityOf(data.dwFileAttributes)&~hidden) continue;
            ++scanned;
            if (recursive && (scanned%2048==0 || (!query.content.empty() && GetTickCount64()>=nextProgress))) {
                if (!flush()) return;
                nextProgress=GetTickCount64()+200;
            }
            Entry entry{data.cFileName, folder, data.ftLastWriteTime,
                        (Bytes(data.nFileSizeHigh) << 32) | data.nFileSizeLow, data.dwFileAttributes,data.ftCreationTime};
            if (!recursive && page.filterProperties) {
                if (page.apartment==E_FAIL) page.apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
                if (!scan->criteria.matchesProperties(entry)) continue;
            }
            if (column==3 && !recursive && entry.directory()) entry.size=scan->folderBytes(entry);
            if (recursive) {
                if (entry.directory() && !(entry.attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    directories.push_back(entry.path());
                if (query.flat && entry.directory()) continue;
                if (!query.name.empty() && !matchesName(entry.name,query.name)) continue;
                if (scan->contentFilter && !scan->contentFilter(entry)) continue;
                if (!extensions.empty() && (entry.directory() || !extensions.contains(lower(entry.extension())))) continue;
                if (entry.size < query.minimum || (query.maximum && entry.size > query.maximum)) continue;
                if (ticks(entry.modified) < earliest) continue;
                if (!query.content.empty() && !containsText(entry,query.content,*scan,skipped)) continue;
                if (!page.accepts(entry)) {
                    if (!query.content.empty()) {
                        std::lock_guard guard(scan->lock);
                        scan->excerpts.erase(entry.path());
                    }
                    continue;
                }
                if (rows.size()+batch.items.size()==capacity) {
                    if (!batch.items.empty() && !flush()) return;
                    page.consider(entry);
                    continue;
                }
            }
            batch.items.push_back(std::move(entry));
            if (batch.items.size() == limit && !flush()) return;
        } while (FindNextFileW(find, &data));
        const auto code = GetLastError();
        if (!scan->stopSearch && code != ERROR_NO_MORE_FILES) {
            if (*folder == root) batch.error = code;
            if (*folder != root) ++skipped;
        }
    }
    const DWORD error = batch.error;
    if (!batch.items.empty() && !flush()) return;
    if (scan->network && !recursive && !scan->stopSearch)
        networkSnapshot(root,hidden,error,page.filterProperties?nullptr:&final);
    if (final.offline) {
        for (const auto& entry:final.items) rows.push_back(&entry);
        if (!sortRows(rows,column,descending,scan->cancelled,downloads && column==1,&final.media)) return;
    }
    if (!final.offline && !page.finish(downloads && !recursive && column==1)) return;
    final.finished = true;
    final.scanned = scanned;
    final.skipped = skipped;
    final.error = error;
    final.stopped = scan->stopSearch;
    if (!scan->send(window,side,std::move(final)) || recursive) return;
    if (scan->network && error!=ERROR_ACCESS_DENIED && error!=ERROR_NETWORK_ACCESS_DENIED && error!=ERROR_LOGON_FAILURE && (!watch.active || error)) {
        WIN32_FILE_ATTRIBUTE_DATA previous{};
        const bool accessible=!error && GetFileAttributesExW(root.c_str(),GetFileExInfoStandard,&previous);
        DWORD delay=accessible?15000:3000;
        while (WaitForSingleObject(scan->cancelled,delay)==WAIT_TIMEOUT) {
            WIN32_FILE_ATTRIBUTE_DATA current{};
            const bool online=GetFileAttributesExW(root.c_str(),GetFileExInfoStandard,&current)!=FALSE;
            Watch probe;
            if (error && !online) probe.open(root,false);
            if (WaitForSingleObject(scan->cancelled,0)!=WAIT_TIMEOUT) return;
            if (probe.active || online!=accessible || (online && CompareFileTime(&previous.ftLastWriteTime,&current.ftLastWriteTime))) {
                scan->changed(window,side,{},true);
                PostMessageW(window,DirectoryChanged,side,0);
                return;
            }
            delay=std::min<DWORD>(30000,delay*2);
        }
        return;
    }
    if (!watch.active) return;
    // A few hundred updates are cheap compared with listing and sorting a large folder again.
    const auto patchLimit=std::clamp<size_t>(scanned/16,64,2048);
    const auto storageLimit=std::clamp<size_t>(scanned/2,1024,16384);
    size_t patched=0;
    const HANDLE events[]{scan->cancelled,watch.operation.hEvent,timestamps.operation.hEvent};
    for (;;) {
        const auto event=WaitForMultipleObjects(timestamps.active?3:2,events,FALSE,INFINITE);
        if (event!=WAIT_OBJECT_0+1 && event!=WAIT_OBJECT_0+2) return;
        ChangedPaths paths;
        const bool written=event==WAIT_OBJECT_0+2;
        bool timestampsOk=true;
        if (written) {
            timestampsOk=timestamps.collect(root,scan->sizeCache,paths);
            if (timestampsOk && paths.empty() && timestamps.active) continue;
            std::erase_if(paths,[](const auto& path) {
                const auto flags=GetFileAttributesW(path.c_str());
                return flags!=INVALID_FILE_ATTRIBUTES && (flags&FILE_ATTRIBUTE_DIRECTORY);
            });
            // Drain any size changes that raced with the timestamp notification.
            CancelIoEx(watch.directory,&watch.operation);
            WaitForSingleObject(watch.operation.hEvent,INFINITE);
        }
        bool collected=watch.collect(root,scan->sizeCache,paths,false);
        const bool direct=written || std::any_of(paths.begin(),paths.end(),[&](const auto& path) {
            return Path(path).parent_path()==root;
        });
        if (collected && direct && local && timestampsOk && !error && !page.filterProperties && !scan->mediaFilter &&
            column<7 && column!=3 && !paths.empty() && paths.size()<=patchLimit && patched+paths.size()<=storageLimit) {
            watch.arm();
            if (WaitForSingleObject(scan->cancelled,65)!=WAIT_TIMEOUT) return;
            if (watch.active && WaitForSingleObject(watch.operation.hEvent,0)==WAIT_OBJECT_0)
                collected=watch.collect(root,scan->sizeCache,paths);
            Batch update;
            const auto folder=std::make_shared<const Path>(root);
            bool complete=collected && watch.active && paths.size()<=patchLimit;
            for (const auto& path:paths) {
                if (!complete) break;
                if (scan->stopSearch) return;
                const auto name=Path(path).filename().native();
                if (Path(path).parent_path()!=root) continue;
                if (name.find_first_of(L"~*?")!=wstring::npos) {
                    complete=false;
                    break;
                }
                update.replaced.insert(name);
                WIN32_FIND_DATAW item;
                const auto found=FindFirstFileExW(path.c_str(),FindExInfoBasic,&item,FindExSearchNameMatch,nullptr,0);
                if (found==INVALID_HANDLE_VALUE) {
                    if (GetLastError()==ERROR_FILE_NOT_FOUND) continue;
                    complete=false;
                    break;
                }
                FindClose(found);
                if (name!=item.cFileName || (visibilityOf(item.dwFileAttributes)&~hidden)) continue;
                update.items.emplace_back(name,folder,item.ftLastWriteTime,
                    (Bytes(item.nFileSizeHigh)<<32)|item.nFileSizeLow,item.dwFileAttributes,item.ftCreationTime);
            }
            if (complete && !update.replaced.empty()) {
                patched+=paths.size();
                scan->changed(window,side,std::move(paths),false,root);
                if (!scan->send(window,side,std::move(update))) return;
                continue;
            }
        }
        if (collected && !direct) watch.arm();
        const bool overflow=!collected || (!direct && !watch.active);
        if (overflow && scan->network && WaitForSingleObject(scan->cancelled,2000)!=WAIT_TIMEOUT) return;
        scan->changed(window,side,std::move(paths),overflow,root);
        if (direct || overflow) {
            if (!overflow && !watch.active && scan->watchingSizes) {
                // Windows buffers changes on the handle. Issue the next read on the new thread.
                std::lock_guard guard(scan->lock);
                scan->pendingWatch=std::move(owner);
            }
            PostMessageW(window,DirectoryChanged,side,0);
            return;
        }
    }
}

struct RowLess {
    int column;
    bool descending,mixFolders;
    const MediaValues* media;

    bool operator()(const Entry* a,const Entry* b) const {
        if (!mixFolders && a->directory() != b->directory()) return a->directory();
        int result = 0;
        if (column == 1) result = CompareFileTime(&a->modified, &b->modified);
        if (column == 2) result = _wcsicmp(a->extension(), b->extension());
        if (column==3 && a->directory() && (a->size==ULLONG_MAX || b->size==ULLONG_MAX) && a->size!=b->size)
            return b->size==ULLONG_MAX;
        if (column == 3) result = (a->size > b->size) - (a->size < b->size);
        if (column == 4) result = StrCmpLogicalW(a->folder->c_str(), b->folder->c_str());
        if (column==5) result=CompareFileTime(&a->created,&b->created);
        if (column==6 && a->attributes!=b->attributes)
            result=attributeText(a->attributes).compare(attributeText(b->attributes));
        if (column>=9) {
            const auto left=media->find(a),right=media->find(b);
            const bool knownLeft=left!=media->end() && !left->second.text.empty();
            const bool knownRight=right!=media->end() && !right->second.text.empty();
            if (knownLeft!=knownRight) return knownLeft;
            if (knownLeft) {
                const auto& x=left->second;
                const auto& y=right->second;
                const bool numeric=column==9 || column==12 || column==15 || column==17;
                result=numeric?(x.number>y.number)-(x.number<y.number):StrCmpLogicalW(x.text.c_str(),y.text.c_str());
            }
        }
        if (column==7 || column==8) {
            const auto value=[&](const Entry* entry)->Bytes {
                const auto found=media->find(entry);
                if (found==media->end()) return 0;
                const auto& info=found->second;
                return column==7?(Bytes(info.width)<<32)|info.height:info.duration;
            };
            const auto left=value(a),right=value(b);
            if ((left==0)!=(right==0)) return left!=0;
            result=(left>right)-(left<right);
        }
        if (!result) result = StrCmpLogicalW(a->name.c_str(), b->name.c_str());
        if (!result && a->folder!=b->folder) result=_wcsicmp(a->folder->c_str(),b->folder->c_str());
        return descending ? result > 0 : result < 0;
    }
};

void SearchPage::noteType(std::wstring_view name) {
    if (name.size()<2 || batch.otherTypes.size()>=2048) return;
    auto& recent=recentTypes[(name.back()*7+name[name.size()-2])%recentTypes.size()];
    if (recent && name.ends_with(*recent)) return;
    const auto dot=name.rfind(L'.');
    if (dot!=wstring::npos) recent=&*batch.otherTypes.emplace(name.substr(dot)).first;
}

bool Batch::owns(const Entry* item) const {
    const std::less<const Entry*> before;
    return !items.empty() && !before(item,items.data()) && before(item,items.data()+items.size());
}

void SearchPage::prepare() {
    if (batch.order.empty()) {
        batch.order.reserve(batch.items.size());
        for (const auto& item:batch.items) batch.order.push_back(&item);
    }
    if (column<7 && !scan.mediaFilter && !filterMedia) return;
    if (apartment==E_FAIL) apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    for (size_t i=0;i<batch.order.size() && !scan.stopSearch;++i)
        batch.loadColumn(batch.order[i],column,scan.mediaFilter,filterMedia?&filteredMedia[i]:nullptr);
    vector<MediaInfo>().swap(filteredMedia);
}

void SearchPage::retain(Entry& entry,const Entry* original) {
    auto& rest=batch.remainder;
    if (!rest) return;
    if (rest->items.size()==8*searchPage) {
        rest.reset();
        return;
    }
    auto& saved=rest->items.emplace_back(std::move(entry));
    if (!batch.media.empty()) batch.relocateColumn(original,&saved,rest->media);
}

void SearchPage::consider(Entry& entry) {
    auto& heap=batch.order;
    const RowLess compare{column,descending,false,&batch.media};
    if (!batch.limited) {
        batch.limited=true;
        prepare();
        std::make_heap(heap.begin(),heap.end(),compare);
        if (cacheEntries) {
            batch.remainder=std::make_shared<Batch>();
            // Metadata keys point into the buffer. Plain rows can grow on demand.
            if (column>=7 || filterMedia) batch.remainder->items.reserve(8*searchPage);
        }
    }
    const bool hasValues=column>=7 || filterMedia;
    if (hasValues && !scan.stopSearch)
        batch.loadColumn(&entry,column,scan.mediaFilter,filterMedia?&candidateMedia:nullptr);
    const bool replace=compare(&entry,heap.front());
    const auto& excluded=replace?*heap.front():entry;
    if (!excluded.directory()) noteType(excluded.name);
    if (!scan.excerpts.empty() && (!batch.remainder || batch.remainder->items.size()==8*searchPage)) {
        std::lock_guard guard(scan.lock);
        if (batch.remainder)
            for (const auto& item:batch.remainder->items) scan.excerpts.erase(item.path());
        scan.excerpts.erase(excluded.path());
    }
    if (!replace) {
        retain(entry,&entry);
        if (hasValues) batch.media.erase(&entry);
        return;
    }
    std::pop_heap(heap.begin(),heap.end(),compare);
    const auto displaced=heap.back();
    // Streamed rows are still on screen. Only replacements need private slots.
    if (!batch.owns(displaced)) {
        if (batch.items.empty()) batch.items.reserve(heap.size());
        heap.back()=&batch.items.emplace_back();
        if (batch.remainder) batch.items.back()=*displaced;
    }
    auto& slot=batch.items[heap.back()-batch.items.data()];
    std::swap(slot,entry);
    retain(entry,displaced);
    if (hasValues) {
        batch.media.erase(displaced);
        batch.relocateColumn(&entry,&slot,batch.media);
    }
    std::push_heap(heap.begin(),heap.end(),compare);
}

void Batch::relocateColumn(const Entry* from,const Entry* to,MediaValues& destination) {
    auto value=media.extract(from);
    if (!value) return;
    value.key()=to;
    destination.insert(std::move(value));
}

void Batch::loadColumn(const Entry* item,int column,bool withMedia,const MediaInfo* cached) {
    if (item->directory() && column!=16 && column!=18) return;
    ColumnValue value;
    if (cached) static_cast<MediaInfo&>(value)=*cached;
    if (!cached || column>=9) value.load(*item,column,!cached && withMedia);
    if (value.width || value.duration || !value.text.empty()) media.emplace(item,std::move(value));
}

bool SearchPage::finish(bool mixFolders) {
    if (!batch.limited) prepare();
    if (SUCCEEDED(apartment)) {
        CoUninitialize();
        apartment=E_FAIL;
    }
    return sortRows(batch.order,column,descending,scan.cancelled,mixFolders,&batch.media);
}

void mergeChanges(vector<const Entry*>& rows,Batch& changes,int column,bool descending,bool mixed) {
    const RowLess compare{column,descending,mixed,nullptr};
    std::erase_if(rows,[&](const Entry* row){return changes.replaced.contains(row->name);});
    const auto split=rows.size();
    for (auto& item:changes.items) rows.push_back(&item);
    std::sort(rows.begin()+split,rows.end(),compare);
    std::inplace_merge(rows.begin(),rows.begin()+split,rows.end(),compare);
}

bool sortRows(vector<const Entry*>& rows,int column,bool descending,HANDLE cancelled,bool mixFolders,const MediaValues* media) {
    const RowLess compare{column,descending,mixFolders,media};
    constexpr size_t chunk = 8192;
    for (size_t begin = 0; begin < rows.size(); begin += chunk) {
        if (WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0) return false;
        const auto first=rows.begin()+begin;
        const auto last=rows.begin()+std::min(begin+chunk,rows.size());
        if (std::is_sorted(first,last,compare)) continue;
        if (!column && last-first>=512) {
            struct Key { const Entry* row; size_t offset; };
            vector<Key> keys;
            vector<BYTE> data;
            keys.reserve(last-first);
            data.reserve((last-first)*48);
            for (auto it=first;it!=last;++it) {
                const auto offset=data.size();
                data.resize(offset+128);
                const auto size=LCMapStringEx(LOCALE_NAME_USER_DEFAULT,LCMAP_SORTKEY|SORT_DIGITSASNUMBERS|NORM_IGNORECASE,
                    (*it)->name.c_str(),-1,reinterpret_cast<LPWSTR>(data.data()+offset),128,nullptr,nullptr,0);
                if (!size) break;
                data.resize(offset+size);
                keys.push_back({*it,offset});
            }
            if (keys.size()==size_t(last-first)) {
                std::sort(keys.begin(),keys.end(),[&](Key a,Key b) {
                    if (!mixFolders && a.row->directory()!=b.row->directory()) return a.row->directory();
                    const auto left=reinterpret_cast<const char*>(data.data()+a.offset);
                    const auto right=reinterpret_cast<const char*>(data.data()+b.offset);
                    const int value=strcmp(left,right);
                    if (!value) return compare(a.row,b.row);
                    return descending?value>0:value<0;
                });
                std::transform(keys.begin(),keys.end(),first,[](Key key){return key.row;});
                if (std::is_sorted(first,last,compare)) continue;
            }
        }
        std::sort(first,last,compare);
    }
    for (size_t width = chunk; width < rows.size(); width *= 2) {
        for (size_t begin = 0; begin + width < rows.size(); begin += 2 * width) {
            if (WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0) return false;
            if (!compare(rows[begin+width],rows[begin+width-1])) continue;
            std::inplace_merge(rows.begin() + begin, rows.begin() + begin + width,
                               rows.begin() + std::min(begin + 2 * width, rows.size()), compare);
        }
    }
    return true;
}
