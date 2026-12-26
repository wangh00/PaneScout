#include "glass.h"
#include "menu.h"
#include "filesystem/watch.h"
#include "filesystem/remote.h"
#include <windowsx.h>
#include <dbt.h>
#include <cstring>
#include <cmath>
#include <uxtheme.h>
#include <objidl.h>
#include <gdiplus.h>

namespace {
constexpr auto fileHeaders=[] {
    std::array<Text,columnCount> titles{Text::Name,Text::DateModified,Text::Type,Text::Size,Text::ParentFolder};
    std::ranges::copy(extraHeaders,titles.begin()+5);
    return titles;
}();
constexpr Text taskHeaders[]{Text::Result,Text::Source,Text::Output};

LRESULT CALLBACK addressProcedure(HWND edit,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    if (msg==WM_NCDESTROY) {
        RemoveWindowSubclass(edit,addressProcedure,id);
        return DefSubclassProc(edit,msg,w,l);
    }
    auto& window=*reinterpret_cast<Window*>(data);
    const int side=int(id);
    auto& pane=window.panes[side];
    if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS) {
        pane.hotCrumb=-1;
        InvalidateRect(edit,nullptr,TRUE);
    }
    if (msg==WM_XBUTTONUP) {
        window.focus(side);
        return SendMessageW(window.hwnd,msg,w,l);
    }
    if (GetFocus()==edit) return DefSubclassProc(edit,msg,w,l);
    if (msg==WM_MOUSEMOVE || msg==WM_MOUSELEAVE || msg==WM_LBUTTONDOWN || msg==WM_MBUTTONUP) {
        const POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (msg==WM_LBUTTONDOWN) {
            for (int i=0;i<int(pane.arrows.size());++i) {
                if (!PtInRect(&pane.arrows[i],point)) continue;
                window.crumbMenu(side,i);
                return 0;
            }
        }
        int hot=-1;
        for (int i=0;msg!=WM_MOUSELEAVE && i<int(pane.crumbs.size());++i)
            if (PtInRect(&pane.crumbs[i].first,point)) hot=i;
        if (msg==WM_MBUTTONUP && hot>=0) {
            const auto path=pane.crumbs[hot].second;
            window.focus(side);
            window.openTab(path);
            return 0;
        }
        if (msg==WM_LBUTTONDOWN && hot>=0) {
            const auto path=pane.crumbs[hot].second;
            window.focus(side);
            window.navigate(path);
            return 0;
        }
        if (msg==WM_LBUTTONDOWN) {
            SetFocus(edit);
            SendMessageW(edit,EM_SETSEL,0,-1);
            return 0;
        }
        if (hot!=pane.hotCrumb) {
            pane.hotCrumb=hot;
            InvalidateRect(edit,nullptr,FALSE);
            if (hot>=0) {
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,edit,0};
                TrackMouseEvent(&track);
            }
        }
        SetCursor(LoadCursorW(nullptr,hot>=0?IDC_HAND:IDC_IBEAM));
        return 0;
    }
    if (msg!=WM_PAINT && msg!=WM_PRINTCLIENT) return DefSubclassProc(edit,msg,w,l);
    PAINTSTRUCT paint{};
    const auto dc=msg==WM_PAINT?BeginPaint(edit,&paint):reinterpret_cast<HDC>(w);
    RECT box;
    GetClientRect(edit,&box);
    const int saved=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    fill(dc,box,white);
    pane.crumbs.clear();
    pane.arrows.clear();
    SelectObject(dc,window.font);
    const int gap=window.px(16);
    int available=std::max(0L,box.right-window.px(34));
    auto path=pane.current().path;
    while (!path.empty() && available>0) {
        const auto text=path.has_relative_path()?path.filename().native():path.native();
        SIZE size{};
        GetTextExtentPoint32W(dc,text.c_str(),int(text.size()),&size);
        const int width=size.cx+window.px(10);
        if (!pane.crumbs.empty() && width>available) break;
        pane.crumbs.push_back({{0,0,std::min(width,available),box.bottom},path});
        available-=width+gap;
        if (!path.has_relative_path()) break;
        path=path.parent_path();
    }
    std::reverse(pane.crumbs.begin(),pane.crumbs.end());
    int x=0;
    for (int i=0;i<int(pane.crumbs.size());++i) {
        auto& [rect,part]=pane.crumbs[i];
        OffsetRect(&rect,x,0);
        if (pane.hotCrumb==i) fill(dc,rect,pale);
        const auto text=part.has_relative_path()?part.filename().native():part.native();
        label(dc,rect,text,window.font,ink,DT_CENTER);
        x=rect.right;
        pane.arrows.push_back({x,0,x+gap,box.bottom});
        label(dc,pane.arrows.back(),L"\uE76C",window.symbolSmall,muted,DT_CENTER);
        x+=gap;
    }
    RestoreDC(dc,saved);
    if (msg==WM_PAINT) EndPaint(edit,&paint);
    return 0;
}

}

vector<Path> Pane::selected(bool filesOnly) const {
    if (snapshotOnly) return {};
    vector<Path> result;
    for (int i = ListView_GetNextItem(list, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(list, i, LVNI_SELECTED))
        if (visible[i]->folder && (!filesOnly || !visible[i]->directory())) result.push_back(visible[i]->path());
    return result;
}

void Pane::countSelection(bool restart) {
    const auto owner=GetParent(list);
    const auto timer=75+GetDlgCtrlID(list)-200;
    if (restart) {
        selectionBytes=0;
        lastCounted=-1;
        counted=0;
        incomplete=false;
        KillTimer(owner,timer);
        if (ListView_GetSelectedCount(list)) SetTimer(owner,timer,16,nullptr);
        return;
    }
    const auto& window=*reinterpret_cast<Window*>(GetWindowLongPtrW(owner,GWLP_USERDATA));
    const auto until=animationTime()+1.2;
    const int count=ListView_GetSelectedCount(list);
    while (counted<count) {
        lastCounted=ListView_GetNextItem(list,lastCounted,LVNI_SELECTED);
        if (lastCounted<0) break;
        const auto& item=*visible[lastCounted];
        ++counted;
        if (!item.directory()) selectionBytes+=item.size;
        if (item.directory()) {
            const auto size=folderSizes.get(item.path(),window.hidden);
            const bool known=window.sizeMode!=SizeMode::Off && size.visibleIn(*scan,item);
            incomplete|=!known;
            if (known) selectionBytes+=size.bytes;
        }
        if (counted%32==0 && animationTime()>=until) return;
    }
    KillTimer(owner,timer);
    RECT status{};
    GetClientRect(owner,&status);
    status.top=status.bottom-window.px(32);
    InvalidateRect(owner,&status,FALSE);
}

void Pane::checkpoint() {
    auto& t=current();
    if (scan) remember();
    if (t.previous.size()>=64) t.previous.pop_front();
    t.previous.push_back(t);
    t.next.clear();
}

void Pane::remember() {
    if (!failed) snapshot(current());
}

void Pane::snapshot(Location& tab) const {
    tab.selection.clear();
    for (auto& path : selected()) tab.selection.insert(path.native());
    int top=firstVisible();
    while (top<int(visible.size()) && !visible[top]->folder) ++top;
    tab.top=top<int(visible.size())?visible[top]->path():Path{};
}

void Pane::stopIndex() {
    if (!engine) return;
    engine->detach(this);
    engine.reset();
}

void Pane::stop(bool keepIndex) {
    if (!keepIndex) stopIndex();
    if (sizing) sizing->cancelled=true;
    sizing.reset();
    if (scan) scan->cancel();
    rebuilding = true;
    ListView_SetItemCount(list, 0);
    countSelection(true);
    visible.clear();
    order.clear();
    nextPage.clear();
    remainder.reset();
    otherTypes.clear();
    media.clear();
    groupRows.clear();
    headings.clear();
    restoringResults=false;
    scan.reset();
    scanned=skipped=0;
    stopped=limited=failed=false;
    rebuilding = false;
    loading = false;
}

void Pane::rebuild(bool restore) {
    rebuilding = true;
    auto& tab = current();
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    populateRows();
    ListView_SetItemCountEx(list, static_cast<int>(visible.size()), LVSICF_NOSCROLL);
    int top = -1, first = -1;
    if (restore && (!tab.selection.empty() || !tab.top.empty())) {
        auto remaining=tab.selection.size();
        const auto selectedName=remaining==1 && !tab.searching() ? Path(*tab.selection.begin()).filename() : Path{};
        for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
            if (!remaining && (tab.top.empty() || top>=0)) break;
            if (!visible[i]->folder) continue;
            if (!selectedName.empty() && tab.top.empty() && visible[i]->name!=selectedName.native()) continue;
            const auto path = visible[i]->path();
            if (path == tab.top) top = i;
            if (!tab.selection.contains(path.native())) continue;
            --remaining;
            const UINT state = LVIS_SELECTED | (first < 0 ? LVIS_FOCUSED : 0);
            ListView_SetItemState(list, i, state, state);
            if (first < 0) first = i;
        }
    }
    if (tab.fast) restoringResults=(!tab.selection.empty() && first<0) || (!tab.top.empty() && top<0);
    if (first >= 0) ListView_SetSelectionMark(list, first);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    if (top>0 && !visible[top-1]->folder) --top;
    if (top>=0 && tab.grid) {
        RECT box{};
        ListView_GetItemRect(list,top,&box,LVIR_BOUNDS);
        ListView_Scroll(list,0,box.top);
    }
    if (top>=0 && !tab.grid) {
        RECT rect{};
        ListView_GetItemRect(list, 0, &rect, LVIR_BOUNDS);
        ListView_Scroll(list, 0, (top - ListView_GetTopIndex(list)) * (rect.bottom - rect.top));
    }
    if (top < 0 && first >= 0) ListView_EnsureVisible(list, first, FALSE);
    InvalidateRect(list, nullptr, TRUE);
    if (!failed && !tab.filters.empty() && visible.empty()) SetWindowTextW(empty,tr(Text::NoMatch));
    ShowWindow(empty, visible.empty() ? SW_SHOWNA : SW_HIDE);
    rebuilding = false;
    countSelection(true);
}

void Pane::takeResults(Batch& batch) {
    remainder=std::move(batch.remainder);
    order=std::move(batch.order);
    otherTypes=std::move(batch.otherTypes);
    media=std::move(batch.media);
    const auto& tab=current();
    nextPage.clear();
    beyondPage=batch.limited;
    limited=batch.limited;
    if (!tab.searching() || order.size()<=tab.resultLimit) return;
    nextPage.assign(order.begin()+tab.resultLimit,order.end());
    order.resize(tab.resultLimit);
    limited=true;
}

void Pane::appendPage() {
    const auto end=nextPage.begin()+std::min(nextPage.size(),searchPage);
    order.insert(order.end(),nextPage.begin(),end);
    const bool append=!grouped() && scan->criteria==current();
    if (append) {
        visible.insert(visible.end(),nextPage.begin(),end);
        ListView_SetItemCountEx(list,int(visible.size()),LVSICF_NOSCROLL|LVSICF_NOINVALIDATEALL);
    }
    if (!append) {
        remember();
        rebuild(true);
    }
    nextPage.erase(nextPage.begin(),end);
    limited=!nextPage.empty() || beyondPage;
}

