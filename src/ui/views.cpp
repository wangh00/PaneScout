#include "glass.h"
#include <wrl/client.h>
#include <chrono>
#include <list>

using Microsoft::WRL::ComPtr;

bool Pane::grouped() const {
    const auto& t=tabs[index];
    return t.downloads && t.groupDates && !t.grid && t.sort==1 && !t.searching();
}

void Pane::populateRows() {
    visible.clear();
    groupRows.clear();
    const auto& t=current();
    if (!grouped()) {
        for (auto entry:order)
            if (t.filter.empty() || StrStrIW(entry->name.c_str(),t.filter.c_str())) visible.push_back(entry);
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
    int previousGroup=-1;
    for (auto entry:order) {
        if (!t.filter.empty() && !StrStrIW(entry->name.c_str(),t.filter.c_str())) continue;
        FILETIME wall{};
        SYSTEMTIME date{};
        FileTimeToLocalFileTime(&entry->modified,&wall);
        FileTimeToSystemTime(&wall,&date);
        const sys_days dayValue=year(date.wYear)/month(date.wMonth)/day(date.wDay);
        int group=0;
        while (group<int(std::size(starts)) && dayValue<starts[group]) ++group;
        if (previousGroup!=group) {
            previousGroup=group;
            headings[group].name=tr(labels[group]);
            groupRows.push_back(int(visible.size()));
            visible.push_back(&headings[group]);
        }
        visible.push_back(entry);
    }
}

int Pane::itemAt(POINT point) const {
    LVHITTESTINFO hit{};
    hit.pt=gridSide?point:POINT{1,point.y};
    return gridSide?ListView_HitTest(list,&hit):ListView_SubItemHitTest(list,&hit);
}

int Pane::firstVisible() const {
    if (!gridSide) return ListView_GetTopIndex(list);
    POINT origin{};
    ListView_GetOrigin(list,&origin);
    const auto spacing=ListView_GetItemSpacing(list,FALSE);
    RECT client;
    GetClientRect(list,&client);
    const auto cols=std::max(1,int(client.right)/std::max(1,int(LOWORD(spacing))));
    return std::max(0,int(origin.y)/std::max(1,int(HIWORD(spacing)))*cols);
}

void Window::arrangeView(Pane& p) {
    const auto mode=p.current().grid;
    constexpr int sizes[]{0,36,72,124};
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
    if (action>=Details && action<=LargeIcons) t.grid=action-Details;
    if (action==GroupDates) {
        t.groupDates=!p.grouped();
        t.grid=0;
        t.sort=1;
        t.descending=true;
    }
    if (action>=ShowDate && action<=ShowSize) {
        t.columns^=1<<(action-ShowDate);
        t.grid=0;
    }
    const bool sort=action>=SortName && action<=SortSize;
    if (sort) {
        t.descending=t.sort==action-SortName && !t.descending;
        t.sort=action-SortName;
    }
    saveView();
    p.width=0;
    if (sort || action==GroupDates) return start(active);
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

    void enqueue(HWND hwnd,const std::shared_ptr<Tile>& tile,std::weak_ptr<GridCache> owner) {
        std::lock_guard guard(lock);
        pending.push_front(tile);
        if (pending.size()>256) std::erase_if(pending,[](const auto& task){return task.expired();});
        if (busy) return;
        busy=true;
        std::thread([owner,hwnd] {
            const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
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
                ComPtr<IShellItemImageFactory> factory;
                if (!path.empty() && SUCCEEDED(SHCreateItemFromParsingName(path.c_str(),nullptr,IID_PPV_ARGS(&factory)))) {
                    const auto mode=folder?SIIGBF_ICONONLY:SIIGBF_RESIZETOFIT;
                    factory->GetImage({next->side,next->side},mode,&next->image);
                }
                next->ready=true;
                PostMessageW(hwnd,GridReady,0,0);
            }
            if (SUCCEEDED(hr)) CoUninitialize();
        }).detach();
    }
};

LRESULT Window::drawGrid(Pane& p,NMLVCUSTOMDRAW& drawing) {
    const auto& paint=drawing.nmcd;
    const auto dc=paint.hdc;
    if (paint.dwDrawStage==CDDS_PREPAINT) {
        if (wallpaper) paintPaper(p.list,dc,paint.rc);
        return CDRF_NOTIFYITEMDRAW;
    }
    if (paint.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    const int row=int(paint.dwItemSpec);
    if (row>=int(p.visible.size()) || !p.visible[row]->folder) return CDRF_SKIPDEFAULT;
    const auto& entry=*p.visible[row];
    RECT icon;
    ListView_GetItemRect(p.list,row,&icon,LVIR_ICON);
    const auto spacing=ListView_GetItemSpacing(p.list,FALSE);
    const int cx=(icon.left+icon.right)/2;
    const int half=LOWORD(spacing)/2-px(4);
    const int top=icon.top;
    RECT box{cx-half,top,cx+half,top+p.gridSide+px(45)};
    if (!RectVisible(dc,&box)) return CDRF_SKIPDEFAULT;
    const bool selected=ListView_GetItemState(p.list,row,LVIS_SELECTED)!=0;
    if (selected || (hoverList==p.list && row==hoverRow)) {
        const auto brush=CreateSolidBrush(selected?RGB(216,220,225):RGB(235,237,240));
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
    if (!p.scrolling && (!tile || tile->side<side || CompareFileTime(&tile->modified,&entry.modified))) {
        if (tile) {
            cache.bytes-=4*tile->side*tile->side;
            cache.recent.erase(tile->position);
            cache.entries.erase(found);
        }
        while (cache.entries.size()>=1024 || cache.bytes+4*side*side>16*1024*1024) {
            const auto oldest=cache.recent.back();
            cache.bytes-=4*oldest->side*oldest->side;
            cache.recent.pop_back();
            cache.entries.erase(oldest->path);
        }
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
    const auto mask=tagMask(path);
    int dot=0;
    for (int i=0;i<allTags;++i) if (mask&(1u<<i)) tagDot(dc,box.right-px(8+dot++*8),top+px(9),px(9),i);
    box.top=top+p.gridSide+px(5);
    SetBkMode(dc,TRANSPARENT);
    SelectObject(dc,font);
    SetTextColor(dc,ink);
    const auto name=extensions || entry.directory()?entry.name:Path(entry.name).stem().native();
    DrawTextW(dc,name.c_str(),-1,&box,DT_WORDBREAK|DT_CENTER|DT_END_ELLIPSIS|DT_NOPREFIX|DT_EDITCONTROL);
    return CDRF_SKIPDEFAULT;
}
