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

void Scan::changed(HWND window,int side,ChangedPaths paths,bool lost) {
    if (!lost && paths.empty()) return;
    std::lock_guard guard(lock);
    if (WaitForSingleObject(cancelled,0)==WAIT_OBJECT_0) return;
    const bool notified=overflow || !changes.empty();
    changes.merge(paths);
    overflow|=lost || changes.size()>32;
    if (overflow) changes.clear();
    if (!notified) PostMessageW(window,FolderChanged,side,0);
}

static Bytes ticks(FILETIME time) {
    return (Bytes(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

void readDirectory(HWND window, int side, std::shared_ptr<Scan> scan, Path root,
                   unsigned hidden, int column, bool descending, bool recursive, Query query, bool downloads) {
    Watch watch;
    scan->network=PathIsNetworkPathW(root.c_str())!=FALSE;
    if (!recursive) watch.open(root,!scan->network && !scan->sizeCache.empty());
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
    Batch batch;
    vector<const Entry*> rows;
    size_t scanned = 0;
    unsigned skipped = 0;
    size_t limit = 100;
    batch.items.reserve(limit);
    const auto flush = [&] {
        batch.scanned = scanned;
        batch.skipped = skipped;
        for (auto& entry : batch.items) rows.push_back(&entry);
        if (!scan->send(window, side, std::move(batch))) return false;
        batch = {};
        limit = 512;
        batch.items.reserve(limit);
        return true;
    };
    bool limited = false;
    while (!directories.empty() && !limited && !scan->stopSearch) {
        const auto folder = std::make_shared<const Path>(std::move(directories.back()));
        directories.pop_back();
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
            if (WaitForSingleObject(scan->cancelled, 0) == WAIT_OBJECT_0) return;
            if (scan->stopSearch) break;
            if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..")) continue;
            if (visibilityOf(data.dwFileAttributes)&~hidden) continue;
            ++scanned;
            if (recursive && scanned % 2048 == 0 && !flush()) return;
            Entry entry{data.cFileName, folder, data.ftLastWriteTime,
                        (Bytes(data.nFileSizeHigh) << 32) | data.nFileSizeLow, data.dwFileAttributes,data.ftCreationTime};
            if (column==3 && !recursive && entry.directory() && !scan->sizeCache.empty()) {
                const auto total=folderSizes.get(entry.path(),hidden);
                entry.size=total.completeAt(scan->opened)?total.bytes:ULLONG_MAX;
            }
            if (recursive) {
                if (entry.directory() && !(entry.attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    directories.push_back(entry.path());
                if (!query.name.empty() && !StrStrIW(entry.name.c_str(), query.name.c_str())) continue;
                if (!extensions.empty() && (entry.directory() || !extensions.contains(lower(entry.extension())))) continue;
                if (entry.size < query.minimum || (query.maximum && entry.size > query.maximum)) continue;
                if (ticks(entry.modified) < earliest) continue;
            }
            batch.items.push_back(std::move(entry));
            if (recursive && rows.size() + batch.items.size() == 10000) {
                limited = true;
                break;
            }
            if (batch.items.size() == limit && !flush()) return;
        } while (FindNextFileW(find, &data));
        const auto code = GetLastError();
        if (!limited && !scan->stopSearch && code != ERROR_NO_MORE_FILES) {
            if (*folder == root) batch.error = code;
            if (*folder != root) ++skipped;
        }
    }
    const DWORD error = batch.error;
    if (!batch.items.empty() && !flush()) return;
    Batch final;
    final.order = std::move(rows);
    if (!sortBatch(final,*scan,column,descending,downloads && !recursive && column==1)) return;
    final.finished = true;
    final.scanned = scanned;
    final.skipped = skipped;
    final.error = error;
    final.limited = limited;
    final.stopped = scan->stopSearch;
    if (!scan->send(window,side,std::move(final)) || !watch.active) return;

    const HANDLE events[]{scan->cancelled,watch.operation.hEvent};
    while (WaitForMultipleObjects(2,events,FALSE,INFINITE)==WAIT_OBJECT_0+1) {
        ChangedPaths paths;
        const bool overflow=!watch.collect(root,scan->sizeCache,paths);
        if (!watch.active && scan->network && overflow) return;
        const bool direct=overflow || std::any_of(paths.begin(),paths.end(),[&](const auto& path) {
            return Path(path).parent_path()==root;
        });
        scan->changed(window,side,std::move(paths),overflow);
        if (direct) {
            PostMessageW(window,DirectoryChanged,side,0);
            return;
        }
    }
}

bool sortBatch(Batch& batch,const Scan& scan,int column,bool descending,bool mixFolders) {
    if (column>=7 || scan.mediaFilter) {
        const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        for (const auto item:batch.order) {
            if (scan.stopSearch) break;
            if (item->directory()) continue;
            MediaInfo info;
            info.read(item->path(),item->attributes);
            if (info.width || info.duration) batch.media.emplace(item,info);
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }
    return sortRows(batch.order,column,descending,scan.cancelled,mixFolders,&batch.media);
}

bool sortRows(vector<const Entry*>& rows,int column,bool descending,HANDLE cancelled,bool mixFolders,const MediaValues* media) {
    const auto compare = [column, descending, mixFolders,media](const Entry* a, const Entry* b) {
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
        if (column>=7) {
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
        return descending ? result > 0 : result < 0;
    };
    constexpr size_t chunk = 8192;
    for (size_t begin = 0; begin < rows.size(); begin += chunk) {
        if (WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0) return false;
        const auto first=rows.begin()+begin;
        const auto last=rows.begin()+std::min(begin+chunk,rows.size());
        if (!std::is_sorted(first,last,compare)) std::sort(first,last,compare);
    }
    for (size_t width = chunk; width < rows.size(); width *= 2) {
        for (size_t begin = 0; begin + width < rows.size(); begin += 2 * width) {
            if (WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0) return false;
            std::inplace_merge(rows.begin() + begin, rows.begin() + begin + width,
                               rows.begin() + std::min(begin + 2 * width, rows.size()), compare);
        }
    }
    return true;
}