void Pane::consume() {
    std::deque<Batch> batches;
    {
        std::lock_guard guard(scan->lock);
        batches.swap(scan->pending);
    }
    scan->space.notify_one();
    auto& tab = current();
    if (loading && order.empty() && batches.empty() && scan->unreachable.exchange(false)) {
        Batch cached;
        snapshotOnly=true;
        summary=tr(Text::ShareSlow);
        if (networkSnapshot(tab.path,scan->hidden,ERROR_BAD_NETPATH,&cached)) {
            scan->storage.push_back(std::move(cached.items));
            for (const auto& item:scan->storage.back()) order.push_back(&item);
            summary=tr(Text::OfflineSnapshot)+wstring(tr(Text::Reconnecting));
            rebuild(true);
        }
        SetWindowTextW(empty,summary.c_str());
        EnableWindow(list,FALSE);
        InvalidateRect(GetParent(list),nullptr,FALSE);
    }
    if (loading && snapshotOnly && !batches.empty()) {
        ListView_SetItemCount(list,0);
        visible.clear();
        order.clear();
        scan->storage.clear();
        summary.clear();
        snapshotOnly=false;
        EnableWindow(list,TRUE);
        InvalidateRect(GetParent(list),nullptr,FALSE);
    }
    for (auto& batch : batches) {
        if (!batch.replaced.empty()) {
            remember();
            mergeChanges(order,batch,tab.sort,tab.descending,tab.downloads && tab.sort==1);
            if (!batch.items.empty()) scan->storage.push_back(std::move(batch.items));
            scanned=order.size();
            rebuild(true);
            continue;
        }
        if (!batch.finished && batch.remainder) {
            if (batch.remainder!=remainder) continue;
            scan->storage.push_back(std::move(remainder->items));
            media.merge(remainder->media);
            nextPage=std::move(remainder->order);
            remainder.reset();
            loading=false;
            beyondPage=false;
            appendPage();
            continue;
        }
        if (tab.fast && (!scan->textQuery || !batch.hint.empty())) {
            for (const auto& [path,bytes]:batch.folderTotals)
                folderSizes.remember(path,{bytes,GetTickCount64(),batch.includeHidden});
            summary=std::move(batch.status);
            if (!batch.finished && batch.items.empty()) continue;
            if (!visible.empty()) {
                if (!restoringResults && (!loading || ListView_GetSelectedCount(list) || firstVisible()>0)) remember();
                rebuilding=true;
                ListView_SetItemCount(list,0);
                visible.clear();
            }
            scan->storage.clear();
            scan->storage.push_back(std::move(batch.items));
            takeResults(batch);
            loading=!batch.finished;
            if (order.empty()) SetWindowTextW(empty,batch.hint.c_str());
            if (grouped() || !tab.selection.empty() || !tab.top.empty()) {
                rebuild(true);
                continue;
            }
            groupRows.clear();
            headings.clear();
            visible=order;
            rebuilding=false;
            ListView_SetItemCountEx(list,int(visible.size()),LVSICF_NOSCROLL);
            ShowWindow(empty,visible.empty()?SW_SHOWNA:SW_HIDE);
            continue;
        }
        scanned=batch.scanned;
        skipped=batch.skipped;
        limited=batch.limited;
        stopped=batch.stopped;
        if (!batch.finished) {
            if (batch.items.empty()) continue;
            scan->storage.push_back(std::move(batch.items));
            const bool prefiltered=tab.searching() && scan->criteria==tab;
            for (auto& item : scan->storage.back()) {
                if (tab.searching() && order.size()>=tab.resultLimit) break;
                order.push_back(&item);
                if (prefiltered || (tab.filters.empty() && (tab.filter.empty() || matchesName(item.name,tab.filter))))
                    visible.push_back(&item);
            }
            ListView_SetItemCountEx(list, static_cast<int>(visible.size()), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
            if (!visible.empty()) ShowWindow(empty, SW_HIDE);
            continue;
        }
        loading = false;
        if (batch.error) summary=batch.status.empty()?errorText(batch.error):std::move(batch.status);
        if (batch.error && scan->network && !tab.searching() && batch.error!=ERROR_ACCESS_DENIED &&
            batch.error!=ERROR_NETWORK_ACCESS_DENIED && batch.error!=ERROR_LOGON_FAILURE)
            summary+=tr(Text::Reconnecting);
        failed = batch.error != 0;
        snapshotOnly=batch.offline;
        if (snapshotOnly) {
            tab.selection.clear();
            EnableWindow(list,FALSE);
        }
        SetWindowTextW(empty, failed ? summary.c_str() :
            (tab.searching() || !tab.filter.empty() ? tr(Text::NoMatch) : tr(Text::EmptyFolder)));
        if (ListView_GetSelectedCount(list) || ListView_GetTopIndex(list) > 0) remember();
        if (!batch.items.empty()) {
            // The worker has finished. Rows outside the reserved replacement buffer belong to our mutable storage.
            for (auto& row:batch.order) {
                if (batch.owns(row)) continue;
                auto& slot=batch.items.emplace_back(std::move(*const_cast<Entry*>(row)));
                if (!batch.media.empty()) batch.relocateColumn(row,&slot,batch.media);
                row=&slot;
            }
            scan->storage.clear();
            scan->storage.push_back(std::move(batch.items));
        }
        takeResults(batch);
        rebuild(true);
    }
}

void Window::create(const Path& initial,const Tab* detached) {
    dpi = GetDpiForWindow(hwnd);
    places = {{Text::Home,L"\uE80F", knownFolder(FOLDERID_Profile)}, {Text::Desktop,L"\uE7F4",knownFolder(FOLDERID_Desktop)},
              {Text::Downloads,L"\uE896",knownFolder(FOLDERID_Downloads)}, {Text::Documents,L"\uE8A5",knownFolder(FOLDERID_Documents)},
              {Text::Pictures,L"\uEB9F",knownFolder(FOLDERID_Pictures)}, {Text::Music,L"\uE8D6",knownFolder(FOLDERID_Music)},
              {Text::Videos,L"\uE8B2",knownFolder(FOLDERID_Videos)}};
    pins.push_back(places.front().path);
    loadSettings();
    if (sizeMode!=SizeMode::Off) folderSizes.open(data);
    const auto child = [&](LPCWSTR type, DWORD style, int id) {
        return CreateWindowExW(0, type, L"", WS_CHILD | style, 0,0,0,0, hwnd,
            reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    };
    for (int i = 0; i < 2; ++i) {
        auto& p = panes[i];
        p.tabs.emplace_back(initial.empty()?places.front().path:initial);
        if (i==0 && detached) p.current()=*detached;
        p.list = child(WC_LISTVIEWW, LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS | LVS_EDITLABELS | LVS_AUTOARRANGE | WS_TABSTOP, 200+i);
        styleList(p.list);
        ListView_SetExtendedListViewStyleEx(p.list,LVS_EX_HEADERDRAGDROP,LVS_EX_HEADERDRAGDROP);
        int j = 0;
        for (auto title:fileHeaders) column(p.list,j++,tr(title),0);
        p.address = child(WC_EDITW, ES_AUTOHSCROLL | WS_TABSTOP, 210+i);
        p.filter = child(WC_EDITW, ES_AUTOHSCROLL | WS_TABSTOP, 220+i);
        SendMessageW(p.filter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(tr(Text::Filter)));
        p.empty = child(WC_STATICW, SS_CENTER, 230+i);
    }
    setupTextView();
    mediaHost=child(WC_STATICW,SS_BLACKRECT,244);
    log = child(WC_LISTVIEWW, LVS_REPORT | LVS_SHOWSELALWAYS, 241);
    styleList(log);
    results=child(WC_LISTVIEWW,LVS_REPORT|LVS_OWNERDATA|LVS_SHOWSELALWAYS|LVS_SHAREIMAGELISTS|WS_TABSTOP,242);
    styleList(results);
    for (int i=0;i<4;++i) column(results,i,L"",0);
    tooltips=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
        0,0,0,0,hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
    TOOLINFOW info{sizeof(info)};
    info.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
    info.hwnd=hwnd;
    info.uId=reinterpret_cast<UINT_PTR>(hwnd);
    info.lpszText=LPSTR_TEXTCALLBACKW;
    SendMessageW(tooltips,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&info));
    setMotion();
    for (int i=0;i<int(std::size(taskHeaders));++i)
        column(log,i,tr(taskHeaders[i]),px(i?400:140));
    liveWindows.push_back(this);
    if (liveWindows.size()==1) refreshDrives();
    setFonts();
    applyTheme(theme);
    registerDrops();
    SHChangeNotifyEntry watch{nullptr,TRUE};
    associationWatch=SHChangeNotifyRegister(hwnd,SHCNRF_ShellLevel|SHCNRF_NewDelivery,SHCNE_ASSOCCHANGED,AssociationsChanged,1,&watch);
    renameWatch=SHChangeNotifyRegister(hwnd,SHCNRF_ShellLevel|SHCNRF_NewDelivery,
        SHCNE_RENAMEITEM|SHCNE_RENAMEFOLDER,TagRenamed,1,&watch);
    AddClipboardFormatListener(hwnd);
    syncCutPaths();
    if (restoreStartup) {
        restoreStartup=false;
        const auto chosen=std::ranges::find(spaces,startSpace,&Workspace::name);
        if (!startSpace.empty() && chosen!=spaces.end()) startup.push_back(*chosen);
        if (startup.empty()) loadWindows();
    }
    bool browse=!initial.empty() || (resume && restoreSession());
    if (!startup.empty() && !detached) {
        browse=!startup.back().computer;
        applyWorkspace(std::move(startup.back()));
        startup.pop_back();
    }
    resume=false;
    if (!browse) showTool(Tool::Computer);
    if (browse) {
        if (liveWindows.size()>1) refreshDrives();
        layout();
        for (int side=0;side<=int(dual);++side) start(side);
        focus(active);
    }
    if (!configError.empty()) showError(hwnd, configError);
}

void Window::updateLanguage() {
    properties.reset();
    setFonts();
    const auto headers=[](HWND list,const auto& titles) {
        int i=0;
        for (auto title:titles) {
            LVCOLUMNW col{LVCF_TEXT};
            col.pszText=const_cast<LPWSTR>(tr(title));
            ListView_SetColumn(list,i++,&col);
        }
    };
    headers(log,taskHeaders);
    for (int i=0;i<int(history.size());++i) {
        auto message=history[i].message();
        ListView_SetItemText(log,i,0,message.data());
    }
    for (int i=0;i<2;++i) {
        auto& p=panes[i];
        auto& t=p.current();
        headers(p.list,fileHeaders);
        SendMessageW(p.filter,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(
            t.fast?tr(Text::QueryHint):tr(Text::Filter)));
        if (tool!=Tool::Browse || i>int(dual)) continue;
        if (p.grouped()) {
            p.remember();
            p.rebuild(true);
        }
        if (t.fast) {
            p.remember();
            p.stop(true);
            p.summary.clear();
            p.loading=true;
            queryIndex(i);
            continue;
        }
        const auto empty=t.recursive || !t.filter.empty()?Text::NoMatch:Text::EmptyFolder;
        const auto wait=t.recursive?Text::SearchingFiles:Text::Reading;
        if (p.snapshotOnly) {
            p.summary=wstring(tr(Text::OfflineSnapshot))+tr(Text::Reconnecting);
            SetWindowTextW(p.empty,p.summary.c_str());
        }
        if (!p.failed) SetWindowTextW(p.empty,tr(p.loading?wait:empty));
    }
    if (tool==Tool::Browse && preview) schedulePreview();
    layout();
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

void Window::setFonts() {
    for (auto handle : {font, strong, icons, captionFont, mono, titleFont, symbolSmall}) DeleteObject(handle);
    const auto make = [&](int size, int weight, LPCWSTR family) {
        return CreateFontW(-px(size), 0,0,0, weight, FALSE,FALSE,FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
    };
    const auto dc=GetDC(hwnd);
    const auto installed=[dc](LPCWSTR face) {
        return EnumFontFamiliesW(dc,face,[](const LOGFONTW*,const TEXTMETRICW*,DWORD,LPARAM){return 0;},0)==0;
    };
    LPCWSTR family=L"Segoe UI";
    const auto language=displayLanguage();
    if (language==Language::Simplified)
        family=installed(L"Noto Sans SC")?L"Noto Sans SC":L"DengXian";
    if (language==Language::Traditional && installed(L"Microsoft JhengHei UI"))
        family=L"Microsoft JhengHei UI";
    ReleaseDC(hwnd,dc);
    font = make(15, FW_NORMAL, family);
    strong = make(15, FW_SEMIBOLD, family);
    captionFont = make(13, FW_NORMAL, family);
    icons = make(16, FW_NORMAL, L"Segoe MDL2 Assets");
    mono = make(14, FW_NORMAL, L"Consolas");
    titleFont=make(19,FW_BOLD,family);
    symbolSmall=make(12,FW_NORMAL,L"Segoe MDL2 Assets");
    resetIcons();
    for (auto& p : panes) {
        for (auto control : {p.list, p.address, p.filter, p.empty, ListView_GetHeader(p.list)})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        p.width = 0;
        arrangeView(p);
    }
    SendMessageW(results,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
    SendMessageW(ListView_GetHeader(results),WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
    SendMessageW(log, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(ListView_GetHeader(log),WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
    SendMessageW(previewText, WM_SETFONT, reinterpret_cast<WPARAM>(mono), TRUE);
}

Window::~Window() {
    if (frameWait) UnregisterWaitEx(frameWait,INVALID_HANDLE_VALUE);
    if (frameTimer) CloseHandle(frameTimer);
    clearListFrame();
    releaseReport();
    for (auto& p : panes) {
        if (p.gridImages) ImageList_Destroy(p.gridImages);
        if (p.sizing) p.sizing->cancelled=true;
        if (p.scan) p.scan->cancel();
        p.stopIndex();
    }
    for (auto handle : {font, strong, icons, captionFont, mono, titleFont, symbolSmall}) DeleteObject(handle);
    ImageList_Destroy(images);
}

void Window::layout() {
    RECT r;
    GetClientRect(hwnd, &r);
    const int width = r.right, height = r.bottom;
    const int bottom = height - px(32);
    taskPart=taskFrom+(float(tasks)-taskFrom)*taskMotion.value;
    previewPart=previewFrom+(float(preview)-previewFrom)*previewMotion.value;
    const int end=bottom-int(px(176)*taskPart+.5f);
    if (tool!=Tool::Browse) {
        sidebar={0,0,px(196),height};
        content={sidebar.right,0,width,bottom};
        for (auto& p:panes)
            for (auto control:{p.list,p.empty,p.address,p.filter}) ShowWindow(control,SW_HIDE);
        ShowWindow(log,SW_HIDE);
        ShowWindow(previewText,SW_HIDE);
        layoutTool();
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    ShowWindow(results,SW_HIDE);
    const int left = fullscreen || (dual && width < px(preview ? 1110 : 930)) ? 0 : px(196);
    const int previewSize=std::clamp(px(previewWidth),px(210),std::max(px(210),width-left-px(dual?640:360)));
    const int right=width-int(previewSize*previewPart+.5f);
    sidebar = {0,0,left,height};
    if (!left && sidebarFocus) focus(active);
    content = {left,px(56),right,end};
    previewRect = {right,px(56),right+previewSize,end};
    auto changes=BeginDeferWindowPos(12);
    const auto move=[&](HWND child,int x,int y,int w,int h) {
        RECT previous;
        GetWindowRect(child,&previous);
        MapWindowPoints(nullptr,hwnd,reinterpret_cast<POINT*>(&previous),2);
        const RECT next{x,y,x+w,y+h};
        if (EqualRect(&previous,&next)) return;
        changes=DeferWindowPos(changes,child,nullptr,x,y,w,h,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOREDRAW);
    };
    const int logHeight=bottom-end-px(36);
    if (logHeight>0) {
        move(log,left,end+px(36),width-left,logHeight);
        const int columnWidth=(width-left-px(160))/2;
        if (ListView_GetColumnWidth(log,1)!=columnWidth) {
            ListView_SetColumnWidth(log,1,columnWidth);
            ListView_SetColumnWidth(log,2,columnWidth);
        }
    }
    ShowWindow(log,logHeight>0?SW_SHOWNA:SW_HIDE);
    if (preview) move(mediaHost,right+px(14),px(170),previewSize-px(28),end-px(228));
    if (preview) move(previewText, right+px(16),px(170),previewSize-px(24),end-px(infoPane?186:220));
    if (!preview) ShowWindow(previewText, SW_HIDE);
    const int minPane = std::min(px(308),(right-left)/2);
    const int center = std::clamp(left+(right-left)*split/100,left+minPane,right-minPane);
    for (int i = 0; i < 2; ++i) {
        auto& p = panes[i];
        const bool shown = !i || dual;
        if (shown && !p.addressReady) {
            p.addressReady=true;
            SHAutoComplete(p.address,SHACF_FILESYSTEM|SHACF_AUTOSUGGEST_FORCE_ON|SHACF_AUTOAPPEND_FORCE_ON);
            SetWindowSubclass(p.address,addressProcedure,i,reinterpret_cast<DWORD_PTR>(this));
        }
        ShowWindow(p.list,shown?SW_SHOWNA:SW_HIDE);
        for (auto edit:{p.address,p.filter})
            ShowWindow(edit,shown && (!previewMotion.duration || GetFocus()==edit)?SW_SHOWNA:SW_HIDE);
        if (!shown) {
            ShowWindow(p.empty, SW_HIDE);
            continue;
        }
        const int x = i ? center + px(2) : left;
        const int edge = !i && dual ? center - px(2) : right;
        const int span = edge-x;
        p.area = {x,px(56),edge,end};
        const bool narrow = span < px(535) || p.current().fast;
        const int filterWidth = std::clamp(span/4,px(100),px(240));
        const int nav = px(span < px(535) ? 93 : 153);
        const int row = px(narrow ? 148 : 104);
        p.addressBox = {x+nav,px(104),narrow ? edge-px(12) : edge-filterWidth-px(52),px(138)};
        p.filterBox = {narrow ? x+px(p.current().fast ? 124 : 10) : edge-filterWidth-px(44), row, edge-px(44),row+px(34)};
        const auto a = p.addressBox, f = p.filterBox;
        move(p.address, a.left+px(10), a.top+px(7), a.right-a.left-px(40),px(21));
        move(p.filter, f.left+px(31), f.top+px(7), f.right-f.left-px(56),px(21));
        p.searchBar=p.current().canSaveSearch() && !isRemote(p.current().path);
        const int listY=f.bottom+px(p.searchBar?48:12);
        move(p.list, x+px(8),listY,span-px(16),end-listY);
        move(p.empty, x+px(12),listY+px(63),span-px(24),px(60));
        if (p.width != span) {
            SendMessageW(p.list,WM_SETREDRAW,FALSE,0);
            p.width = span;
            const int available = span-px(36);
            const auto& t=p.current();
            if (t.grid>=5) {
                const int cell=t.grid==7?available:std::min(available,px(t.grid==5?208:288));
                ListView_SetIconSpacing(p.list,cell,p.gridSide+px(15));
            }
            const int date = (t.columns&1) && available>=px(370)?px(165):0;
            const int type = (t.columns&2) && available>=px(610)?px(112):0;
            const int bytes=(t.columns&4)?px(94):0;
            const int parent = (t.searching() || (t.columns&pathColumnBit)) ? std::max(px(180), available/4) : 0;
            const auto previous=p.columns;
            p.columns={0,date,type,bytes,parent,px(165),px(100),px(128),px(102),px(165),px(145),px(145),px(105),
                       px(145),px(180),px(92),px(170),px(110),px(140)};
            for (int j=5;j<columnCount;++j) if (!(t.columns&(1<<(j-2)))) p.columns[j]=0;
            int extra=0;
            for (int j=1;j<columnCount;++j) {
                if (p.columns[j] && t.widths[j]) p.columns[j]=px(t.widths[j]);
                extra+=p.columns[j];
            }
            p.columns[0]=t.widths[0]?px(t.widths[0]):std::max(px(132),available-extra);
            for (int j=0;j<columnCount;++j)
                if ((previous[j] || p.columns[j]) && ListView_GetColumnWidth(p.list,j)!=p.columns[j])
                    ListView_SetColumnWidth(p.list,j,p.columns[j]);
            SendMessageW(p.list,WM_SETREDRAW,TRUE,0);
        }
    }
    if (previewMotion.duration || taskMotion.duration) {
        for (int i=0;i<=int(dual);++i) {
            const auto list=panes[i].list;
            RECT client,box;
            GetClientRect(list,&client);
            GetWindowRect(list,&box);
            const auto dc=GetWindowDC(list);
            fill(dc,{client.right,0,box.right-box.left,box.bottom-box.top},white);
            fill(dc,{0,client.bottom,client.right,box.bottom-box.top},white);
            ReleaseDC(list,dc);
        }
    }
    EndDeferWindowPos(changes);
    if (previewMotion.duration || taskMotion.duration) {
        const RECT dirty{sidebar.right,px(56),width,height};
        RedrawWindow(hwnd,&dirty,nullptr,RDW_ALLCHILDREN|RDW_INVALIDATE);
        return;
    }
    RedrawWindow(hwnd,nullptr,nullptr,RDW_ALLCHILDREN|RDW_INVALIDATE|RDW_ERASE|RDW_FRAME);
}


void Window::refreshBackground() {
    backdropLayout={};
    clearListFrame();
    if (panes[0].list) RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

void Window::paintPaper(HWND child,HDC dc,RECT area) {
    POINT origin{};
    MapWindowPoints(child,hwnd,&origin,1);
    const int width=backdropLayout.right;
    const RECT available{-origin.x,-origin.y,width-origin.x,backdropLayout.bottom-origin.y};
    if (!IntersectRect(&area,&area,&available)) return;
    const int w=area.right-area.left,h=area.bottom-area.top;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),width,-h,1,32,BI_RGB};
    const auto pixels=backdropPixels.data()+(area.top+origin.y)*width;
    StretchDIBits(dc,area.left,area.top,w,h,area.left+origin.x,0,w,h,pixels,&info,DIB_RGB_COLORS,SRCCOPY);
}

void Window::paint(HDC dc) {
    RECT client;
    GetClientRect(hwnd, &client);
    SetBkMode(dc, TRANSPARENT);
    hits.clear();
    const int width=client.right, bottom=client.bottom-px(32);
    const bool has=ListView_GetSelectedCount(pane().list)>0;
    int x=sidebar.right+px(12);
    const int sheet=px(tool==Tool::Browse?98:57);
    const int left=std::min(width,int(sidebar.right)+px(24));
    const int top=wallpaper?int(client.bottom):std::min(int(client.bottom),sheet+px(24));
    const RECT layoutKey{sidebar.right,sheet,width,client.bottom};
    const bool home=tool==Tool::Computer;
    const bool cached=surface && home==backdropHome && EqualRect(&layoutKey,&backdropLayout);
    if (!cached) {
        fill(dc,client,white);
        if (!wallpaper) backdrop(dc,client,left,top);
        if (wallpaper) {
            const int w=wallpaper->width,h=wallpaper->height;
            Gdiplus::Bitmap image(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(wallpaper->pixels.data()));
            const double scale=std::max(double(width)/w,double(client.bottom)/h);
            const int sw=std::max(1,int(width/scale)),sh=std::max(1,int(client.bottom/scale));
            Gdiplus::Graphics g(dc);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            g.DrawImage(&image,Gdiplus::Rect(0,0,width,client.bottom),(w-sw)/2,(h-sh)/2,sw,sh,Gdiplus::UnitPixel);
        }
        {
            Gdiplus::Graphics g(dc);
            const auto tint=[&](int part,int x,int w,int h) {
                const int strength=wallpaper?transparency[part]*65/100:transparency[part];
                Gdiplus::SolidBrush veil(Gdiplus::Color(BYTE(255-strength*255/100),GetRValue(white),GetGValue(white),GetBValue(white)));
                g.FillRectangle(&veil,x,0,w,h);
            };
            tint(0,0,sidebar.right,client.bottom);
            tint(1,sidebar.right,width-sidebar.right,sheet);
        }
        glass(dc,{sidebar.right,sheet,width+px(24),client.bottom+px(24)},Material::Panel);
    }
    if (surface) {
        // 无壁纸时只缓存顶栏和侧栏，有壁纸时各子窗口共用整幅底图。
        if (!cached) {
            const size_t pixels=width*top+left*(client.bottom-top);
            if (backdropPixels.capacity()>pixels*2) vector<RGBQUAD>().swap(backdropPixels);
            backdropPixels.resize(pixels);
            backdropLayout=layoutKey;
            backdropHome=home;
        }
        GdiFlush();
        const int lastRow=cached?bounds.bottom:client.bottom;
        for (int y=cached?bounds.top:0;y<lastRow;++y) {
            const int span=y<top?width:left;
            const int start=y<top?y*width:width*top+(y-top)*left;
            const int end=std::min(span,int(bounds.right));
            auto* row=surface+y*stride;
            if (!cached) {
                std::copy_n(row,span,backdropPixels.data()+start);
                continue;
            }
            if (bounds.left<end)
                std::copy(backdropPixels.data()+start+bounds.left,backdropPixels.data()+start+end,row+bounds.left);
            if (span>=bounds.right) continue;
            const int first=std::max(span,int(bounds.left));
            if (!night && !home) {
                std::memset(row+first,255,(bounds.right-first)*sizeof(RGBQUAD));
                continue;
            }
            std::fill(row+first,row+bounds.right,night?RGBQUAD{32,29,28,255}:RGBQUAD{246,245,244,255});
        }
    }
    IntersectClipRect(dc,bounds.left,bounds.top,bounds.right,bounds.bottom);
    if (tool==Tool::Browse) {
        const int end=width-px(142);
        const int span=end-sidebar.right;
        const bool tight=span<px(750);
        const bool tiny=span<px(525);
        const int step=px(tiny?29:tight?34:36);
        const int createWidth=px(tiny?32:tight?38:80);
        button(dc,{x,px(9),x+createWidth,px(47)},NewMenu,active,0,L"\uE710",tight?L"":tr(Text::New),false,!pane().snapshotOnly);
        x+=createWidth+px(8);
        glass(dc,{x,px(9),x+6*step,px(47)},Material::Glass);
        const auto edit=[&](Command cmd,LPCWSTR icon,bool enabled) {
            button(dc,{x+px(1),px(11),x+step-px(1),px(45)},cmd,active,0,icon,L"",false,enabled);
            x+=step;
        };
        edit(Cut,L"\uE8C6",has);
        edit(Copy,L"\uE8C8",has);
        edit(Paste,L"\uE77F",!pane().snapshotOnly);
        edit(Rename,L"\uE8AC",has);
        edit(Recycle,L"\uE74D",has);
        edit(More,L"\uE712",true);
        x+=px(8);
        const bool iconsOnly=span<px(860);
        const int slot=px(tiny?31:iconsOnly?40:92);
        const int previewSlot=iconsOnly?slot:px(114);
        const int searchSpan=px(span<px(610)?36:134);
        const int groupX=end-2*slot-previewSlot;
        const int searchX=groupX-px(8)-searchSpan;
        if (dual && searchX-x>=px(152)) {
            button(dc,{x,px(9),x+px(144),px(47)},CopyAcross,active,0,
                active?L"\uE72B":L"\uE72A",tr(active?Text::FromRight:Text::FromLeft),false,has && !panes[1-active].snapshotOnly);
        }
        glass(dc,{searchX,px(9),searchX+searchSpan,px(47)},Material::Glass);
        button(dc,{searchX,px(9),searchX+searchSpan,px(47)},Fast,active,0,L"\uE721",span<px(610)?L"":tr(Text::QuickSearch),tab().fast);
        x=groupX;
        glass(dc,{x,px(9),end,px(47)},Material::Glass);
        const auto mode=[&](Command cmd,LPCWSTR icon,LPCWSTR name,bool selected) {
            const int size=cmd==Preview?previewSlot:slot;
            button(dc,{x+px(2),px(10),x+size-px(2),px(46)},cmd,active,0,icon,iconsOnly?L"":name,selected);
            x+=size;
        };
        mode(Dual,L"\uE89F",tr(Text::Split),dual);
        mode(Preview,L"\uE8A1",tr(Text::Preview),preview);
        mode(Tasks,L"\uE9D5",tr(Text::Tasks),tasks);
    }
    if (sidebar.right) drawSidebar(dc);
    drawFrame(dc,width);
    if (tool!=Tool::Browse) return drawTool(dc);
    for (int i = 0; i <= int(dual); ++i) {
        auto& p = panes[i];
        const auto r = p.area;
        const int count = static_cast<int>(p.tabs.size());
        const int fit = std::max(1,int(r.right-r.left-px(80))/px(126));
        const int startIndex=std::max(0,p.index-fit+1);
        const bool resizing=tabSizeMotion.duration && tabSide==i && tabChange>=startIndex && tabChange<startIndex+fit;
        const float phase=resizing?1-tabSizeMotion.value:0;
        const int previousCount=std::max(1,count+(closingTab?1:-1));
        const int available=r.right-r.left-px(80);
        const int oldWidth=std::min(px(192),available/std::min(fit,previousCount));
        const int finalWidth=std::min(px(192),available/std::min(fit,count));
        const int tabWidth=finalWidth+int((oldWidth-finalWidth)*phase);
        const int gap=int((closingTab?oldWidth:tabWidth)*phase);
        const auto slot=[&](int j) {
            const int change=closingTab && j>=tabChange?gap:!closingTab && j>tabChange?-gap:0;
            return r.left+px(12)+(j-startIndex)*tabWidth+change;
        };
        const auto shift=[&](int j,int target) {
            if (target<0) return 0;
            if (j>dragIndex && j<=target) return -tabWidth;
            if (j<dragIndex && j>=target) return tabWidth;
            return 0;
        };
        const bool reorder=moving && drag==SwitchTab && dragSide==i && dragTarget>=0;
        const auto offset=[&](int j) {
            if (!reorder) return 0;
            if (j==dragIndex) return (dragTarget-j)*tabWidth;
            const int previous=shift(j,dragPrevious);
            return previous+int((shift(j,dragTarget)-previous)*dragMotion.value);
        };
        const int position=slot(p.index)+offset(p.index);
        const auto slotWidth=[&](int j) {
            return !closingTab && j==tabChange?std::max(px(12),tabWidth-gap):tabWidth;
        };
        RECT lens{position,px(59),position+slotWidth(p.index)-px(3),px(93)};
        if (tabMotion.duration && motionSide==i && tabFrom>=startIndex && tabFrom<startIndex+fit) {
            OffsetRect(&lens,int((tabFrom-p.index)*tabWidth*(1-tabMotion.value)),0);
            const float stretch=std::max(0.f,4*tabMotion.value*(1-tabMotion.value));
            InflateRect(&lens,int(px(11)*stretch),-int(px(2)*stretch));
        }
        if (lens.right-lens.left>px(16)) glass(dc,lens,active==i?Material::Glass:Material::Input);
        if (resizing && closingTab && gap>px(24)) {
            const int startX=slot(tabChange)-gap;
            label(dc,{startX+px(8),px(60),startX+gap-px(8),px(94)},closingName,font,muted);
        }
        for (int j = startIndex; j < std::min(count,startIndex+fit); ++j) {
            x=slot(j)+offset(j);
            const int span=slotWidth(j);
            if (span<px(40)) continue;
            RECT box{x,px(59),x+span-px(3),px(94)};
            const auto& t = p.tabs[j];
            const auto& path=t.suspended && j!=p.index?t.suspended->location.path:t.path;
            const auto name=path.has_filename()?path.filename().wstring():path.wstring();
            const auto icon=t.suspended?L"\uE711":t.pinned?L"\uE840":t.searching()?L"\uE721":L"\uE8B7";
            button(dc,{x+px(2),px(62),box.right-px(t.pinned?2:28),px(92)},SwitchTab,i,j,icon,name);
            if (!t.pinned) button(dc,{box.right-px(28),px(65),box.right-px(4),px(89)},CloseTab,i,j,L"\uE711",L"");
            if (reorder) {
                for (int k=0;k<(t.pinned?1:2);++k)
                    OffsetRect(&hits[hits.size()-1-k].rect,-offset(j),0);
            }
        }
        x=slot(std::min(count,startIndex+fit));
        button(dc,{x,px(61),x+px(32),px(93)},NewTab,i,0,L"\uE710",L"");
        if (count>fit) button(dc,{x+px(32),px(61),x+px(64),px(93)},TabMenu,i,0,L"\uE70D",L"");
        x = r.left+px(3);
        const auto nav = [&](Command cmd,LPCWSTR icon,bool enabled) {
            button(dc,{x,px(106),x+px(29),px(136)},cmd,i,0,icon,L"",false,enabled);
            x+=px(30);
        };
        nav(Back,L"\uE72B",!p.current().previous.empty() || p.current().searching());
        if (p.width>=px(535)) nav(Forward,L"\uE72A",!p.current().next.empty());
        nav(History,L"\uE70D",!addresses.empty() || !p.current().previous.empty() || !p.current().next.empty());
        nav(Up,L"\uE74A",true);
        if (p.width>=px(535)) nav(Refresh,L"\uE72C",true);
        const auto a=p.addressBox, f=p.filterBox;
        if (GetFocus()==p.address) glass(dc,{a.left-1,a.top-1,a.right+1,a.bottom+1},Material::Focus,focusMotion.value);
        glass(dc,a,Material::Input);
        if (pathMotion.duration && pathSide==i)
            glass(dc,a,Material::Focus,1-pathMotion.value);
        const bool pinned = pinAt(p.current().path)!=pins.end();
        button(dc,{a.right-px(31),a.top+px(3),a.right-px(3),a.bottom-px(3)},Pin,i,0,
               pinned?L"\uE735":L"\uE734",L"",pinned);
        const auto& current=p.current();
        if (current.fast) {
            const auto scope=current.scope>1 ? wstring(1,wchar_t(current.scope))+tr(Text::DriveSuffix) :
                             current.scope==1 ? tr(Text::LocalDisk) : tr(Text::Current);
            button(dc,{r.left+px(10),f.top,f.left-px(6),f.bottom},Scope,i,0,L"\uE70D",scope,true);
        }
        if (GetFocus()==p.filter) glass(dc,{f.left-1,f.top-1,f.right+1,f.bottom+1},Material::Focus,focusMotion.value);
        glass(dc,f,Material::Input);
        if (previewMotion.duration) {
            // 同一帧合成输入框与相邻图标，避免原生子窗口在下一帧才覆盖图标旧位置。
            for (auto edit:{p.address,p.filter}) {
                if (GetFocus()==edit) continue;
                RECT box;
                GetWindowRect(edit,&box);
                MapWindowPoints(nullptr,hwnd,reinterpret_cast<POINT*>(&box),2);
                const int saved=SaveDC(dc);
                IntersectClipRect(dc,box.left,box.top,box.right,box.bottom);
                SetViewportOrgEx(dc,box.left,box.top,nullptr);
                SendMessageW(edit,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT|PRF_ERASEBKGND);
                RestoreDC(dc,saved);
            }
        }
        label(dc,{f.left,f.top,f.left+px(32),f.bottom},current.fast?L"\uE721":L"\uE71C",icons,muted,DT_CENTER);
        if (!current.filter.empty() || current.searching())
            button(dc,{f.right-px(26),f.top+px(4),f.right-px(2),f.bottom-px(4)},ClearFilter,i,0,L"\uE711",L"");
        button(dc,{f.right+px(3),f.top,r.right-px(5),f.bottom},current.fast?SearchHelp:Search,i,0,
               current.fast?L"\uE897":L"\uE721",L"",current.recursive);
        if (p.searchBar) {
            const int y=f.bottom+px(6);
            const int rightEdge=r.right-px(12);
            int nextX=r.left+px(12);
            const int saveWidth=p.width<px(535)?px(38):px(128);
            const int limit=rightEdge-saveWidth-px(6);
            const auto chip=[&](const wstring& text,Command action,int index=0) {
                if (text.empty() || nextX+px(56)>limit) return;
                SIZE size{};
                SelectObject(dc,captionFont);
                GetTextExtentPoint32W(dc,text.c_str(),int(text.size()),&size);
                const bool removable=index>0 || action==EditColumnFilter;
                const int pad=px(removable?39:24);
                RECT box{nextX,y,std::min(limit,nextX+std::min(px(165),int(size.cx))+pad),y+px(30)};
                glass(dc,box,Material::Input);
                nextX=box.right+px(6);
                if (removable) {
                    const RECT remove{box.right-px(25),box.top,box.right,box.bottom};
                    hits.push_back({remove,ClearCriterion,i,action==EditColumnFilter?index+10:index,true});
                    label(dc,remove,L"\uE711",symbolSmall,PtInRect(&remove,pointer)?ink:muted,DT_CENTER);
                    box.right=remove.left;
                }
                hits.push_back({box,action,i,index,true});
                box.left+=px(10);
                box.right-=px(removable?1:10);
                label(dc,box,text,captionFont,ink,DT_CENTER);
            };
            if (current.fast) chip(tr(Text::QuickSearch),Scope);
            if (current.recursive) {
                chip(tr(current.query.flat?Text::FlatFiles:Text::Advanced),current.query.flat?FlatFiles:Search);
                const auto& query=current.query;
                chip(query.name,Search,1);
                if (!query.extensions.empty()) chip(wstring(tr(Text::Extension))+L" · "+query.extensions,Search,2);
                if (query.minimum) chip(L"≥ "+formatSize(query.minimum),Search,3);
                if (query.maximum) chip(L"≤ "+formatSize(query.maximum),Search,4);
                if (query.days) chip(to_wstring(query.days)+L" "+tr(Text::Days),Search,5);
                if (!query.content.empty()) chip(wstring(tr(Text::FileContent))+L" · "+query.content,Search,6);
            }
            if (!current.searching()) chip(tr(Text::Current),ListOnly);
            for (const auto& [column,rule]:current.filters) {
                const auto text=wstring(tr(fileHeaders[column]))+L" · "+rule.value;
                chip(text,EditColumnFilter,column);
            }
            if (!current.recursive) chip(L"+ "+wstring(tr(Text::Advanced)),Search);
            const RECT save{rightEdge-saveWidth,y,rightEdge,y+px(30)};
            glass(dc,save,Material::Input);
            button(dc,save,SaveSearch,i,0,L"\uE74E",saveWidth>px(40)?tr(Text::SaveSearch):L"");
        }
        if (dual) {
            const float part=active==i?paneMotion.value:1-paneMotion.value;
            const int half=int((a.right-a.left-px(24))*part/2);
            const int mid=(a.left+a.right)/2;
            if (half>0) fill(dc,{mid-half,a.bottom-px(2),mid+half,a.bottom},selectionTint());
        }
        if ((networkRequest && networkRequest->side==i) ||
            (p.loading && !current.searching() && (IsWindowVisible(p.empty) || (p.list==enteringList && previousList.dc && !reveal.duration)))) {
            const int span=a.right-a.left-px(28);
            const double progress=animate?std::abs(std::fmod(animationTime()/680,2.)-1):.5;
            const int startX=a.left+px(14)+int(progress*span*.70);
            fill(dc,{startX,a.bottom-px(2),startX+span*3/10,a.bottom},selectionTint());
        }
    }
    if (dual) {
        RECT bar{panes[0].area.right,content.top,panes[1].area.left,content.bottom};
        fill(dc,{bar.left,std::max(bar.top,LONG(sheet+px(8))),bar.right,bar.bottom},line);
        if (drag==Splitter || PtInRect(&bar,pointer)) {
            const int y=(bar.top+bar.bottom)/2;
            fill(dc,{bar.left,y-px(24),bar.right,y+px(24)},selectionTint());
        }
        hits.push_back({bar,Splitter,active,0,true});
    }
    if (previewPart>0) {
        const auto r = previewRect;
        RECT bar{r.left,r.top,r.left+px(4),r.bottom};
        fill(dc,{bar.left,std::max(bar.top,LONG(sheet+px(8))),bar.right,bar.bottom},line);
        hits.push_back({bar,PreviewSplitter,active,0,true});
        const int center=(r.left+r.right-px(28))/2;
        const RECT first{r.left+px(10),r.top+px(6),center,px(94)};
        const RECT second{center,r.top+px(6),r.right-px(40),px(94)};
        glass(dc,infoPane?second:first,Material::Active);
        label(dc,first,tr(Text::Preview),captionFont,infoPane?muted:ink,DT_CENTER);
        label(dc,second,tr(Text::InfoPane),captionFont,infoPane?ink:muted,DT_CENTER);
        hits.push_back({infoPane?first:second,InfoPane,active,0,true});
        button(dc,{r.right-px(40),r.top+px(7),r.right-px(8),px(93)},Preview,active,0,L"\uE711",L"");
        label(dc,{r.left+px(18),px(100),r.right-px(14),px(133)},previewName,font,ink);
        label(dc,{r.left+px(18),px(133),r.right-px(12),px(157)},previewInfo,captionFont,muted);
        const auto drawImage=[&](HDC target,PreviewData& image) {
            const auto drawPixels=[&](int left,int top,int w,int h) {
                BITMAPINFO info{};
                info.bmiHeader={sizeof(BITMAPINFOHEADER),image.width,-image.height,1,32,BI_RGB};
                SetStretchBltMode(target,HALFTONE);
                StretchDIBits(target,left,top,w,h,0,0,image.width,image.height,image.pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
            };
            if (!image.pages && !image.media) {
                const int sourceW=image.sourceWidth?image.sourceWidth:image.width;
                const int sourceH=image.sourceHeight?image.sourceHeight:image.height;
                const int areaWidth=std::max(1L,r.right-r.left-px(28));
                const int areaHeight=std::max(1L,r.bottom-px(216));
                const int rotatedWidth=quarterTurns%2?sourceH:sourceW;
                const int rotatedHeight=quarterTurns%2?sourceW:sourceH;
                fitScale=std::min({1.,double(areaWidth)/rotatedWidth,double(areaHeight)/rotatedHeight});
                const double zoom=imageScale?imageScale:fitScale;
                const LONG mx=std::max(0,int(rotatedWidth*zoom-areaWidth)/2);
                const LONG my=std::max(0,int(rotatedHeight*zoom-areaHeight)/2);
                pan.x=std::clamp(pan.x,-mx,mx);
                pan.y=std::clamp(pan.y,-my,my);
                const int w=std::max(1,int(sourceW*zoom)),h=std::max(1,int(sourceH*zoom));
                const int x=(r.left+r.right)/2+pan.x,y=px(170)+areaHeight/2+pan.y;
                if (!quarterTurns && !imageScale) return drawPixels(x-w/2,y-h/2,w,h);
                Gdiplus::Bitmap bitmap(image.width,image.height,image.width*4,PixelFormat32bppRGB,
                                       reinterpret_cast<BYTE*>(image.pixels.data()));
                Gdiplus::Graphics graphics(target);
                graphics.SetClip(Gdiplus::Rect(r.left+px(14),px(170),areaWidth,areaHeight));
                graphics.TranslateTransform(float(x),float(y));
                graphics.RotateTransform(float(quarterTurns*90));
                graphics.DrawImage(&bitmap,-w/2,-h/2,w,h);
                return;
            }
            const int controls=(image.pages>1 || image.media)?px(46):0;
            const double scale=std::min({1.,double(r.right-r.left-px(28))/image.width,
                                         double(std::max(1L,r.bottom-px(181)-controls))/image.height});
            const int w=int(image.width*scale),h=int(image.height*scale);
            drawPixels((r.right+r.left-w)/2,px(170),w,h);
        };
        const bool paintImage=bounds.right>r.left && bounds.bottom>px(170);
        if (previousImage && paintImage) drawImage(dc,*previousImage);
        if (detail) {
            std::lock_guard guard(detail->lock);
            const int middle=(r.left+r.right)/2;
            const int yButtons=r.bottom-px(42);
            if (detail->ready && !detail->media && !detail->pages && !detail->pixels.empty()) {
                hits.push_back({{r.left+px(14),px(170),r.right-px(14),yButtons},PanImage,active,0,true});
                button(dc,{middle-px(99),yButtons,middle-px(20),yButtons+px(32)},FitImage,active,0,L"",tr(Text::FitView),!imageScale);
                button(dc,{middle-px(18),yButtons,middle+px(26),yButtons+px(32)},OriginalImage,active,0,L"",L"1:1",imageScale==1.);
                button(dc,{middle+px(28),yButtons,middle+px(99),yButtons+px(32)},RotateImage,active,0,L"",tr(Text::TurnImage));
            }
            if (detail->textFile) {
                button(dc,{middle-px(98),yButtons,middle+px(5),yButtons+px(32)},TextOptions,active,0,L"",tr(Text::PreviewMenu));
                button(dc,{middle+px(7),yButtons,middle+px(98),yButtons+px(32)},FindPreview,active,0,L"\uE721",tr(Text::Find));
            }
            if (detail->pages>1) {
                const int y=r.bottom-px(45);
                button(dc,{middle-px(92),y,middle-px(54),y+px(34)},PreviousPage,active,0,L"\uE76B",L"",false,detail->page>0);
                label(dc,{middle-px(53),y,middle+px(53),y+px(34)},to_wstring(detail->page+1)+L" / "+to_wstring(detail->pages),captionFont,ink,DT_CENTER);
                button(dc,{middle+px(54),y,middle+px(92),y+px(34)},NextPage,active,0,L"\uE76C",L"",false,detail->page+1<detail->pages);
            }
            if (detail->media) {
                RECT playBox{middle-px(66),r.bottom-px(45),middle+px(66),r.bottom-px(10)};
                glass(dc,playBox,Material::Glass);
                button(dc,playBox,PlayMedia,active,0,mediaPlaying?L"\uE769":L"\uE768",tr(mediaPlaying?Text::PauseJob:Text::PlayMedia));
            }
            if (!detail->ready && !previousImage)
                label(dc,{r.left+px(16),px(185),r.right-px(16),px(224)},tr(Text::Reading),captionFont,muted,DT_CENTER);
            if (!detail->pixels.empty() && paintImage && !imageMotion.duration) drawImage(dc,*detail);
            if (paintImage && imageMotion.duration && !detail->pixels.empty()) {
                const int controls=detail->pages==1?0:px(46);
                const RECT box{r.left+px(10),px(170),r.right-px(10),r.bottom-controls};
                HDC layer{};
                const BLENDFUNCTION blend{AC_SRC_OVER,0,BYTE(255*imageMotion.value),0};
                BP_PAINTPARAMS params{sizeof(params),0,nullptr,&blend};
                const auto paint=BeginBufferedPaint(dc,&box,BPBF_COMPATIBLEBITMAP,&params,&layer);
                if (paint) {
                    fill(layer,box,white);
                    drawImage(layer,*detail);
                    EndBufferedPaint(paint,TRUE);
                }
            }
        }
    }
    if (taskPart>0) {
        const int saved=SaveDC(dc);
        IntersectClipRect(dc,content.left,content.bottom,width,bottom);
        const int y=content.bottom;
        fill(dc,{content.left,y,width,y+px(36)},panel);
        wstring taskTitle=tr(Text::TaskCount) + to_wstring(history.size()) + tr(Text::Records);
        const auto running=std::ranges::count(jobs,true,&Job::started);
        const auto waiting=jobs.size()-running;
        if (!jobs.empty()) {
            const auto& job=jobs.front();
            const auto verb=job.action==Cut?tr(Text::Moving):tr(Text::Copying);
            taskTitle=job.action==Recycle?tr(Text::Recycling):verb+job.target.wstring();
            if (job.action==CompressZip) taskTitle=tr(Text::Compressing)+job.target.wstring();
            if (job.action==PermanentDelete) taskTitle=tr(Text::DeleteForever);
            if (job.action==Restore) taskTitle=tr(Text::RestoreItems);
            if (job.action==Shortcut) taskTitle=tr(Text::CreateShortcut);
            if (job.action==Extract) taskTitle=tr(Text::Extracting)+job.target.wstring();
        }
        int right=width-px(86);
        const bool stream=transfer && (jobs.front().action==Copy || jobs.front().action==Cut);
        const bool archive=transfer && (jobs.front().action==CompressZip || jobs.front().action==Extract);
        const bool deleting=transfer && (jobs.front().action==Recycle || jobs.front().action==PermanentDelete);
        if (stream || archive || deleting) {
            {
                std::lock_guard guard(transfer->progressLock);
                if (!transfer->currentFile.empty()) taskTitle=transfer->currentFile+L"    "+taskTitle;
            }
            const bool paused=transfer->paused;
            const bool enabled=!transfer->cancelled;
            button(dc,{right-px(90),y,right,y+px(34)},CancelJob,active,0,L"\uE71A",tr(Text::Cancel),false,enabled);
            right-=px(92);
            const bool canPause=jobs.front().started && (stream || deleting);
            if (canPause) button(dc,{right-px(100),y,right,y+px(34)},PauseJob,active,0,paused?L"\uE768":L"\uE769",
                   tr(paused?Text::ResumeJob:Text::PauseJob),paused,enabled);
            if (canPause) right-=px(106);
            const Bytes total=transfer->total;
            const Bytes size=total?total:transfer->work.load();
            const Bytes done=std::min(size,total?transfer->bytes.load():transfer->completedWork.load());
            wstring info;
            if (size) {
                info=to_wstring(int(100.0*done/size))+L"%";
                const int start=content.left+px(12);
                const int end=width-px(12);
                fill(dc,{start,y+px(33),end,y+px(35)},line);
                fill(dc,{start,y+px(33),start+int(double(end-start)*done/size),y+px(35)},accent);
            }
            if (archive && !size) info=formatSize(transfer->bytes);
            if (stream && rate && total && right-content.left>px(420)) {
                info+=L"    "+formatSize(rate)+L"/s";
                const auto seconds=(total-done)/rate;
                if (seconds) info+=L"    "+wstring(tr(Text::TimeLeft))+to_wstring(seconds/60)+
                    (seconds%60<10?L":0":L":")+to_wstring(seconds%60);
            }
            const auto metrics=std::min(px(archive?90:stream && rate && total && right-content.left>px(420)?275:55),right-int(content.left)-px(16));
            label(dc,{right-metrics,y,right,y+px(33)},info,captionFont,muted,DT_RIGHT);
            right-=metrics+px(10);
            if (stream && total && right-content.left>px(220)) {
                const auto peak=*std::ranges::max_element(speeds);
                if (peak) {
                    const int graphLeft=right-px(96);
                    for (int i=0;i<int(speeds.size());++i) {
                        const int barHeight=int(double(speeds[i])*px(21)/peak);
                        fill(dc,{graphLeft+px(i*2),y+px(27)-barHeight,graphLeft+px(i*2+2),y+px(27)},accent);
                    }
                    right=graphLeft-px(8);
                }
            }
        }
        if (!transfer && ListView_GetSelectedCount(log)==1) {
            const int row=ListView_GetNextItem(log,-1,LVNI_SELECTED);
            if (history[row].retry) {
                taskTitle=tr(history[row].retry->action==Cut?Text::Moving:Text::Copying)+history[row].retry->target.native();
                button(dc,{right-px(158),y,right,y+px(34)},RetryTask,active,row,L"\uE72C",tr(Text::SkipRetryPick));
                right-=px(162);
            }
        }
        if (waiting) taskTitle=to_wstring(waiting)+tr(Text::Queued)+taskTitle;
        if (running>1) taskTitle=to_wstring(running)+tr(Text::RunningJobs)+taskTitle;
        if (right>content.left+px(16))
            label(dc,{content.left+px(16),y,right,y+px(34)},taskTitle,strong,ink);
        button(dc,{width-px(80),y,width-px(36),y+px(36)},QueueMenu,active,0,L"\uE712",L"");
        button(dc,{width-px(34),y,width,y+px(36)},Tasks,active,0,L"\uE711",L"");
        RestoreDC(dc,saved);
    }
    auto& p=pane();
    const bool more=p.limited && !p.loading;
    const int edge=width-px(transfer?218:dual?80:16);
    if (more) button(dc,{edge-px(122),bottom,edge,client.bottom},MoreResults,active,0,L"",tr(Text::MoreResults));
    if (bounds.bottom<=bottom || bounds.right<=sidebar.right) return;
    fill(dc,{sidebar.right,bottom,width,bottom+1},line);
    const auto entries=p.visible.size()-p.groupRows.size();
    wstring status=to_wstring(entries)+tr(entries==1?Text::Item:Text::Items);
    if (!p.current().filters.empty()) status+=wstring(L"    ")+tr(Text::Filtered);
    if (p.loading) status += p.current().searching() ? tr(Text::Searching) : tr(Text::ReadingStatus);
    if (has) {
        const auto count=ListView_GetSelectedCount(p.list);
        status += tr(Text::SelectedStatus) + to_wstring(count) + tr(count==1?Text::Item:Text::Items);
        if (p.counted==int(count) && (!p.incomplete || p.selectionBytes)) {
            status+=L"    ";
            if (p.incomplete) status+=tr(Text::KnownBytes);
            status+=formatSize(p.selectionBytes);
        }
    }
    if (p.scan && (p.current().recursive || p.scan->textQuery) && !p.failed) {
        status+=L"    ";
        if (p.stopped) status+=tr(Text::StoppedInfo);
        status+=tr(Text::Scanned)+to_wstring(p.scanned)+tr(Text::Items);
        if (p.skipped) status+=tr(Text::Skip)+to_wstring(p.skipped)+
            tr(p.scan->textQuery || !p.current().query.content.empty()?Text::Items:Text::Directories);
        if (p.current().recursive && !p.current().query.content.empty()) status+=L"    “"+p.current().query.content+L"”";
    }
    if (p.snapshotOnly) status=p.summary+L"    "+status;
    if (!p.snapshotOnly && !p.summary.empty()) status += L"    " + p.summary;
    if (networkRequest) status=tr(networkRequest->unreachable?Text::ShareSlow:Text::Reading)+wstring(L"  ")+networkRequest->path.native()+L"    Esc";
    label(dc,{sidebar.right+px(16),bottom,edge-(more?px(128):0),client.bottom},status,captionFont,muted);
    wstring right = dual ? (active ? tr(Text::RightPane) : tr(Text::LeftPane)) : L"";
    if (paired) right=tr(Text::PairNav)+wstring(L" · ")+right;
    if (transfer) right = tr(Text::Processing) + to_wstring(transfer->done.load()) + L" / " + to_wstring(jobs.front().sources.size());
    if (transfer && jobs.front().action==CompressZip) right=tr(Text::CreatingZip);
    if (transfer && jobs.front().action==Extract) right=tr(Text::ExtractingFiles);
    label(dc,{width-px(218),bottom,width-px(16),client.bottom},right,captionFont,accent,DT_RIGHT);
}


void Window::setMotion() {
    BOOL enabled=FALSE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0);
    animate=motionLevel && enabled;
    if (!animate && ticking) tick();
    if (!animate && previousList.dc) endListMotion();
}

void Window::switchPane(int side) {
    if (active==side) return;
    networkRequest.reset();
    active=side;
    if (!dual) return;
    play(paneMotion,160);
    for (auto& p:panes) InvalidateRect(p.list,nullptr,FALSE);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::focus(int side) {
    switchPane(side);
    SetFocus(pane().list);
    SetWindowTextW(hwnd,(tab().path.wstring()+L"  —  Wclar").c_str());
    schedulePreview();
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::start(int side, bool rebuildIndex, std::shared_ptr<Scan> previousScan) {
    if (!previousScan && networkRequest && networkRequest->side==side) networkRequest.reset();
    auto& p = panes[side];
    auto& t = p.current();
    if (p.entering && side==active) holdList(p.list);
    if (!p.entering && enteringList==p.list) endListMotion();
    KillTimer(hwnd,10+side);
    KillTimer(hwnd,90+side);
    KillTimer(hwnd,95+side);
    KillTimer(hwnd,40+side);
    KillTimer(hwnd,103+side);
    KillTimer(hwnd,50+side);
    KillTimer(hwnd,56+side);
    KillTimer(hwnd,58+side);
    p.nextExpiry=0;
    if (!t.viewLoaded) {
        const auto known=views.find(t.path);
        if (known!=views.end()) static_cast<FolderView&>(t)=known->second;
        if (known==views.end() && !t.downloads) {
            for (const auto& place:places) {
                if (place.name!=Text::Pictures && place.name!=Text::Music && place.name!=Text::Videos) continue;
                if (place.path.empty() || !under(t.path,place.path)) continue;
                const auto saved=views.find(place.path);
                if (saved!=views.end()) static_cast<FolderView&>(t)=saved->second;
                if (saved==views.end()) {
                    if (place.name!=Text::Music) t.columns|=32;
                    if (place.name!=Text::Pictures) t.columns|=64;
                }
                break;
            }
        }
        t.viewLoaded=true;
        p.width=0;
    }
    vector<Path> roots;
    if (t.fast) {
        if (t.scope==0) roots.push_back(t.path);
        if (t.scope==1) roots=fixedRoots();
        if (t.scope>1) roots.emplace_back(wstring(1,wchar_t(t.scope))+L":\\");
    }
    const bool reuse=t.fast && p.engine && p.engine->exclusions==indexExclusions && p.engine->matches(roots);
    const bool keepForBack=p.engine && !t.searching() && !t.previous.empty() && t.previous.back().fast;
    KillTimer(hwnd,70+side);
    // 只保留一层目录的索引，短时间内后退时无需重新装载或遍历。
    if (keepForBack) SetTimer(hwnd,70+side,15000,nullptr);
    p.stop(reuse || keepForBack);
    arrangeView(p);
    p.summary.clear();
    p.loading = true;
    if (p.snapshotOnly) {
        p.snapshotOnly=false;
        EnableWindow(p.list,TRUE);
    }
    syncing = true;
    ++crumbGeneration;
    p.crumbs.clear();
    p.arrows.clear();
    p.hotCrumb=-1;
    SetWindowTextW(p.address,t.path.c_str());
    SetWindowTextW(p.filter,t.fast?t.expression.c_str():t.filter.c_str());
    SendMessageW(p.filter,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(
        t.fast?tr(Text::QueryHint):tr(Text::Filter)));
    syncing = false;
    SetWindowTextW(p.empty,t.searching() ? tr(Text::SearchingFiles) : tr(Text::Reading));
    ShowWindow(p.empty,t.searching()?SW_SHOWNA:SW_HIDE);
    if (!t.searching()) SetTimer(hwnd,40+side,140,nullptr);
    if (!p.width || p.searchBar!=(t.canSaveSearch() && !isRemote(t.path)) || bool(p.columns[4]) != (t.searching() || (t.columns&pathColumnBit)) || t.fast || p.filterBox.top==px(148)) {
        p.width = 0;
        layout();
    }
    std::array<int,columnCount> positions{};
    ListView_GetColumnOrderArray(p.list,columnCount,positions.data());
    if (positions!=t.positions) ListView_SetColumnOrderArray(p.list,columnCount,t.positions.data());
    InvalidateRect(ListView_GetHeader(p.list),nullptr,FALSE);
    for (int i=0; i<columnCount; ++i) {
        HDITEMW item{HDI_FORMAT};
        const auto header = ListView_GetHeader(p.list);
        Header_GetItem(header,i,&item);
        const auto previous=item.fmt;
        item.fmt |= HDF_SPLITBUTTON;
        item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i==t.sort) item.fmt |= t.descending ? HDF_SORTDOWN : HDF_SORTUP;
        if (item.fmt!=previous) Header_SetItem(header,i,&item);
    }
    if (t.fast) {
        if (!reuse) p.engine=FastSearch::acquire(data/L"Index",std::move(roots),indexExclusions);
        queryIndex(side,rebuildIndex);
    }
    if (!t.fast) {
        prepareScan(p);
        if (previousScan && !t.recursive && sizeMode!=SizeMode::Off) {
            std::lock_guard guard(previousScan->lock);
            if (previousScan->pendingWatch && !previousScan->overflow && previousScan->changes.empty()) {
                p.scan->pendingWatch=std::move(previousScan->pendingWatch);
                p.scan->opened=previousScan->opened;
            }
        }
        if (isRemote(t.path)) std::thread(remoteDirectory,hwnd,side,p.scan,t.path,hidden,t.sort,t.descending).detach();
        if (!t.recursive && !isRemote(t.path) && (PathIsUNCW(t.path.c_str()) || PathIsNetworkPathW(t.path.c_str())))
            SetTimer(hwnd,103+side,400,nullptr);
        if (!isRemote(t.path)) std::thread(readDirectory,hwnd,side,p.scan,t.path,hidden,t.sort,t.descending,t.recursive,t.query,t.downloads).detach();
    }
    if (side==active) {
        SetWindowTextW(hwnd,(t.path.wstring()+L"  —  Wclar").c_str());
        schedulePreview();
    }
    InvalidateRect(hwnd,nullptr,FALSE);
}


void Pane::updateSizeRows() {
    auto& tab=current();
    if (loading || !scan || tab.searching()) return;
    const bool regroup=tab.filters.contains(3) || (grouped() && tab.group==4);
    if (!regroup && tab.sort!=3) return;
    vector<const Entry*> folders;
    if (tab.sort==3) {
        for (auto row:order) {
            if (!row->directory()) continue;
            auto& entry=*const_cast<Entry*>(row);
            entry.size=scan->folderBytes(entry);
            folders.push_back(row);
        }
        sortRows(folders,3,tab.descending,scan->cancelled);
        if (!regroup && std::equal(folders.begin(),folders.end(),order.begin())) return;
    }
    remember();
    if (!firstVisible()) tab.top.clear();
    std::copy(folders.begin(),folders.end(),order.begin());
    rebuild(true);
    InvalidateRect(GetParent(list),nullptr,FALSE);
}

void Window::scheduleSizes(int side,bool viewChanged) {
    auto& p=panes[side];
    if (p.snapshotOnly || isRemote(p.current().path)) return;
    if (tool!=Tool::Browse || !p.scan || p.loading || p.current().searching() || sizeMode==SizeMode::Off) return;
    if (viewChanged && p.scan->localSizes) SetTimer(hwnd,58+side,80,nullptr);
    if (sizeMode!=SizeMode::Manual) SetTimer(hwnd,50+side,500,nullptr);
}

void Window::measureSizes(int side,SizeWork work) {
    auto& p=panes[side];
    const bool manual=work==SizeWork::Manual;
    const bool checking=work==SizeWork::CheckCache;
    if (tool!=Tool::Browse || !p.scan || p.snapshotOnly || p.current().searching() ||
        sizeMode==SizeMode::Off || IsIconic(hwnd)) return;
    if (!manual && (p.loading || transfer || p.current().grid)) return;
    if (checking && !p.scan->localSizes) return;
    if (work==SizeWork::Automatic && sizeMode==SizeMode::Manual) return;
    if (p.sizing && !p.sizing->ready && !p.sizing->cancelled) {
        if (checking) {
            if (p.current().filters.contains(3) && !p.scan->checkedSizeFilter) SetTimer(hwnd,58+side,250,nullptr);
            return;
        }
        if (!manual) {
            scheduleSizes(side,false);
            return;
        }
        p.sizing->cancelled=true;
    }
    auto job=std::make_shared<Analysis>();
    job->tool=Tool::Browse;
    job->root=p.current().path;
    job->hidden=hidden;
    int hovered=-1;
    const auto reference=p.scan->sizeTime();
    const auto opened=p.scan->localSizes?p.scan->opened:0;
    if (checking && !folderSizes.hasTree) return;
    const auto add=[&](const Entry& entry,int row) {
        if (!entry.canMeasure()) return;
        const bool hot=hoverList==p.list && row==hoverRow;
        if (work==SizeWork::Automatic && sizeMode==SizeMode::Hover && !hot) return;
        const auto path=entry.path();
        const auto total=folderSizes.get(path,hidden);
        if (!manual && total.currentAt(total.partial?GetTickCount64():reference,opened)) return;
        if (hot) hovered=int(job->rows.size());
        job->rows.push_back({path});
    };
    if (manual) {
        for (int i=ListView_GetNextItem(p.list,-1,LVNI_SELECTED);i>=0;i=ListView_GetNextItem(p.list,i,LVNI_SELECTED))
            add(*p.visible[i],i);
    }
    const auto rule=p.current().filters.find(3);
    const bool checkFiltered=checking && rule!=p.current().filters.end() && rule->second.option>4 && !p.scan->checkedSizeFilter;
    if (checkFiltered) {
        p.scan->checkedSizeFilter=true;
        for (const auto entry:p.order)
            if (entry->directory()) add(*entry,-1);
    }
    if (!manual && !checkFiltered) {
        const int first=ListView_GetTopIndex(p.list);
        const int end=std::min(int(p.visible.size()),first+ListView_GetCountPerPage(p.list)+1);
        for (int i=first;i<end;++i) add(*p.visible[i],i);
    }
    if (job->rows.empty()) return;
    p.lastSizeRow=0;
    p.sizing=job;
    p.manualSize=manual;
    p.verifySizes=false;
    folderSizes.submit({job,sizeMode,sizeHdd,sizeNetwork,work,hovered,opened});
    SetTimer(hwnd,52+side,checking?32:220,nullptr);
}

wstring Window::sizeText(Pane& p,const Entry& entry) {
    if (!entry.directory()) return formatSize(entry.size);
    if (sizeMode==SizeMode::Off) return {};
    const auto total=folderSizes.get(entry.path(),hidden);
    if (!total.visibleIn(*p.scan,entry)) return {};
    if (p.scan->network) {
        const auto expiry=total.measured+60000;
        const auto now=GetTickCount64();
        if (expiry>now && (!p.nextExpiry || expiry<p.nextExpiry)) {
            p.nextExpiry=expiry;
            SetTimer(hwnd,56+(&p-panes),UINT(expiry-now),nullptr);
        }
    }
    return formatSize(total.bytes);
}

void Window::resetSizes(bool clear) {
    if (clear) spaceHistory.clear();
    if (clear || sizeMode!=SizeMode::Off) folderSizes.open(data);
    if (clear) folderSizes.clear();
    if (tool!=Tool::Browse) return;
    for (int i=0;i<=int(dual);++i) {
        auto& p=panes[i];
        if (p.sizing) p.sizing->cancelled=true;
        KillTimer(hwnd,50+i);
        if (!p.current().searching() && !clear) refresh(i);
        if (clear) p.updateSizeRows();
        InvalidateRect(p.list,nullptr,FALSE);
    }
}

void Window::refreshTagSearch() {
    if (tool!=Tool::Browse) return;
    for (int side=0;side<=int(dual);++side) {
        const auto& current=panes[side].current();
        if (current.fast && StrStrIW(current.expression.c_str(),L"tag:")) refresh(side);
    }
}

void Window::prepareScan(Pane& p) {
    const auto& t=p.current();
    p.scan=std::make_shared<Scan>();
    auto& scan=*p.scan;
    if (t.searching()) scan.criteria=t;
    if (!t.searching() && !t.filters.empty()) scan.criteria.filters.insert(t.filters.lower_bound(9),t.filters.end());
    scan.hidden=hidden;
    scan.mediaFilter=t.sort==7 || t.sort==8 || t.filters.contains(7) || t.filters.contains(8);
    scan.resultLimit=t.resultLimit;
    if (t.recursive || (t.fast && t.resultLimit>searchPage))
        scan.lookahead=std::min(t.resultLimit,8*searchPage);
    scan.useSizeTotals=sizeMode!=SizeMode::Off;
    if (scan.useSizeTotals && (!t.fast || t.scope==0)) scan.sizeCache=data/L"FolderSize";
}

void Window::queryIndex(int side,bool rebuild) {
    auto& p=panes[side];
    const auto& t=p.current();
    prepareScan(p);
    if (StrStrIW(t.expression.c_str(),L"tag:")) {
        for (const auto& [path,records]:tags) {
            const auto mask=tagMask(path);
            if (mask) p.scan->tagged[lower(path.parent_path().native())][lower(path.filename().native())]=mask;
        }
    }
    SearchRequest request{p.scan,t.expression,t.sort,t.descending,hidden};
    if (request.searchesContent()) {
        if (t.scope) {
            p.loading=false;
            SetWindowTextW(p.empty,tr(Text::ContentScope));
            ShowWindow(p.empty,SW_SHOWNA);
            return;
        }
        p.scan->textQuery=true;
        std::thread(searchContent,hwnd,side,t.path,std::move(request)).detach();
        return;
    }
    p.engine->submit(&p,hwnd,side,std::move(request),rebuild);
}

void Window::refresh(int side) {
    properties.reset();
    auto& p=panes[side];
    if (!p.loading || ListView_GetSelectedCount(p.list)) p.remember();
    const bool keep=p.sizing && (p.manualSize || p.scan->watchingSizes) &&
                    p.sizing->root==p.current().path && p.sizing->hidden==hidden;
    auto measuring=keep?std::move(p.sizing):nullptr;
    start(side,false,p.scan);
    if (measuring) p.sizing=std::move(measuring);
}

void Tab::setPath(Path destination) {
    suspended.reset();
    static const auto downloadsPath=knownFolder(FOLDERID_Downloads);
    path=std::move(destination);
    resultLimit=searchPage;
    filters.clear();
    collapsed.clear();
    const bool isDownloads=!downloadsPath.empty() && !_wcsicmp(path.c_str(),downloadsPath.c_str());
    downloads=isDownloads;
    viewLoaded=false;
    static_cast<FolderView&>(*this)={};
    if (downloads) {
        sort=1;
        descending=true;
        group=2;
    }
}

void Window::navigate(Path path, bool historyStep, Path select) {
    if (path==L"remote:") return connections();
    if (PathIsUNCW(path.c_str()) && !path.has_relative_path()) return openLocation(std::move(path));
    networkRequest.reset();
    auto& t=tab();
    if (!historyStep && (path!=t.path || (t.searching() && !select.empty()))) {
        pane().checkpoint();
    }
    pane().entering=true;
    pane().returning=path==t.path.parent_path();
    pathSide=active;
    play(pathMotion,235);
    t.setPath(std::move(path));
    t.recursive=false;
    t.fast=false;
    t.expression.clear();
    t.filter.clear();
    t.top.clear();
    t.selection.clear();
    if (!select.empty()) t.selection.insert(select.native());
    if (t.sort==4) t.sort=0;
    if (tool!=Tool::Browse) return showTool(Tool::Browse);
    start(active);
    if (paired) followPane();
    focus(active);
}

void Window::followPane() {
    const int side=1-active;
    const auto relative=tab().path.lexically_relative(pairRoot[active]);
    if (relative.empty() || *relative.begin()==L"..") {
        paired=false;
        return;
    }
    auto& other=panes[side];
    const auto target=relative==L"."?pairRoot[side]:pairRoot[side]/relative;
    if (other.current().path==target) return;
    other.checkpoint();
    auto& next=other.current();
    other.returning=target==next.path.parent_path();
    other.entering=true;
    next.setPath(target);
    next.recursive=next.fast=false;
    next.filter.clear();
    next.expression.clear();
    next.selection.clear();
    next.top.clear();
    following[side]=target;
    start(side);
}

void Window::swapPanes() {
    networkRequest.reset();
    endListMotion();
    for (auto& p:panes) {
        p.remember();
        p.stop();
        p.width=0;
        p.renameNew.clear();
    }
    auto& left=panes[0];
    auto& right=panes[1];
    left.tabs.swap(right.tabs);
    left.closed.swap(right.closed);
    std::swap(left.index,right.index);
    std::swap(pairRoot[0],pairRoot[1]);
    std::swap(following[0],following[1]);
    active=1-active;
    split=100-split;
    layout();
    start(0);
    start(1);
    focus(active);
}

void Window::openTab(Path path) {
    if (path==L"remote:") return connections();
    if (PathIsUNCW(path.c_str()) && !path.has_relative_path()) return openLocation(std::move(path));
    if (tool!=Tool::Browse) showTool(Tool::Browse);
    auto& p=pane();
    p.tabs.emplace_back(std::move(path));
    selectTab(int(p.tabs.size())-1,true);
}

void Window::selectTab(int index,bool created) {
    if (pane().tabs[index].suspended) return showError(hwnd,tr(Text::OfflineVolume));
    networkRequest.reset();
    if (pane().index==index && pane().scan) return focus(active);
    paired=false;
    pane().remember();
    const int current=pane().index;
    tabFrom=motionSide==active?current+(tabFrom-current)*(1-tabMotion.value):float(current);
    motionSide=active;
    play(tabMotion,275);
    pane().returning=index<current;
    pane().entering=true;
    tabSizeMotion={};
    if (created) {
        tabChange=index;
        tabSide=active;
        closingTab=false;
        play(tabSizeMotion,190);
    }
    pane().index=index;
    pane().width=0;
    start(active);
    focus(active);
}

void Window::toggleDual() {
    paired=false;
    if (dual) {
        if (networkRequest && networkRequest->side==1) networkRequest.reset();
        panes[1].remember();
        panes[1].stop();
        KillTimer(hwnd,11);
        dual=false;
        focus(0);
        layout();
        return;
    }
    dual=true;
    panes[1].entering=true;
    layout();
    start(1);
    focus(1);
}

LRESULT Window::notify(NMHDR* header) {
    if (header->hwndFrom==results) return toolNotify(header);
    if (header->code==TTN_GETDISPINFOW && header->hwndFrom==tooltips) {
        reinterpret_cast<NMTTDISPINFOW*>(header)->lpszText=tip.data();
        return 0;
    }
    if (header->code==NM_CUSTOMDRAW) return styleRows(*reinterpret_cast<NMLVCUSTOMDRAW*>(header));
    if (header->hwndFrom==log && header->code==LVN_ITEMCHANGED) {
        const RECT title{content.left,content.bottom,content.right,content.bottom+px(36)};
        InvalidateRect(hwnd,&title,FALSE);
        return 0;
    }
    if (header->hwndFrom==log && header->code==NM_DBLCLK) {
        const int row=reinterpret_cast<NMITEMACTIVATE*>(header)->iItem;
        if (row<0) return 0;
        const auto& result=history[row];
        const auto path=result.actual.empty()?result.source:result.actual;
        if (path.is_absolute()) navigate(path.parent_path(),false,path);
        return 0;
    }
    const int side=header->hwndFrom==panes[1].list;
    auto& p=panes[side];
    if (header->hwndFrom!=p.list || p.rebuilding) return 0;
    switch (header->code) {
    case LVN_GETDISPINFOW: {
        auto& item=reinterpret_cast<NMLVDISPINFOW*>(header)->item;
        if (size_t(item.iItem)>=p.visible.size()) return 0;
        const auto& entry=*p.visible[item.iItem];
        if (!entry.folder) {
            if (item.mask&LVIF_IMAGE) item.iImage=I_IMAGENONE;
            if (item.mask&LVIF_TEXT) lstrcpynW(item.pszText,item.iSubItem?L"":entry.name.c_str(),item.cchTextMax);
            return 0;
        }
        const auto attributes=entry.attributes|(p.snapshotOnly?FILE_ATTRIBUTE_OFFLINE:0);
        if (item.mask & LVIF_IMAGE) item.iImage=p.current().grid?0:rowImage(entry.path(),attributes);
        if (!(item.mask & LVIF_TEXT)) return 0;
        wstring value;
        switch (item.iSubItem) {
        case 0: value=extensions || entry.directory()?entry.name:Path(entry.name).stem().wstring(); break;
        case 1: value=formatTime(entry.modified); break;
        case 2: value=typeName(entry.path(),attributes); break;
        case 3: value=sizeText(p,entry); break;
        case 4: value=entry.folder->wstring(); break;
        case 5:
            if (p.snapshotOnly) value=formatTime(entry.created);
            if (!p.snapshotOnly && p.columns[5]) value=metadataCell(p,entry,5);
            break;
        case 6: value=attributeText(entry.attributes); break;
        default:
            if (!p.snapshotOnly && unsigned(item.iSubItem)<columnCount && p.columns[item.iSubItem]) value=metadataCell(p,entry,item.iSubItem);
            break;
        }
        lstrcpynW(item.pszText,value.c_str(),item.cchTextMax);
        return 0;
    }
    case NM_SETFOCUS: {
        sidebarFocus=false;
        revealTree.clear();
        const bool changed=side!=active;
        switchPane(side);
        SetWindowTextW(hwnd,(tab().path.wstring()+L"  —  Wclar").c_str());
        if (changed || !detail) schedulePreview();
        break;
    }
    case LVN_ENDSCROLL:
        p.restoringResults=false;
        if (p.sizing && !p.manualSize) p.sizing->cancelled=true;
        scheduleSizes(side);
        break;
    case LVN_COLUMNCLICK: {
        focus(side);
        const int columnIndex=reinterpret_cast<NMLISTVIEW*>(header)->iSubItem;
        if (columnIndex<0 || columnIndex>=columnCount) break;
        tab().descending=tab().sort==columnIndex && !tab().descending;
        tab().sort=columnIndex;
        saveView();
        refresh(side);
        break;
    }
    case LVN_BEGINLABELEDITW: {
        const int row=reinterpret_cast<NMLVDISPINFOW*>(header)->item.iItem;
        if (p.loading || p.snapshotOnly || !p.visible[row]->folder) return TRUE;
        switchPane(side);
        beginRename(side,row);
        return !editing;
    }
    case LVN_ENDLABELEDITW:
        finishRename(side,reinterpret_cast<NMLVDISPINFOW*>(header)->item.pszText);
        return FALSE;
    case LVN_BEGINRDRAG:
    case LVN_BEGINDRAG:
        dragSelection(side);
        return 0;
    case NM_DBLCLK:
        if (reinterpret_cast<NMITEMACTIVATE*>(header)->iItem>=0) command(Open);
        break;
    case LVN_ODSTATECHANGED:
    case LVN_ITEMCHANGED:
        p.restoringResults=false;
        if (!p.groupRows.empty()) {
            p.rebuilding=true;
            const auto* changed=reinterpret_cast<NMLISTVIEW*>(header);
            if (header->code==LVN_ITEMCHANGED && changed->iItem>=0) {
                if ((changed->uNewState&LVIS_SELECTED) && !p.visible[changed->iItem]->folder)
                    ListView_SetItemState(p.list,changed->iItem,0,LVIS_SELECTED);
            }
            if (header->code==LVN_ODSTATECHANGED || changed->iItem<0) {
                for (const int row:p.groupRows)
                    if (ListView_GetItemState(p.list,row,LVIS_SELECTED)) ListView_SetItemState(p.list,row,0,LVIS_SELECTED);
            }
            p.rebuilding=false;
        }
        p.countSelection(true);
        if (active==side) schedulePreview();
        break;
    case NM_RCLICK: {
        focus(side);
        POINT pt=reinterpret_cast<NMITEMACTIVATE*>(header)->ptAction;
        ClientToScreen(p.list,&pt);
        menu(pt,true);
        break;
    }
    case LVN_ODFINDITEMW: {
        const auto& find=*reinterpret_cast<NMLVFINDITEMW*>(header);
        if (!(find.lvfi.flags & LVFI_STRING)) return -1;
        for (size_t n=0; n<p.visible.size(); ++n) {
            const int pos=int((find.iStart+n)%p.visible.size());
            if (p.visible[pos]->folder && StrStrIW(p.visible[pos]->name.c_str(),find.lvfi.psz)==p.visible[pos]->name.c_str()) return pos;
        }
        return -1;
    }
    default: return 0;
    }
    InvalidateRect(hwnd,nullptr,FALSE);
    return 0;
}

LRESULT Window::message(UINT msg, WPARAM w, LPARAM l) {
    if (popupMenu && menuMessage(msg,w,l)) return 0;
    const POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_CLIPBOARDUPDATE:
        syncCutPaths();
        return 0;
    case PrepareRename: {
        auto& p=panes[w];
        const auto edit=ListView_GetEditControl(p.list);
        if (!edit) return 0;
        const auto name=inlineName.before.filename();
        SetWindowTextW(edit,name.c_str());
        SendMessageW(edit,EM_SETSEL,0,p.visible[l]->directory()?-1:LPARAM(name.stem().native().size()));
        return 0;
    }
    case RenameDone:
        start(int(w));
        return 0;
    case NetworkReady: networkReady(); return 0;
    case PinsReady: {
        std::unique_ptr<vector<Path>> folders(reinterpret_cast<vector<Path>*>(l));
        if (!closing && !folders->empty()) {
            loadSettings(true);
            const auto before=pins.size();
            for (auto& path:*folders)
                if (pinAt(path)==pins.end()) pins.push_back(std::move(path));
            if (before!=pins.size()) saveSettings(L"pins");
        }
        if (--shellWorkers==0 && closing) DestroyWindow(hwnd);
        return 0;
    }
    case CrumbsReady: {
        std::unique_ptr<CrumbResult> result(reinterpret_cast<CrumbResult*>(l));
        showCrumbs(*result);
        if (--shellWorkers==0 && closing) DestroyWindow(hwnd);
        return 0;
    }
    case TemplatesReady: {
        std::unique_ptr<TemplateList> list(reinterpret_cast<TemplateList*>(l));
        showTemplates(*list);
        if (--shellWorkers==0 && closing) DestroyWindow(hwnd);
        return 0;
    }
    case FileActionDone: {
        std::unique_ptr<wstring> issue(reinterpret_cast<wstring*>(l));
        if (!issue->empty()) showError(hwnd,*issue);
        if (w && tool==Tool::Browse)
            for (int i=0;i<=int(dual);++i) refresh(i);
        if (--shellWorkers==0 && closing) DestroyWindow(hwnd);
        return 0;
    }
    case MetadataReady:
        if (!metadataUpdate) metadataUpdate=SetTimer(hwnd,74,40,nullptr);
        return 0;
    case GridReady:
        if (!gridUpdate) gridUpdate=SetTimer(hwnd,69,32,nullptr);
        return 0;
    case IconsReady:
        applyIcons();
        return 0;
    case TagRenamed: {
        PIDLIST_ABSOLUTE* items{};
        LONG event{};
        const auto change=SHChangeNotification_Lock(reinterpret_cast<HANDLE>(w),DWORD(l),&items,&event);
        if (!change) return 0;
        wchar_t from[MAX_PATH]{},to[MAX_PATH]{};
        const bool renamed=(!tags.empty() || !pins.empty()) && !liveWindows.empty() && liveWindows.front()==this &&
            (event&(SHCNE_RENAMEITEM|SHCNE_RENAMEFOLDER)) &&
            SHGetPathFromIDListW(items[0],from) && SHGetPathFromIDListW(items[1],to);
        SHChangeNotification_Unlock(change);
        if (!renamed) return 0;
        const auto first=tags.lower_bound(from);
        if ((first!=tags.end() && PathIsPrefixW(from,first->first.c_str())) ||
            std::ranges::any_of(pins,[&](const Path& pin){return PathIsPrefixW(from,pin.c_str());})) {
            tagRenames[from]=to;
            scheduleTags();
        }
        return 0;
    }
    case TagsReviewed:
        finishTags();
        return 0;
    case AssociationsChanged:
        resetIcons();
        return 0;
    case WM_QUERYENDSESSION:
        saveWindows(true);
        flushViews();
        return TRUE;
    case WM_DESTROY:
        transferNotice(false);
        saveWindows(false);
        sharing.reset();
        std::erase(liveWindows,this);
        if (!liveWindows.empty() && pendingVolumes) SetTimer(liveWindows.front()->hwnd,81,160,nullptr);
        closeShell();
        flushViews();
        stopMedia();
        RevokeDragDrop(hwnd);
        if (associationWatch) SHChangeNotifyDeregister(associationWatch);
        if (renameWatch) SHChangeNotifyDeregister(renameWatch);
        RemoveClipboardFormatListener(hwnd);
        break;
    case WM_NCHITTEST: {
        POINT cursor=pt;
        ScreenToClient(hwnd,&cursor);
        RECT rect;
        GetClientRect(hwnd,&rect);
        if (!fullscreen && !IsZoomed(hwnd)) {
            const int border=px(6);
            const int corner=px(14);
            if (cursor.y<corner || cursor.y>=rect.bottom-corner) {
                if (cursor.x<corner) return cursor.y<corner?HTTOPLEFT:HTBOTTOMLEFT;
                if (cursor.x>=rect.right-corner) return cursor.y<corner?HTTOPRIGHT:HTBOTTOMRIGHT;
            }
            const bool left=cursor.x<border, right=cursor.x>=rect.right-border;
            if (cursor.y<border) return HTTOP;
            if (cursor.y>=rect.bottom-border) return HTBOTTOM;
            if (left || right) return left?HTLEFT:HTRIGHT;
        }
        const int frame=frameButton(cursor);
        if (frame) return frame;
        if (cursor.y>=px(tool==Tool::Browse?96:56)) return HTCLIENT;
        for (const auto& hit:hits) if (PtInRect(&hit.rect,cursor)) return HTCLIENT;
        return fullscreen?HTCLIENT:HTCAPTION;
    }
    case WM_NCMOUSEMOVE: {
        const int next=w==HTMINBUTTON || w==HTMAXBUTTON || w==HTCLOSE?int(w):0;
        if (next!=frameHover) {
            frameHover=next;
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE|TME_NONCLIENT,hwnd,0};
            TrackMouseEvent(&track);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        if (next) return 0;
        break;
    }
    case WM_NCMOUSELEAVE:
        frameHover=0;
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_NCLBUTTONDBLCLK:
    case WM_NCLBUTTONDOWN:
        if (w!=HTMINBUTTON && w!=HTMAXBUTTON && w!=HTCLOSE) break;
        framePressed=frameHover=int(w);
        SetCapture(hwnd);
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_NCLBUTTONUP:
        if (w==HTMINBUTTON || w==HTMAXBUTTON || w==HTCLOSE) return 0;
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        const auto dc=BeginPaint(hwnd,&ps);
        RECT r;
        GetClientRect(hwnd,&r);
        HDC buffer{};
        BP_PAINTPARAMS options{sizeof(options),BPPF_NOCLIP};
        const auto paintBuffer=BeginBufferedPaint(dc,&r,BPBF_TOPDOWNDIB,&options,&buffer);
        bounds=r;
        surface=nullptr;
        if (paintBuffer) GetBufferedPaintBits(paintBuffer,&surface,&stride);
        if (surface && !IsRectEmpty(&ps.rcPaint)) {
            RECT dirty=ps.rcPaint;
            InflateRect(&dirty,px(24),px(24));
            IntersectRect(&bounds,&r,&dirty);
        }
        const auto canvas=paintBuffer?buffer:dc;
        paint(canvas);
        if (!fullscreen && !IsZoomed(hwnd)) glass(canvas,r,Material::Frame);
        if (paintBuffer) EndBufferedPaint(paintBuffer,TRUE);
        surface=nullptr;
        EndPaint(hwnd,&ps);
        if (tool==Tool::Browse && (previewMotion.duration || taskMotion.duration)) {
            for (int i=0;i<=int(dual);++i)
                RedrawWindow(panes[i].list,nullptr,nullptr,RDW_UPDATENOW|RDW_ALLCHILDREN);
        }
        return 0;
    }
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize={px(760),px(550)};
        return 0;
    case WM_ENTERSIZEMOVE:
        if (launchMotion.duration) finishLaunch();
        break;
    case WM_DPICHANGED: {
        if (launchMotion.duration) finishLaunch();
        dpi=HIWORD(w);
        setFonts();
        const auto r=*reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETTINGCHANGE: {
        if (!theme) applyTheme(theme);
        if (preference()==Language::System && syncWindowsLanguage()) updateWindowsLanguage();
        setMotion();
        break;
    }
    case WM_SIZE:
        if (launchMotion.duration) finishLaunch();
        if (w==SIZE_MINIMIZED) trimImages(true);
        if (w==SIZE_MINIMIZED)
            for (auto& p:panes) if (p.sizing && !p.manualSize) p.sizing->cancelled=true;
        if (w!=SIZE_MINIMIZED && log) {
            if (!fullscreen) clipFrame(hwnd,hwnd);
            layout();
        }
        return 0;
    case ViewChanged:
        if (tool==Tool::Browse && w<=WPARAM(dual)) refresh(int(w));
        return 0;
    case SettingsChanged:
        if (!popupMenu && !moving && !closing) loadSettings(true);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w)==WA_INACTIVE) flushViews();
        if (LOWORD(w)!=WA_INACTIVE && !popupMenu) {
            loadSettings(true);
            if (std::ranges::any_of(drives,[](const Drive& d){return d.volume->ready && d.volume->locked;}))
                refreshDrives(true);
            scheduleTags();
        }
        break;
    case WM_SETFOCUS:
        if (sidebarFocus) return 0;
        if (tool!=Tool::Computer && tool!=Tool::Shell) SetFocus(tool==Tool::Browse?pane().list:results);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        auto color=msg==WM_CTLCOLORSTATIC?muted:ink;
        for (auto& p:panes) {
            if (p.empty!=reinterpret_cast<HWND>(l) || p.list!=enteringList || !reveal.duration) continue;
            const float fade=1-reveal.value;
            const auto shade=BYTE(98+157*fade);
            color=RGB(shade,shade,shade);
        }
        SetTextColor(reinterpret_cast<HDC>(w),color);
        if (wallpaper && backdropLayout.right && msg==WM_CTLCOLORSTATIC) {
            const auto child=reinterpret_cast<HWND>(l);
            const auto dc=reinterpret_cast<HDC>(w);
            RECT area;
            GetClientRect(child,&area);
            paintPaper(child,dc,area);
            SetBkMode(dc,TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
        }
        SetBkColor(reinterpret_cast<HDC>(w),white);
        SetDCBrushColor(reinterpret_cast<HDC>(w),white);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_XBUTTONUP:
        if (tool==Tool::Browse) {
            command(GET_XBUTTON_WPARAM(w)==XBUTTON1?Back:Forward);
            return TRUE;
        }
        if (tool==Tool::Shell && GET_XBUTTON_WPARAM(w)==XBUTTON1) shellCommand(ShellBack);
        if (tool==Tool::Shell && shellPage!=RecyclePage && GET_XBUTTON_WPARAM(w)==XBUTTON2)
            browser->BrowseToIDList(nullptr,SBSP_NAVIGATEFORWARD);
        return TRUE;
    case WM_MBUTTONUP:
        for (const auto& hit:hits) {
            if (!hit.enabled || !PtInRect(&hit.rect,pt)) continue;
            if (hit.command==SwitchTab || hit.command==CloseTab) {
                focus(hit.side);
                command(CloseTab,hit.index);
                return 0;
            }
            if (hit.command==Place) {
                const auto i=size_t(hit.index);
                const auto& path=i<places.size()?places[i].path:pins[i-places.size()];
                if (i>=places.size() && pinUnavailable(path)) {showError(hwnd,tr(Text::OfflineVolume));return 0;}
                openTab(path);
                return 0;
            }
            if (hit.command==DriveOpen) {openTab(drives[hit.index].path);return 0;}
            if (hit.command==TreeOpen) {openTab(tree[hit.index].path);return 0;}
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (sidebarFocus || cardCursor>=0) {
            sidebarFocus=false;
            cardCursor=-1;
            revealTree.clear();
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        ++crumbGeneration;
        if (previewMotion.duration && tool==Tool::Browse) {
            for (int i=0;i<=int(dual);++i) {
                for (auto edit:{panes[i].address,panes[i].filter}) {
                    POINT local=pt;
                    MapWindowPoints(hwnd,edit,&local,1);
                    RECT area;
                    GetClientRect(edit,&area);
                    if (!PtInRect(&area,local)) continue;
                    ShowWindow(edit,SW_SHOWNA);
                    return SendMessageW(edit,msg,w,MAKELPARAM(local.x,local.y));
                }
            }
        }
        for (const auto hit:hits) {
            if (!PtInRect(&hit.rect,pt) || !hit.enabled) continue;
            if (hit.command==SwitchTab || (hit.command==Place && hit.index>=int(places.size()))) {
                drag=hit.command;
                dragIndex=hit.index;
                dragSide=hit.side;
                dragStart=pt;
                dragTarget=-1;
                moving=false;
                SetCapture(hwnd);
                return 0;
            }
            if (hit.command==Splitter || hit.command==PreviewSplitter || hit.command==PanImage) {
                dragStart=pt;
                drag=hit.command;
                SetCapture(hwnd);
                return 0;
            }
            pressBox=hit.rect;
            play(pressMotion,160);
            if (hit.command==PlayMedia) {
                if (detail) toggleMedia();
                return 0;
            }
            if (hit.command==PreviousPage || hit.command==NextPage) {
                if (!detail) return 0;
                std::unique_lock guard(detail->lock);
                if (!detail->ready || !detail->pages) return 0;
                previewPage=hit.command==PreviousPage?detail->page-1:detail->page+1;
                guard.unlock();
                showPreview();
                return 0;
            }
            if (tool==Tool::Browse && hit.command<FitImage && hit.command!=PauseJob && hit.command!=CancelJob && hit.command!=QueueMenu)
                focus(hit.side);
            command(hit.command,hit.command==Fast?-1:hit.index);
            return 0;
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (framePressed) {
            const int next=frameButton(pt);
            if (frameHover!=next) InvalidateRect(hwnd,nullptr,FALSE);
            frameHover=next;
            return 0;
        }
        if (drag==PanImage) {
            pan.x+=pt.x-dragStart.x;
            pan.y+=pt.y-dragStart.y;
            dragStart=pt;
            InvalidateRect(hwnd,&previewRect,FALSE);
            return 0;
        }
        if (drag==SwitchTab || drag==Place) {
            if (!moving && abs(pt.x-dragStart.x)+abs(pt.y-dragStart.y)<px(6)) return 0;
            moving=true;
            const int lastTarget=dragTarget;
            dragTarget=-1;
            for (const auto& hit:hits) {
                if (hit.side!=dragSide || !PtInRect(&hit.rect,pt)) continue;
                if (hit.command==drag || (drag==SwitchTab && hit.command==CloseTab)) dragTarget=hit.index;
            }
            if (drag==SwitchTab && dragTarget!=lastTarget) {
                dragPrevious=lastTarget;
                play(dragMotion,140);
            }
            SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
            InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        }
        if (drag) {
            if (drag==Splitter) split=std::clamp(int((pt.x-content.left)*100/(content.right-content.left)),35,65);
            if (drag==PreviewSplitter) previewWidth=std::clamp(MulDiv(previewRect.right-pt.x,96,dpi),210,600);
            layout();
            return 0;
        }
        if (tool==Tool::Computer || pt.y<px(150) || pt.x<sidebar.right || pointer.y<px(150) || pointer.x<sidebar.right) {
            const int reach=px(126);
            RECT dirty{std::min(pt.x,pointer.x)-reach,std::min(pt.y,pointer.y)-reach,
                       std::max(pt.x,pointer.x)+reach,std::max(pt.y,pointer.y)+reach};
            InvalidateRect(hwnd,&dirty,FALSE);
        }
        pointer=pt;
        int next=-1;
        for (int i=0; i<int(hits.size()); ++i)
            if (PtInRect(&hits[i].rect,pt) && hits[i].enabled) {next=i; break;}
        if (next>=0) {
            const auto cmd=hits[next].command;
            SetCursor(LoadCursorW(nullptr,cmd==Splitter || cmd==PreviewSplitter?IDC_SIZEWE:IDC_HAND));
        }
        if (next!=hover) {
            if (size_t(previousHover)<hits.size()) InvalidateRect(hwnd,&hits[previousHover].rect,FALSE);
            previousHover=hover;
            hover=next;
            play(hoverMotion,110);
            hint(next<0?ShowTool:hits[next].command);
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&track);
            for (int index:{previousHover,hover})
                if (size_t(index)<hits.size()) InvalidateRect(hwnd,&hits[index].rect,FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        pointer={-1000,-1000};
        previousHover=hover;
        hover=-1;
        play(hoverMotion,115);
        hint(ShowTool);
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (framePressed) {
            const int button=framePressed;
            ReleaseCapture();
            if (frameButton(pt)!=button) return 0;
            if (fullscreen && button==HTMAXBUTTON) {command(FullScreen);return 0;}
            const int action=button==HTCLOSE?SC_CLOSE:button==HTMINBUTTON?SC_MINIMIZE:
                IsZoomed(hwnd)?SC_RESTORE:SC_MAXIMIZE;
            PostMessageW(hwnd,WM_SYSCOMMAND,action,0);
            return 0;
        }
        if (drag==SwitchTab || drag==Place) {finishDrag(pt);return 0;}
        if (drag==PanImage) {ReleaseCapture();return 0;}
        if (drag) {ReleaseCapture(); schedulePreview();}
        return 0;
    case WM_CAPTURECHANGED:
        moving=false;
        framePressed=frameHover=drag=0;
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_MOUSEHWHEEL:
    case WM_MOUSEWHEEL: {
        POINT cursor=pt;
        ScreenToClient(hwnd,&cursor);
        if (msg==WM_MOUSEWHEEL && tool==Tool::Browse && preview && !infoPane && PtInRect(&previewRect,cursor)) {
            zoomPreview(std::pow(1.2,GET_WHEEL_DELTA_WPARAM(w)/double(WHEEL_DELTA)),cursor);
            return 0;
        }
        if (tool==Tool::Browse && cursor.x>=sidebar.right && cursor.x<content.right &&
            cursor.y>=px(56) && cursor.y<px(98)) {
            const int side=dual && cursor.x>=panes[1].area.left;
            auto& p=panes[side];
            p.tabWheel+=(msg==WM_MOUSEHWHEEL?1:-1)*GET_WHEEL_DELTA_WPARAM(w);
            const int index=std::clamp(p.index+p.tabWheel/WHEEL_DELTA,0,int(p.tabs.size())-1);
            p.tabWheel%=WHEEL_DELTA;
            if (index!=p.index) {
                switchPane(side);
                selectTab(index);
            }
            return 0;
        }
        if (msg==WM_MOUSEHWHEEL) break;
        if (tool==Tool::Browse) {
            for (int i=0;i<=int(dual);++i) {
                const auto& p=panes[i];
                if (!p.snapshotOnly) continue;
                RECT box;
                GetWindowRect(p.list,&box);
                if (!PtInRect(&box,pt)) continue;
                ListView_Scroll(p.list,0,-MulDiv(GET_WHEEL_DELTA_WPARAM(w),px(108),WHEEL_DELTA));
                return 0;
            }
        }
        const bool inTree=PtInRect(&sidebar,cursor);
        if (!inTree && tool!=Tool::Computer) break;
        if (!inTree) cardCursor=-1;
        auto& offset=inTree?scroll:computerScroll;
        const int origin=scrollMotion.duration && scrollTree==inTree?scrollTo:offset;
        scrollTree=inTree;
        scrollFrom=offset;
        scrollTo=std::clamp(origin-MulDiv(GET_WHEEL_DELTA_WPARAM(w),px(54),WHEEL_DELTA),0,inTree?maxScroll:computerMaxScroll);
        play(scrollMotion,abs(GET_WHEEL_DELTA_WPARAM(w))<WHEEL_DELTA?65:145);
        if (!animate) offset=scrollTo;
        previousHover=hover=-1;
        hint(ShowTool);
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    }
    case WM_COMMAND: {
        const int id=LOWORD(w);
        if (syncing || id<210 || id>221) break;
        const int side=id%10;
        auto& p=panes[side];
        if (HIWORD(w)==EN_SETFOCUS) {
            sidebarFocus=false;
            revealTree.clear();
            if (previewMotion.duration) ShowWindow(reinterpret_cast<HWND>(l),SW_SHOWNA);
            play(focusMotion,150);
            switchPane(side);
            schedulePreview();
        }
        if (HIWORD(w)==EN_CHANGE && id>=220) p.current().suspended.reset();
        if (HIWORD(w)==EN_CHANGE && id>=220 && p.current().fast) {
            auto& current=p.current();
            current.expression=controlText(p.filter);
            current.resultLimit=searchPage;
            current.selection.clear();
            current.top.clear();
            const bool hadSelection=ListView_GetSelectedCount(p.list)>0;
            p.stop(true);
            p.loading=true;
            p.summary.clear();
            ShowWindow(p.empty,SW_HIDE);
            queryIndex(side);
            if (preview) schedulePreview();
            if (hadSelection || preview || !p.loading) InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        }
        if (HIWORD(w)==EN_CHANGE && id>=220) {
            p.remember();
            p.current().filter=controlText(p.filter);
            if (p.searchBar!=p.current().canSaveSearch() && !isRemote(p.current().path)) layout();
            p.current().top.clear();
            if (p.current().recursive && (p.limited || p.loading || !p.scan->criteria.filter.empty())) {
                p.current().resultLimit=searchPage;
                SetTimer(hwnd,90+side,280,nullptr);
            }
            if (!p.failed && !p.loading)
                SetWindowTextW(p.empty,!p.current().filter.empty() || p.current().recursive ? tr(Text::NoMatch) : tr(Text::EmptyFolder));
            p.rebuild(true);
            scheduleSizes(side);
            schedulePreview();
        }
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    }
    case WM_NOTIFY: return notify(reinterpret_cast<NMHDR*>(l));
    case DirectoryReady:
        if (panes[w].scan) {
            auto& p=panes[w];
            if (ListView_GetEditControl(p.list)) {
                SetTimer(hwnd,95+w,100,nullptr);
                return 0;
            }
            const auto hadSelection=ListView_GetSelectedCount(p.list)>0;
            p.consume();
            if (p.list==hoverList) trackRow(p.list,listPointer);
            if (!p.loading && !following[w].empty()) {
                const bool missing=paired && p.failed && p.current().path==following[w];
                following[w].clear();
                if (missing && !p.current().previous.empty()) {
                    paired=false;
                    auto& t=p.current();
                    static_cast<Location&>(t)=std::move(t.previous.back());
                    t.previous.pop_back();
                    p.width=0;
                    start(int(w));
                    showError(hwnd,tr(Text::PairOff));
                    return 0;
                }
            }
            if (!p.loading && !p.renameNew.empty()) {
                const auto path=std::move(p.renameNew);
                p.renameNew.clear();
                const int row=ListView_GetNextItem(p.list,-1,LVNI_SELECTED);
                if (int(w)==active && row>=0 && p.visible[row]->path()==path) {
                    p.entering=false;
                    if (p.list==enteringList) endListMotion();
                    ListView_EnsureVisible(p.list,row,FALSE);
                    ListView_EditLabel(p.list,row);
                }
            }
            if (!p.loading) {
                scheduleSizes(int(w),false);
                KillTimer(hwnd,58+w);
                if (p.scan->localSizes) measureSizes(int(w),SizeWork::CheckCache);
            }
            if (!p.visible.empty() || !p.loading) {
                KillTimer(hwnd,40+w);
                InvalidateRect(hwnd,&p.addressBox,FALSE);
                if (p.entering && (!dual || int(w)==active)) enterList(p.list,p.returning);
                if (p.entering && dual && int(w)!=active && enteringList==p.list) endListMotion();
                p.entering=false;
                p.returning=false;
            }
            if (preview && int(w)==active && !p.loading) schedulePreview();
            RECT status;
            GetClientRect(hwnd,&status);
            status.top=status.bottom-px(32);
            status.left=sidebar.right;
            InvalidateRect(hwnd,&status,FALSE);
            if (!p.loading && (hadSelection || p.snapshotOnly || ListView_GetSelectedCount(p.list))) {
                const RECT toolbar{sidebar.right,0,content.right,px(56)};
                InvalidateRect(hwnd,&toolbar,FALSE);
            }
        }
        return 0;
    case WM_RBUTTONUP:
        for (const auto hit:hits) {
            if ((hit.command==SwitchTab || hit.command==CloseTab) && PtInRect(&hit.rect,pt)) {
                focus(hit.side);
                menuTab=hit.index;
                const bool pinned=pane().tabs[menuTab].pinned;
                Popup popup;
                popup.add(1,tr(pinned?Text::UnpinTab:Text::PinTab),L"\uE840");
                const auto& tabs=pane().tabs;
                if (!tabs[menuTab].suspended) {
                    popup.add(3,tr(Text::DuplicateTab),L"\uE8C8");
                    if (tabs.size()>1 || dual) popup.add(6,tr(Text::MoveToWindow),L"\uE8A7");
                }
                popup.divider();
                if (!pinned) popup.add(2,tr(Text::Close),L"\uE711",L"Ctrl+W");
                const auto movable=[](const Tab& item){return !item.pinned;};
                const bool right=std::any_of(tabs.begin()+menuTab+1,tabs.end(),movable);
                if (right || std::any_of(tabs.begin(),tabs.begin()+menuTab,movable))
                    popup.add(4,tr(Text::CloseOthers),L"\uE74D");
                if (right) popup.add(5,tr(Text::CloseRight),L"\uE76C");
                POINT screen=pt;
                ClientToScreen(hwnd,&screen);
                openMenu(std::move(popup),screen,TabActions);
                return 0;
            }
            if ((hit.command==Back || hit.command==Forward) && PtInRect(&hit.rect,pt)) {
                focus(hit.side);
                command(History);
                return 0;
            }
            if (!PtInRect(&hit.rect,pt)) continue;
            POINT screen=pt;
            ClientToScreen(hwnd,&screen);
            const bool extended=GetKeyState(VK_SHIFT)<0;
            const auto i=size_t(hit.index);
            if (hit.command==Place) {
                const auto& path=i<places.size()?places[i].path:pins[i-places.size()];
                if (extended) sidebarMenu(path,screen,true);
                if (!extended) quickMenu(path,screen);
                return 0;
            }
            if (hit.command==TreeOpen) {
                if (extended) sidebarMenu(tree[i].path,screen,true);
                if (!extended) quickMenu(tree[i].path,screen);
                return 0;
            }
            if (hit.command!=DriveOpen) continue;
            if (extended) sidebarMenu(drives[i].path,screen,true);
            if (!extended) driveMenu(drives[i].path,screen);
            return 0;
        }
        break;
    case WM_DEVICECHANGE:
        if (liveWindows.empty() || liveWindows.front()!=this) return TRUE;
        if (w==DBT_DEVICEARRIVAL || w==DBT_DEVICEREMOVECOMPLETE || w==DBT_DEVNODES_CHANGED) {
            const auto info=reinterpret_cast<const DEV_BROADCAST_HDR*>(l);
            if (info && info->dbch_devicetype==DBT_DEVTYP_VOLUME && info->dbch_size>=sizeof(DEV_BROADCAST_VOLUME)) {
                const auto mask=reinterpret_cast<const DEV_BROADCAST_VOLUME*>(l)->dbcv_unitmask;
                pendingVolumes|=mask;
                if (w==DBT_DEVICEREMOVECOMPLETE) {
                    removedVolumes|=mask;
                    for (int i=0;i<26;++i) {
                        if (!(mask&(1u<<i))) continue;
                        const Path root=wstring(1,wchar_t(L'A'+i))+L":\\";
                        for (auto peer:liveWindows) peer->disconnectTasks(root);
                    }
                }
            }
            SetTimer(hwnd,81,160,nullptr);
        }
        return TRUE;
    case DriveReady:
        if (ejecting.empty()) resumeDrives();
        scheduleTags();
        if (tool==Tool::Tags && !tags.empty()) beginReport(tab().path);
        if (!tags.empty()) for (auto& p:panes) InvalidateRect(p.list,nullptr,FALSE);
        if (!launchMotion.duration || tool!=Tool::Computer) InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case BranchReady:
        insertBranches();
        return 0;
    case FolderChanged:
    case DirectoryChanged:
        if (panes[w].scan) {
            auto& p=panes[w];
            if (!tags.empty() || !pinIDs.empty()) {
                const auto& folder=panes[w].current().path;
                const auto first=tags.lower_bound(folder/L"");
                const auto pin=pinIDs.lower_bound(folder/L"");
                if ((first!=tags.end() && PathIsPrefixW(folder.c_str(),first->first.c_str())) ||
                    (pin!=pinIDs.end() && PathIsPrefixW(folder.c_str(),pin->first.c_str()))) scheduleTags();
            }
            if (msg==DirectoryChanged) SetTimer(hwnd,10+w,240,nullptr);
            if (msg==FolderChanged) {
                if (p.sizing && p.manualSize && !p.scan->network) p.verifySizes=true;
                SetTimer(hwnd,54+w,120,nullptr);
            }
        }
        return 0;
    case AnimationFrame:
        tick();
        return 0;
    case WM_TIMER:
        if (w==102) {trimImages(false);return 0;}
        if (w==105) {
            KillTimer(hwnd,w);
            if (networkRequest) std::thread([request=networkRequest,window=hwnd] {
                if (!request->ready && smbUnreachable(request->path)) {
                    request->unreachable=true;
                    PostMessageW(window,NetworkReady,0,0);
                }
            }).detach();
            return 0;
        }
        if (w==103 || w==104) {
            KillTimer(hwnd,w);
            const auto side=int(w)-103;
            auto& p=panes[side];
            if (!p.scan || !p.loading || !p.visible.empty()) return 0;
            std::thread([scan=p.scan,path=p.current().path,window=hwnd,side] {
                if (smbUnreachable(path) && !scan->stopSearch) {
                    scan->unreachable=true;
                    PostMessageW(window,DirectoryReady,side,0);
                }
            }).detach();
            return 0;
        }
        if (w==95 || w==96) {
            KillTimer(hwnd,w);
            PostMessageW(hwnd,DirectoryReady,w-95,0);
            return 0;
        }
        if (w==94) {
            if (!networkRequest || !animate) KillTimer(hwnd,w);
            if (networkRequest) InvalidateRect(hwnd,&panes[networkRequest->side].addressBox,FALSE);
            return 0;
        }
        if (w==92 || w==93) {
            KillTimer(hwnd,w);
            auto& p=panes[w-92];
            if (p.gridSide && !p.groupRows.empty() && p.gridColumns()!=p.groupColumns) {
                p.remember();
                p.rebuild(true);
            }
            return 0;
        }
        if (w==90 || w==91) {
            KillTimer(hwnd,w);
            const int side=int(w)-90;
            if (tool==Tool::Browse && side<=int(dual) && panes[side].current().recursive)
                start(side);
            return 0;
        }
        if (w==83) {
            KillTimer(hwnd,w);
            reviewTags();
            return 0;
        }
        if (w==82) {
            KillTimer(hwnd,w);
            refreshDrives(true);
            return 0;
        }
        if (w==81) {
            KillTimer(hwnd,w);
            const auto mask=pendingVolumes;
            pendingVolumes=0;
            refreshDrives(false,mask);
            return 0;
        }
        if (w==77 || w==78) {
            KillTimer(hwnd,w);
            auto& p=panes[w-77];
            ListView_GetColumnOrderArray(p.list,columnCount,p.current().positions.data());
            saveView(&p);
            return 0;
        }
        if (w==75 || w==76) {panes[w-75].countSelection(false);return 0;}
        if (w==74) {
            metadataUpdate=0;
            KillTimer(hwnd,w);
            for (auto& p:panes)
                if (!p.gridSide && (p.current().columns&lazyColumns)) InvalidateRect(p.list,nullptr,FALSE);
            return 0;
        }
        if (w==72) {pollShell();return 0;}
        if (w==73) {flushViews();return 0;}
        if (w==70 || w==71) {
            KillTimer(hwnd,w);
            auto& p=panes[w-70];
            if (!p.current().fast) p.stopIndex();
            return 0;
        }
        if (w==69) {
            KillTimer(hwnd,w);
            gridUpdate=0;
            clearListFrame();
            for (auto& p:panes) if (p.gridSide && !p.scrolling) InvalidateRect(p.list,nullptr,FALSE);
            return 0;
        }
        if (w==68 && transfer) {
            transferProgress();
            if (transfer->paused || transfer->cancelled) return 0;
            const auto now=GetTickCount64();
            const auto bytes=transfer->bytes.load();
            const auto elapsed=now-sampleTime;
            if (elapsed>=500) {
                rate=bytes>=sampledBytes?(bytes-sampledBytes)*1000/elapsed:0;
                std::shift_left(speeds.begin(),speeds.end(),1);
                speeds.back()=rate;
                sampledBytes=bytes;
                sampleTime=now;
            }
            if (tool!=Tool::Browse) return 0;
            if (revealTransfer && !tasks) command(Tasks);
            RECT area;
            GetClientRect(hwnd,&area);
            area.left=content.left;
            area.top=content.bottom;
            InvalidateRect(hwnd,&area,FALSE);
            return 0;
        }
        if (w==67) {checkMedia();return 0;}
        if (w==64 || w==65) {
            KillTimer(hwnd,w);
            auto& p=panes[w-64];
            p.scrolling=false;
            InvalidateRect(p.list,nullptr,FALSE);
            return 0;
        }
        if (w==61) {syncCutPaths();return 0;}
        if (w==62) {updateCutClipboard();return 0;}
        if (w==56 || w==57) {
            KillTimer(hwnd,w);
            const int side=int(w)-56;
            auto& p=panes[side];
            p.nextExpiry=0;
            p.updateSizeRows();
            InvalidateRect(p.list,nullptr,FALSE);
            if (sizeNetwork) scheduleSizes(side);
            return 0;
        }
        if (w==54 || w==55) {
            KillTimer(hwnd,w);
            const auto side=int(w)-54;
            auto& p=panes[side];
            if (!p.scan) return 0;
            ChangedPaths changes;
            bool overflow;
            {
                std::lock_guard guard(p.scan->lock);
                changes.swap(p.scan->changes);
                overflow=p.scan->overflow;
                p.scan->overflow=false;
            }
            if (!overflow && changes.empty()) return 0;
            invalidateIcons(overflow?nullptr:&changes);
            const bool wholeFolder=overflow || changes.size()>32;
            if (wholeFolder) folderSizes.invalidate(p.current().path);
            if (!wholeFolder)
                for (const auto& path:changes) folderSizes.invalidate(path);
            if (p.sizing && !p.manualSize && !p.sizing->checked.load()) p.sizing->cancelled=true;
            p.updateSizeRows();
            InvalidateRect(p.list,nullptr,FALSE);
            scheduleSizes(side,false);
            return 0;
        }
        if (w==58 || w==59) {
            KillTimer(hwnd,w);
            measureSizes(int(w)-58,SizeWork::CheckCache);
            return 0;
        }
        if (w==50 || w==51) {
            KillTimer(hwnd,w);
            measureSizes(int(w)-50,SizeWork::Automatic);
            return 0;
        }
        if (w==52 || w==53) {
            auto& p=panes[w-52];
            const bool finished=!p.sizing || p.sizing->cancelled || p.sizing->ready;
            if (!finished) {
                const auto row=p.sizing->checked.load();
                if (row==p.lastSizeRow) return 0;
                p.lastSizeRow=row;
            }
            if (finished && p.sizing && p.verifySizes && !p.sizing->cancelled) {
                // A directory notification can arrive between the manual measurement and its first paint.
                {
                    std::lock_guard guard(p.scan->lock);
                    if (p.scan->overflow || !p.scan->changes.empty()) return 0;
                }
                auto verify=std::make_shared<Analysis>();
                verify->tool=Tool::Browse;
                verify->root=p.sizing->root;
                verify->hidden=hidden;
                for (const auto& row:p.sizing->rows) {
                    const auto total=folderSizes.get(row.path,hidden);
                    if (total.measured<=1) verify->rows.push_back({row.path});
                }
                p.verifySizes=false;
                if (!verify->rows.empty()) {
                    p.sizing=verify;
                    p.manualSize=false;
                    folderSizes.submit({verify,sizeMode,sizeHdd,sizeNetwork,SizeWork::VerifyManual,-1});
                    return 0;
                }
            }
            if (finished && !p.sizing) {
                KillTimer(hwnd,w);
                return 0;
            }
            if (finished) {
                if (folderSizes.linksChanged.exchange(false)) {
                    for (auto peer:liveWindows)
                        for (int i=0;i<=int(peer->dual);++i) peer->scheduleSizes(i,false);
                }
                if (p.manualSize) scheduleSizes(int(w)-52,false);
                KillTimer(hwnd,w);
                p.sizing.reset();
                if (ListView_GetSelectedCount(p.list)) p.countSelection(true);
                p.updateSizeRows();
            }
            RECT column;
            if (ListView_GetSubItemRect(p.list,ListView_GetTopIndex(p.list),3,LVIR_BOUNDS,&column)) {
                RECT client;
                GetClientRect(p.list,&client);
                column.bottom=client.bottom;
                InvalidateRect(p.list,&column,FALSE);
            }
            return 0;
        }
        if (w==40 || w==41) {
            KillTimer(hwnd,w);
            auto& p=panes[w-40];
            if (tool==Tool::Browse && (dual || w==40) && p.loading && p.visible.empty()) {
                if (!IsWindowVisible(p.empty) && !(p.list==enteringList && previousList.dc)) ShowWindow(p.empty,SW_SHOWNA);
                InvalidateRect(hwnd,&p.addressBox,FALSE);
                if (animate) SetTimer(hwnd,w,32,nullptr);
            }
            return 0;
        }
        if (w==30) {
            if (!scanning) return 0;
            if (tool==Tool::Space) {
                updateSpace();
                return 0;
            }
            if (report->ready) {
                KillTimer(hwnd,30);
                scanning=false;
                displayRows();
            }
            InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        }
        if (w==31) {
            tick();
            return 0;
        }
        if (w==101) {transferNotice(false);return 0;}
        if (editing) return 0;
        KillTimer(hwnd,w);
        if (w==20 && preview) showPreview();
        if ((w==10 || w==11) && tool==Tool::Browse) refresh(int(w)-10);
        return 0;
    case PreviewReady:
        if (detail) {
            std::lock_guard guard(detail->lock);
            if (!detail->ready) return 0;
            if (previousImage && !detail->pixels.empty() && animate) play(imageMotion,145);
            if (!imageMotion.duration) previousImage.reset();
            SendMessageW(previewText,WM_SETFONT,reinterpret_cast<WPARAM>(infoPane?font:mono),FALSE);
            updatePreviewText();
            ShowWindow(previewText,detail->pixels.empty() && !detail->media?SW_SHOWNA:SW_HIDE);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        return 0;
    case TransferProgress: InvalidateRect(hwnd,nullptr,FALSE); return 0;
    case PlanReady:
        for (auto window:liveWindows) window->runNext();
        return 0;
    case TransferReady: finishJob(unsigned(w)); return 0;
    case WM_DROPFILES: drop(reinterpret_cast<HDROP>(w)); return 0;
    case WM_CLOSE:
        if (transfer) {
            MessageBoxW(hwnd,tr(Text::Busy),L"Wclar",MB_OK);
            return 0;
        }
        if (shellWorkers) {
            closing=true;
            popupMenu.reset();
            if (GetCapture()==hwnd) ReleaseCapture();
            ShowWindow(hwnd,SW_HIDE);
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd,msg,w,l);
}
