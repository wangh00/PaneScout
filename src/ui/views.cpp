#include "glass.h"
#include "menu.h"
#include <wrl/client.h>
#include <thumbcache.h>
#include <chrono>
#include <list>
#include <set>

using Microsoft::WRL::ComPtr;

namespace {
constexpr Bytes mb=1024*1024;
constexpr Bytes sizeLimits[]{1,mb,100*mb,1024*mb};
constexpr int firstValue=4;

int sizeBucket(Bytes bytes) {
    if (bytes==ULLONG_MAX) return 0;
    return 1+int(std::upper_bound(std::begin(sizeLimits),std::end(sizeLimits),bytes)-sizeLimits);
}
}

void Window::filterMenu(int side,int column,POINT point) {
    focus(side);
    filterColumn=column;
    choices.clear();
    const auto& filters=tab().filters;
    const auto current=filters.find(column);
    Popup popup;
    popup.add(1,tr(Text::ClearColumn),L"\uE894");
    popup.rows.back().disabled=current==filters.end();
    popup.add(2,tr(Text::ClearColumns),L"\uE711");
    popup.rows.back().disabled=filters.empty();
    popup.divider();
    if (column==0 || column==4 || column>=9)
        popup.add(3,tr(Text::ColumnContains),L"\uE721",current==filters.end()?L"":current->second.value.c_str());
    if (column==0) choices={tr(Text::OnlyFolders),tr(Text::OnlyFiles)};
    if (column==1 || column==5) choices={tr(Text::Day),tr(Text::Week),tr(Text::Month)};
    if (column==2) {
        std::set<wstring> types;
        for (const auto& ext:pane().otherTypes) types.insert(lower(ext));
        for (const auto rows:{&pane().order,&pane().nextPage}) {
            for (const auto entry:*rows) {
                if (entry->directory()) continue;
                const auto ext=lower(entry->extension());
                if (!ext.empty()) types.insert(ext);
            }
        }
        choices={tr(Text::Folder),tr(Text::NoExtension)};
        choices.insert(choices.end(),types.begin(),types.end());
    }
    if (column==3) choices={tr(Text::Folder),L"0 B",L"< 1 MB",L"1 – 100 MB",L"100 MB – 1 GB",L"≥ 1 GB"};
    if (column==6) choices={L"R",L"H",L"S",L"D",L"A",L"C",L"E",L"L"};
    if (column==7) choices={tr(Text::KnownOnly),tr(Text::UnknownOnly),L"< 1920 px",L"1920 – 3839 px",L"≥ 3840 px"};
    if (column==8) choices={tr(Text::KnownOnly),tr(Text::UnknownOnly),tr(Text::UnderMinute),L"1 – 59 min",tr(Text::OverHour)};
    if (column>=9) choices={tr(Text::KnownOnly),tr(Text::UnknownOnly)};
    if (column==9) choices.insert(choices.end(),{tr(Text::Day),tr(Text::Week),tr(Text::Month)});
    if (column==15) choices.insert(choices.end(),{L"★",L"★★",L"★★★",L"★★★★",L"★★★★★"});
    if (column==17) choices.insert(choices.end(),{L"< 1 MB",L"1 – 100 MB",L"100 MB – 1 GB",L"≥ 1 GB"});
    if (column==18) choices.insert(choices.end(),{tr(Text::CloudOnline),tr(Text::CloudLocal),tr(Text::CloudPinned),
        tr(Text::CloudBusy),tr(Text::CloudError),tr(Text::CloudWait),tr(Text::CloudPause)});
    for (int i=0;i<int(choices.size());++i) {
        const bool selected=current!=filters.end() && (column==2?
            current->second.value==choices[i]:current->second.option==firstValue+i);
        popup.add(firstValue+i,choices[i],L"",L"",selected);
    }
    openMenu(std::move(popup),point,ColumnFilter);
}

void Window::setFilter(int option) {
    auto& p=pane();
    auto& t=tab();
    if (option==1) t.filters.erase(filterColumn);
    if (option==2) t.filters.clear();
    if (option==3) {
        const auto it=t.filters.find(filterColumn);
        const auto text=prompt(hwnd,tr(Text::ColumnContains),it==t.filters.end() || it->second.option!=3?L"":it->second.value);
        if (text.empty()) return;
        t.filters[filterColumn]={option,text};
    }
    if (option>=firstValue) t.filters[filterColumn]={option,choices[option-firstValue]};
    choices.clear();
    if (p.searchBar!=t.canSaveSearch()) layout();
    InvalidateRect(ListView_GetHeader(p.list),nullptr,FALSE);
    const bool propertiesChanged=filterColumn>=9 || (option==2 && !p.scan->criteria.filters.empty() &&
        p.scan->criteria.filters.rbegin()->first>=9);
    const bool localSearch=t.recursive && !p.loading && !p.limited && p.scan->criteria.filters.empty();
    if (propertiesChanged || t.fast || (t.recursive && !localSearch)) {
        p.remember();
        t.resultLimit=searchPage;
        t.top.clear();
        return start(active);
    }
    if ((t.filters.contains(7) || t.filters.contains(8)) && !p.scan->mediaFilter) return refresh(active);
    p.remember();
    t.top.clear();
    p.rebuild(true);
    scheduleSizes(active);
    schedulePreview();
    InvalidateRect(hwnd,nullptr,FALSE);
}

bool RowFilters::accepts(const Entry& entry,Bytes now,Bytes size,const MediaInfo* info) const {
    if (!filter.empty() && !StrStrIW(entry.name.c_str(),filter.c_str())) return false;
    for (const auto& [column,rule]:filters) {
        if (column>=9) break;
        const int n=rule.option-firstValue;
        if (rule.option==3) {
            const auto text=column==0?entry.name.c_str():entry.folder->c_str();
            if (!StrStrIW(text,rule.value.c_str())) return false;
            continue;
        }
        if (column==0 && entry.directory()!=(n==0)) return false;
        if (column==1 || column==5) {
            const auto time=column==1?entry.modified:entry.created;
            const Bytes age[]{1,7,30};
            const auto value=(Bytes(time.dwHighDateTime)<<32)|time.dwLowDateTime;
            if (value<now-age[n]*864000000000ULL) return false;
        }
        if (column==2) {
            if (entry.directory()!=(n==0)) return false;
            if (n==1 && *entry.extension()) return false;
            if (n>=2 && _wcsicmp(entry.extension(),rule.value.c_str())) return false;
        }
        if (column==3 && (n==0?!entry.directory():sizeBucket(size)!=n)) return false;
        if (column==6 && attributeText(entry.attributes).find(rule.value)==wstring::npos) return false;
        if (column>=7) {
            const Bytes value=info?(column==7?info->width:info->duration):0;
            if (n==0 && !value) return false;
            if (n==1 && value) return false;
            if (n<2) continue;
            const Bytes low=column==7?1920:600000000ULL;
            const Bytes high=column==7?3840:36000000000ULL;
            if (!value || n!=2+int(value>=low)+int(value>=high)) return false;
        }
    }
    return true;
}

bool Pane::grouped() const {
    const auto& t=tabs[index];
    return t.group && (t.group!=5 || t.searching());
}

void Pane::populateRows() {
    visible.clear();
    groupRows.clear();
    headings.clear();
    const auto& t=current();
    const bool prefiltered=t.fast || (t.recursive && scan->criteria==t);
    if (prefiltered && !grouped()) {
        visible=order;
        return;
    }
    const bool needSize=(!prefiltered && t.filters.contains(3)) || (grouped() && t.group==4);
    const auto rowSize=[&](const Entry& entry) {
        if (!needSize || !entry.directory() || (t.sort==3 && !t.searching())) return entry.size;
        return scan->folderBytes(entry);
    };
    FILETIME clock{};
    if (!t.filters.empty()) GetSystemTimeAsFileTime(&clock);
    const auto now=(Bytes(clock.dwHighDateTime)<<32)|clock.dwLowDateTime;
    const auto matches=[&](const Entry& entry,Bytes size) {
        const auto found=media.find(&entry);
        return t.accepts(entry,now,size,found==media.end()?nullptr:&found->second);
    };
    if (!grouped()) {
        if (t.filters.empty() && t.filter.empty()) {
            visible=order;
            return;
        }
        for (auto entry:order)
            if (matches(*entry,rowSize(*entry))) visible.push_back(entry);
        return;
    }
    using namespace std::chrono;
    SYSTEMTIME local;
    GetLocalTime(&local);
    const auto first=year(local.wYear)/month(local.wMonth)/1;
    const auto today=sys_days(first)+days(local.wDay-1);
    const auto monday=today-days((local.wDayOfWeek+6)%7);
    const sys_days starts[]{today+days(1),today,today-days(1),monday,monday-days(7),sys_days(first),sys_days(first-months(1))};
    constexpr Text labels[]{Text::DayFuture,Text::DayToday,Text::DayYesterday,Text::DayThisWeek,
                            Text::DayLastWeek,Text::DayThisMonth,Text::DayLastMonth,Text::DayOlder};
    std::map<wstring,vector<const Entry*>> buckets;
    std::array<vector<const Entry*>,8> ranges;
    groupColumns=gridSide?gridColumns():1;
    const auto addHeading=[&](const wstring& name) {
        static const Entry spacer{};
        while (visible.size()%groupColumns) {
            groupRows.push_back(int(visible.size()));
            visible.push_back(&spacer);
        }
        headings.emplace_back().name=name;
        for (int i=0;i<groupColumns;++i) {
            groupRows.push_back(int(visible.size()));
            visible.push_back(&headings.back());
        }
        return !t.collapsed.contains(name);
    };
    int previous=-1;
    bool expanded=true;
    const bool orderedDates=t.group==2 && t.downloads && !t.searching() && t.sort==1;
    const Path* parent=nullptr;
    vector<const Entry*>* siblings=nullptr;
    for (auto entry:order) {
        const auto size=rowSize(*entry);
        if (!prefiltered && !matches(*entry,size)) continue;
        wstring key;
        if (t.group==1) {
            const auto firstChar=entry->name.front();
            key=IsCharAlphaW(firstChar)?wstring(1,firstChar):L"#";
            CharUpperBuffW(key.data(),1);
        }
        if (t.group==2) {
            FILETIME wall{};
            SYSTEMTIME date{};
            FileTimeToLocalFileTime(&entry->modified,&wall);
            FileTimeToSystemTime(&wall,&date);
            const sys_days dayValue=year(date.wYear)/month(date.wMonth)/day(date.wDay);
            int group=0;
            while (group<int(std::size(starts)) && dayValue<starts[group]) ++group;
            if (orderedDates) {
                if (previous!=group) expanded=addHeading(tr(labels[group]));
                previous=group;
                if (expanded) visible.push_back(entry);
                continue;
            }
            ranges[group].push_back(entry);
            continue;
        }
        if (t.group==3) {
            key=entry->directory()?tr(Text::Folder):lower(entry->extension());
            if (key.empty()) key=tr(Text::NoExtension);
        }
        if (t.group==4) {
            ranges[sizeBucket(size)].push_back(entry);
            continue;
        }
        if (t.group==5) {
            if (parent!=entry->folder.get()) {
                parent=entry->folder.get();
                siblings=&buckets[parent->native()];
            }
            siblings->push_back(entry);
            continue;
        }
        buckets[key].push_back(entry);
    }
    if (orderedDates) return;
    const bool reverse=t.sort==t.group-1 && (t.group==2?!t.descending:t.descending);
    if (t.group==2 || t.group==4) {
        const LPCWSTR sizes[]{tr(Text::UnknownOnly),L"0 B",L"< 1 MB",L"1 – 100 MB",L"100 MB – 1 GB",L"≥ 1 GB"};
        const int count=t.group==2?int(std::size(labels)):int(std::size(sizes));
        for (int i=0;i<count;++i) {
            const int pos=reverse?count-1-i:i;
            if (ranges[pos].empty()) continue;
            if (!addHeading(t.group==2?tr(labels[pos]):sizes[pos])) continue;
            visible.insert(visible.end(),ranges[pos].begin(),ranges[pos].end());
        }
        return;
    }
    const auto insert=[&](const auto& bucket) {
        if (!addHeading(bucket.first)) return;
        visible.insert(visible.end(),bucket.second.begin(),bucket.second.end());
    };
    if (reverse) {
        for (auto it=buckets.rbegin();it!=buckets.rend();++it) insert(*it);
        return;
    }
    for (const auto& bucket:buckets) insert(bucket);
}

int Pane::itemAt(POINT point) const {
    LVHITTESTINFO hit{};
    hit.pt=gridSide?point:POINT{1,point.y};
    return gridSide?ListView_HitTest(list,&hit):ListView_SubItemHitTest(list,&hit);
}

int Pane::gridColumns() const {
    RECT client;
    GetClientRect(list,&client);
    const auto spacing=ListView_GetItemSpacing(list,FALSE);
    return std::max(1,int(client.right)/std::max(1,int(LOWORD(spacing))));
}

int Pane::firstVisible() const {
    if (!gridSide) return ListView_GetTopIndex(list);
    POINT origin{};
    ListView_GetOrigin(list,&origin);
    const auto spacing=ListView_GetItemSpacing(list,FALSE);
    return std::max(0,int(origin.y)/std::max(1,int(HIWORD(spacing)))*gridColumns());
}

void Window::arrangeView(Pane& p) {
    const auto mode=p.current().grid;
    constexpr int sizes[]{0,36,72,124,176,24,48,52};
    const int side=px(sizes[mode]);
    if (p.gridSide==side) return;
    clearListFrame();
    p.gridSide=side;
    const auto old=p.gridImages;
    p.gridImages=side?ImageList_Create(side,side,ILC_COLOR32,1,1):nullptr;
    if (side) ImageList_SetImageCount(p.gridImages,1);
    ListView_SetImageList(p.list,p.gridImages,LVSIL_NORMAL);
    if (old) ImageList_Destroy(old);
    ListView_SetView(p.list,side?LV_VIEW_ICON:LV_VIEW_DETAILS);
    if (side) ListView_SetIconSpacing(p.list,std::max(px(94),side+px(36)),side+px(56));
    p.width=0;
}

void Window::changeView(Command action) {
    auto& t=tab();
    auto& p=pane();
    p.remember();
    if (action>=ViewGeneral && action<=ViewVideos) {
        static_cast<FolderView&>(t)=FolderView{};
        if (action==ViewPictures) t.columns|=32;
        if (action==ViewMusic || action==ViewVideos) t.columns|=64;
        if (action==ViewVideos) t.columns|=32;
        t.filters.clear();
        t.collapsed.clear();
        saveView();
        p.width=0;
        return start(active);
    }
    if (action>=Details && action<=ContentMode) t.grid=action-Details;
    constexpr Command groups[]{GroupNone,GroupName,GroupDates,GroupType,GroupSize,GroupParent};
    const auto group=std::ranges::find(groups,action);
    if (group!=std::end(groups)) {
        t.collapsed.clear();
        t.group=int(group-groups);
    }
    if (action==ShowPath) {
        t.columns^=pathColumnBit;
        t.grid=0;
        if (!(t.columns&pathColumnBit)) {
            t.filters.erase(4);
            if (t.sort==4) return changeView(SortName);
        }
    }
    if ((action>=ShowCreated && action<=ShowCloud) || (action>=ShowDate && action<=ShowSize)) {
        const int column=action>=ShowCreated?5+action-ShowCreated:1+action-ShowDate;
        const auto mask=1<<(column>=5?column-2:column-1);
        t.columns^=mask;
        t.grid=0;
        if (!(t.columns&mask)) {
            t.filters.erase(column);
            if (column==t.sort) return changeView(SortName);
        }
    }
    const bool sort=action>=SortName && action<=SortSize;
    if (sort) {
        t.descending=t.sort==action-SortName && !t.descending;
        t.sort=action-SortName;
    }
    saveView();
    p.width=0;
    if (sort || (action>=ShowTaken && action<=ShowCloud && p.scan->criteria.filters.contains(5+action-ShowCreated)) ||
        (t.searching() && !p.scan->criteria.filters.empty() && t.filters.size()!=p.scan->criteria.filters.size()))
        return start(active);
    arrangeView(p);
    layout();
    p.rebuild(true);
    scheduleSizes(active);
}

struct Tile {
    Path path;
    FILETIME modified{};
    int side=0;
    DWORD attributes=0;
    std::list<Tile*>::iterator position;
    HBITMAP image{};
    std::atomic_bool ready=false;
    ~Tile() { if (image) DeleteObject(image); }
};

struct GridCache {
    std::map<Path,std::shared_ptr<Tile>,PathOrder> entries;
    std::mutex lock;
    std::deque<std::weak_ptr<Tile>> pending;
    bool busy=false;
    size_t bytes=0;
    std::list<Tile*> recent;

    void erase(const Path& path) {
        auto entry=entries.extract(path);
        if (!entry) return;
        const auto& tile=*entry.mapped();
        bytes-=4*tile.side*tile.side;
        recent.erase(tile.position);
    }

    void enqueue(HWND hwnd,const std::shared_ptr<Tile>& tile,std::weak_ptr<GridCache> owner) {
        std::lock_guard guard(lock);
        pending.push_front(tile);
        if (pending.size()>256) std::erase_if(pending,[](const auto& task){return task.expired();});
        if (busy) return;
        busy=true;
        std::thread([owner,hwnd] {
            const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
            ComPtr<IThumbnailCache> disk;
            if (SUCCEEDED(hr)) CoCreateInstance(CLSID_LocalThumbnailCache,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&disk));
            size_t deferred=0;
            while (auto cache=owner.lock()) {
                std::shared_ptr<Tile> next;
                {
                    std::lock_guard guard(cache->lock);
                    if (cache->pending.empty()) {
                        cache->busy=false;
                        break;
                    }
                    next=cache->pending.front().lock();
                    cache->pending.pop_front();
                }
                if (!next) continue;
                const auto flags=next->attributes;
                constexpr DWORD cloud=FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN;
                const bool folder=flags&FILE_ATTRIBUTE_DIRECTORY;
                const auto path=flags&cloud?Path{}:next->path;
                if (!path.empty() && shareBusy(path)) {
                    size_t pendingCount;
                    {
                        std::lock_guard guard(cache->lock);
                        cache->pending.push_back(next);
                        pendingCount=cache->pending.size();
                    }
                    if (++deferred>=pendingCount) {
                        deferred=0;
                        Sleep(80);
                    }
                    continue;
                }
                ComPtr<IShellItemImageFactory> factory;
                if (!path.empty() && SUCCEEDED(SHCreateItemFromParsingName(path.c_str(),nullptr,IID_PPV_ARGS(&factory)))) {
                    if (!folder && disk) {
                        ComPtr<IShellItem> item;
                        ComPtr<ISharedBitmap> image;
                        if (SUCCEEDED(factory.As(&item)) &&
                            SUCCEEDED(disk->GetThumbnail(item.Get(),next->side,WTS_SCALETOREQUESTEDSIZE,&image,nullptr,nullptr)))
                            image->Detach(&next->image);
                    }
                    if (!next->image) {
                        const auto mode=folder?SIIGBF_ICONONLY:SIIGBF_RESIZETOFIT;
                        factory->GetImage({next->side,next->side},mode,&next->image);
                    }
                }
                next->ready=true;
                PostMessageW(hwnd,GridReady,0,0);
            }
            disk.Reset();
            if (SUCCEEDED(hr)) CoUninitialize();
        }).detach();
    }
};

void Window::invalidateTiles(const ChangedPaths& paths) {
    for (const auto& path:paths) thumbnails->erase(path);
}

LRESULT Window::drawGrid(Pane& p,NMLVCUSTOMDRAW& drawing) {
    const auto& paint=drawing.nmcd;
    const auto dc=paint.hdc;
    if (paint.dwDrawStage==CDDS_PREPAINT) {
        if (wallpaper) paintPaper(p.list,dc,paint.rc);
        return CDRF_NOTIFYITEMDRAW;
    }
    if (paint.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    const int row=int(paint.dwItemSpec);
    if (row>=int(p.visible.size())) return CDRF_SKIPDEFAULT;
    const auto& entry=*p.visible[row];
    RECT icon;
    ListView_GetItemRect(p.list,row,&icon,LVIR_ICON);
    const auto spacing=ListView_GetItemSpacing(p.list,FALSE);
    if (!entry.folder) {
        if (entry.name.empty() || row%p.groupColumns) return CDRF_SKIPDEFAULT;
        RECT bar;
        GetClientRect(p.list,&bar);
        bar.top=paint.rc.top+(HIWORD(spacing)-px(32))/2;
        bar.bottom=bar.top+px(32);
        fill(dc,bar,night?pale:RGB(242,243,245));
        SetBkMode(dc,TRANSPARENT);
        bar.left+=px(12);
        label(dc,bar,p.current().collapsed.contains(entry.name)?L"\uE76C":L"\uE70D",symbolSmall,muted);
        bar.left+=px(21);
        label(dc,bar,entry.name,strong,ink,DT_PATH_ELLIPSIS);
        return CDRF_SKIPDEFAULT;
    }
    const auto mode=p.current().grid;
    const bool horizontal=mode>=5;
    const int center=(icon.left+icon.right)/2;
    const int half=LOWORD(spacing)/2-px(4);
    const int top=icon.top;
    const int cellHeight=p.gridSide+(horizontal?px(8):px(45));
    RECT box{center-half,top,center+half,top+cellHeight};
    const int cx=horizontal?box.left+p.gridSide/2+px(checkItems?24:6):center;
    if (!RectVisible(dc,&box)) return CDRF_SKIPDEFAULT;
    const bool selected=ListView_GetItemState(p.list,row,LVIS_SELECTED)!=0;
    if (selected || (hoverList==p.list && row==hoverRow)) {
        const auto brush=CreateSolidBrush(night?(selected?RGB(73,78,87):pale):selected?RGB(216,220,225):RGB(235,237,240));
        const auto old=SelectObject(dc,brush);
        const auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        RoundRect(dc,box.left,box.top,box.right,box.bottom,px(16),px(16));
        SelectObject(dc,pen);
        SelectObject(dc,old);
        DeleteObject(brush);
    }
    if (!thumbnails) thumbnails=std::make_shared<GridCache>();
    auto& cache=*thumbnails;
    const auto path=entry.path();
    const int side=std::min(192,p.gridSide);
    const auto found=cache.entries.find(path);
    auto tile=found==cache.entries.end()?nullptr:found->second;
    if (!p.scrolling && !p.failed && (!tile || tile->side<side || CompareFileTime(&tile->modified,&entry.modified))) {
        if (tile) cache.erase(path);
        while (cache.entries.size()>=1024 || cache.bytes+4*side*side>16*1024*1024)
            cache.erase(cache.recent.back()->path);
        tile=std::make_shared<Tile>();
        tile->path=path;
        tile->side=side;
        tile->attributes=entry.attributes;
        tile->modified=entry.modified;
        tile->position=cache.recent.insert(cache.recent.begin(),tile.get());
        cache.entries.emplace(path,tile);
        cache.bytes+=4*side*side;
        cache.enqueue(hwnd,tile,thumbnails);
    }
    if (tile) cache.recent.splice(cache.recent.begin(),cache.recent,tile->position);
    const int cy=top+p.gridSide/2+px(4);
    if (tile && tile->ready && tile->image) {
        BITMAP bitmap{};
        GetObjectW(tile->image,sizeof(bitmap),&bitmap);
        const auto source=CreateCompatibleDC(dc);
        const auto old=SelectObject(source,tile->image);
        const auto scale=double(p.gridSide)/std::max(bitmap.bmWidth,bitmap.bmHeight);
        const int width=int(bitmap.bmWidth*scale),height=int(bitmap.bmHeight*scale);
        const bool cut=std::binary_search(cutPaths.begin(),cutPaths.end(),path,PathOrder{});
        GdiAlphaBlend(dc,cx-width/2,cy-height/2,width,height,source,0,0,bitmap.bmWidth,bitmap.bmHeight,
                      {AC_SRC_OVER,0,BYTE(cut?110:255),BYTE(bitmap.bmBitsPixel==32?AC_SRC_ALPHA:0)});
        SelectObject(source,old);
        DeleteDC(source);
    }
    if (!tile || !tile->ready || !tile->image)
        ImageList_Draw(images,entry.directory()?0:2,dc,cx-px(14),cy-px(compact?12:18),ILD_TRANSPARENT);
    if (checkItems && (selected || (hoverList==p.list && row==hoverRow)))
        drawCheck(dc,{box.left,top,box.left+px(21),top+px(21)},selected);
    const auto mask=tagMask(path);
    int dot=0;
    const int tagY=horizontal?(mode==5?(box.top+box.bottom)/2:box.top+cellHeight/4):top+px(9);
    for (int i=allTags-1;i>=0;--i) {
        if (!(mask&(1u<<i))) continue;
        tagDot(dc,box.right-px(10+dot*12),tagY,px(10),i);
        ++dot;
    }
    const auto name=extensions || entry.directory()?entry.name:Path(entry.name).stem().native();
    if (horizontal) {
        box.left=cx+p.gridSide/2+px(10);
        box.right-=px(8+dot*12);
        if (mode==5) {
            label(dc,box,name,font,ink);
            return CDRF_SKIPDEFAULT;
        }
        const int middle=(box.top+box.bottom)/2;
        label(dc,{box.left,box.top,box.right,middle},name,font,ink);
        auto info=typeName(path,entry.attributes);
        if (!entry.directory()) info+=L"  ·  "+formatSize(entry.size);
        if (mode==7) info+=L"  ·  "+formatTime(entry.modified);
        label(dc,{box.left,middle,box.right,box.bottom},info,captionFont,muted);
        return CDRF_SKIPDEFAULT;
    }
    box.top=top+p.gridSide+px(5);
    SetBkMode(dc,TRANSPARENT);
    SelectObject(dc,font);
    SetTextColor(dc,ink);
    DrawTextW(dc,name.c_str(),-1,&box,DT_WORDBREAK|DT_CENTER|DT_END_ELLIPSIS|DT_NOPREFIX|DT_EDITCONTROL);
    return CDRF_SKIPDEFAULT;
}
