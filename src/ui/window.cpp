#include "glass.h"
#include <windowsx.h>
#include <dbt.h>
#include <uxtheme.h>
#include <objidl.h>
#include <gdiplus.h>

namespace {
LRESULT CALLBACK addressProcedure(HWND edit,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(edit,addressProcedure,id);
    if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS) InvalidateRect(edit,nullptr,TRUE);
    if (GetFocus()==edit || (msg!=WM_PAINT && msg!=WM_PRINTCLIENT))
        return DefSubclassProc(edit,msg,w,l);
    auto& window=*reinterpret_cast<Window*>(data);
    PAINTSTRUCT paint{};
    const auto dc=msg==WM_PAINT?BeginPaint(edit,&paint):reinterpret_cast<HDC>(w);
    RECT box;
    GetClientRect(edit,&box);
    const int saved=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    fill(dc,box,white);
    label(dc,box,controlText(edit),window.font,ink,DT_PATH_ELLIPSIS);
    RestoreDC(dc,saved);
    if (msg==WM_PAINT) EndPaint(edit,&paint);
    return 0;
}

}

int fileImage(LPCWSTR extension) {
    static const wchar_t* types[] = {L".txt.md.log.ini.csv.json.xml.", L".doc.docx.rtf.",
        L".xls.xlsx.ods.", L".pdf.ppt.pptx.", L".png.jpg.jpeg.gif.bmp.webp.ico.svg.",
        L".zip.rar.7z.tar.gz.", L".cpp.h.hpp.py.js.ts.html.css.rs.go.", L".exe.msi.bat.cmd.lnk."};
    if (!*extension) return 1;
    const auto suffix = lower(extension) + L".";
    for (int i = 0; i < ARRAYSIZE(types); ++i)
        if (wcsstr(types[i], suffix.c_str())) return i + 2;
    return 1;
}

namespace {
HIMAGELIST makeImages(int size, int height) {
    const int width=size+size/3;
    const auto list = ImageList_Create(width, height, ILC_COLOR32, 10, 0);
    using namespace Gdiplus;
    constexpr DWORD colors[] = {0xfff5aa2d, 0xff84919e, 0xff6399bb, 0xff507fd6, 0xff38a17c,
                                0xffea6857, 0xff9067cb, 0xffbc8940, 0xff398ea1, 0xff6f8398};
    for (int i=0;i<ARRAYSIZE(colors);++i) {
        Gdiplus::Bitmap bitmap(width, height, PixelFormat32bppARGB);
        Gdiplus::Graphics g(&bitmap);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.TranslateTransform(0, (height - size) / 2.f);
        g.ScaleTransform(size / 20.f, size / 20.f);
        SolidBrush body{Color(colors[i])};
        if (!i) {
            GraphicsPath back;
            back.AddArc(1.f,2.5f,3.f,3.f,180,90);
            back.AddLine(2.5f,2.5f,7.f,2.5f);
            back.AddBezier(7.f,2.5f,8.f,2.5f,9.f,4.6f,10.f,4.6f);
            back.AddArc(16.f,4.6f,3.f,3.f,270,90);
            back.AddLine(19.f,6.1f,19.f,15.f);
            back.AddLine(19.f,15.f,1.f,15.f);
            back.CloseFigure();
            g.FillPath(&body,&back);
            SolidBrush pages(Color(0xfffff9e6));
            g.FillRectangle(&pages,2.4f,5.9f,15.2f,5.f);
            GraphicsPath face;
            face.AddArc(.7f,7.f,3.2f,3.2f,180,90);
            face.AddArc(16.1f,7.f,3.2f,3.2f,270,90);
            face.AddArc(16.1f,14.1f,3.2f,3.2f,0,90);
            face.AddArc(.7f,14.1f,3.2f,3.2f,90,90);
            face.CloseFigure();
            LinearGradientBrush cover(PointF(10,6),PointF(10,18),Color(0xffffe695),Color(0xffffba36));
            Pen edge(Color(0x88db8b18),.65f);
            Pen glint(Color(0xbffffbe0),.8f);
            g.FillPath(&cover,&face);
            g.DrawPath(&edge,&face);
            g.DrawLine(&glint,2.3f,7.6f,17.6f,7.6f);
        }
        if (i) {
            const Point page[]{{3,2},{12,2},{17,7},{17,18},{3,18}};
            LinearGradientBrush paper(Point(3,2),Point(16,19),Color(0xffffffff),Color(0xffeef1f5));
            Pen edge(Color(0xffacb4bd),.85f);
            edge.SetLineJoin(LineJoinRound);
            g.FillPolygon(&paper,page,ARRAYSIZE(page));
            g.DrawPolygon(&edge,page,ARRAYSIZE(page));
            const Point corner[]{{12,2},{12,7},{17,7}};
            SolidBrush fold(Color(0xffc7cfd9));
            g.FillPolygon(&fold,corner,3);
            g.FillRectangle(&body,5.5f,9.5f,9.f,1.6f);
            g.FillRectangle(&body,5.5f,13.f,6.f,1.6f);
        }
        HBITMAP image{};
        bitmap.GetHBITMAP(Gdiplus::Color(0U), &image);
        ImageList_Add(list, image, nullptr);
        DeleteObject(image);
    }
    return list;
}
}

vector<Path> Pane::selected() const {
    vector<Path> result;
    for (int i = ListView_GetNextItem(list, -1, LVNI_SELECTED); i >= 0; i = ListView_GetNextItem(list, i, LVNI_SELECTED))
        result.push_back(visible[i]->path());
    return result;
}

void Pane::remember() {
    auto& tab = current();
    tab.selection.clear();
    for (auto& path : selected()) tab.selection.insert(path.native());
    const int top = ListView_GetTopIndex(list);
    tab.top = top < static_cast<int>(visible.size()) ? visible[top]->path() : Path{};
}

void Pane::stop(bool keepIndex) {
    if (engine && !keepIndex) {
        engine->stopping=true;
        SetEvent(engine->wake);
        engine.reset();
    }
    if (scan) scan->cancel();
    rebuilding = true;
    ListView_SetItemCount(list, 0);
    visible.clear();
    order.clear();
    scan.reset();
    rebuilding = false;
    loading = false;
}

void Pane::rebuild(bool restore) {
    rebuilding = true;
    auto& tab = current();
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    visible.clear();
    for (const auto item : order)
        if (tab.filter.empty() || StrStrIW(item->name.c_str(), tab.filter.c_str())) visible.push_back(item);
    ListView_SetItemCountEx(list, static_cast<int>(visible.size()), LVSICF_NOSCROLL);
    int top = -1, first = -1;
    if (restore && (!tab.selection.empty() || !tab.top.empty())) {
        auto remaining=tab.selection.size();
        const auto selectedName=remaining==1 && !tab.searching() ? Path(*tab.selection.begin()).filename() : Path{};
        for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
            if (!remaining && (tab.top.empty() || top>=0)) break;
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
    if (first >= 0) ListView_SetSelectionMark(list, first);
    if (top >= 0) {
        RECT rect{};
        ListView_GetItemRect(list, 0, &rect, LVIR_BOUNDS);
        ListView_Scroll(list, 0, (top - ListView_GetTopIndex(list)) * (rect.bottom - rect.top));
    }
    if (top < 0 && first >= 0) ListView_EnsureVisible(list, first, FALSE);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    ShowWindow(empty, visible.empty() ? SW_SHOWNA : SW_HIDE);
    rebuilding = false;
}

void Pane::consume() {
    std::deque<Batch> batches;
    {
        std::lock_guard guard(scan->lock);
        batches.swap(scan->pending);
    }
    scan->space.notify_one();
    auto& tab = current();
    for (auto& batch : batches) {
        if (tab.fast) {
            summary=std::move(batch.status);
            if (!batch.finished) continue;
            if (!visible.empty()) {
                remember();
                rebuilding=true;
                ListView_SetItemCount(list,0);
                visible.clear();
            }
            scan->storage.clear();
            scan->storage.push_back(std::move(batch.items));
            order=std::move(batch.order);
            loading=false;
            if (order.empty()) SetWindowTextW(empty,batch.hint.c_str());
            if (!tab.selection.empty() || !tab.top.empty()) {
                rebuild(true);
                continue;
            }
            visible=order;
            rebuilding=false;
            ListView_SetItemCountEx(list,int(visible.size()),LVSICF_NOSCROLL);
            ShowWindow(empty,visible.empty()?SW_SHOWNA:SW_HIDE);
            continue;
        }
        if (tab.recursive) summary = L"已扫描 " + to_wstring(batch.scanned) + L" 项";
        if (batch.skipped) summary += L"    跳过 " + to_wstring(batch.skipped) + L" 个目录";
        if (!batch.finished) {
            scan->storage.push_back(std::move(batch.items));
            for (auto& item : scan->storage.back()) {
                order.push_back(&item);
                if (tab.filter.empty() || StrStrIW(item.name.c_str(), tab.filter.c_str())) visible.push_back(&item);
            }
            ListView_SetItemCountEx(list, static_cast<int>(visible.size()), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
            if (!visible.empty()) ShowWindow(empty, SW_HIDE);
            continue;
        }
        loading = false;
        if (batch.limited) summary = L"已显示前 10,000 项，请缩小搜索范围";
        if (batch.stopped) summary = L"已停止    " + summary;
        if (batch.error) summary = errorText(batch.error);
        failed = batch.error != 0;
        SetWindowTextW(empty, failed ? summary.c_str() :
            (tab.recursive || !tab.filter.empty() ? L"没有匹配的项目" : L"此文件夹为空"));
        if (ListView_GetSelectedCount(list) || ListView_GetTopIndex(list) > 0) remember();
        order = std::move(batch.order);
        rebuild(true);
    }
}

void Window::create(const Path& initial) {
    dpi = GetDpiForWindow(hwnd);
    loadSettings();
    places = {{L"主目录",L"\uE80F", knownFolder(FOLDERID_Profile)}, {L"桌面",L"\uE7F4",knownFolder(FOLDERID_Desktop)},
              {L"下载",L"\uE896",knownFolder(FOLDERID_Downloads)}, {L"文档",L"\uE8A5",knownFolder(FOLDERID_Documents)},
              {L"图片",L"\uEB9F",knownFolder(FOLDERID_Pictures)}, {L"音乐",L"\uE8D6",knownFolder(FOLDERID_Music)},
              {L"视频",L"\uE8B2",knownFolder(FOLDERID_Videos)}};
    const auto child = [&](LPCWSTR type, DWORD style, int id) {
        return CreateWindowExW(0, type, L"", WS_CHILD | style, 0,0,0,0, hwnd,
            reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    };
    for (int i = 0; i < 2; ++i) {
        auto& p = panes[i];
        p.tabs.emplace_back(initial.empty()?places.front().path:initial);
        p.list = child(WC_LISTVIEWW, LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS | WS_TABSTOP, 200+i);
        styleList(p.list);
        int j = 0;
        for (auto title : {L"名称", L"修改日期", L"类型", L"大小", L"所在目录"}) column(p.list, j++, title, 0);
        p.address = child(WC_EDITW, ES_AUTOHSCROLL | WS_TABSTOP, 210+i);
        SetWindowSubclass(p.address,addressProcedure,1,reinterpret_cast<DWORD_PTR>(this));
        p.filter = child(WC_EDITW, ES_AUTOHSCROLL | WS_TABSTOP, 220+i);
        SendMessageW(p.filter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"筛选文件"));
        p.empty = child(WC_STATICW, SS_CENTER, 230+i);
    }
    previewText = child(WC_EDITW, ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL, 240);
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
    BOOL animation=FALSE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animation,0);
    animate=animation!=FALSE;
    column(log, 0, L"结果", px(140));
    column(log, 1, L"源路径", px(400));
    column(log, 2, L"实际输出", px(400));
    setFonts();
    DragAcceptFiles(hwnd, TRUE);
    if (initial.empty()) showTool(Tool::Computer);
    if (!initial.empty()) {
        refreshDrives();
        layout();
        start(0);
        focus(0);
    }
    if (!configError.empty()) showError(hwnd, configError);
}

void Window::setFonts() {
    for (auto handle : {font, strong, icons, captionFont, mono, titleFont, symbolSmall}) DeleteObject(handle);
    const auto make = [&](int size, int weight, LPCWSTR family) {
        return CreateFontW(-px(size), 0,0,0, weight, FALSE,FALSE,FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
    };
    font = make(15, FW_NORMAL, L"Microsoft YaHei UI");
    strong = make(15, FW_SEMIBOLD, L"Microsoft YaHei UI");
    captionFont = make(13, FW_NORMAL, L"Microsoft YaHei UI");
    icons = make(16, FW_NORMAL, L"Segoe MDL2 Assets");
    mono = make(14, FW_NORMAL, L"Consolas");
    titleFont=make(19,FW_BOLD,L"Microsoft YaHei UI");
    symbolSmall=make(12,FW_NORMAL,L"Segoe MDL2 Assets");
    auto old = images;
    images = makeImages(px(22), px(compact ? 24 : 36));
    for (auto& p : panes) {
        for (auto control : {p.list, p.address, p.filter, p.empty, ListView_GetHeader(p.list)})
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        ListView_SetImageList(p.list, images, LVSIL_SMALL);
        p.width = 0;
    }
    SendMessageW(results,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
    ListView_SetImageList(results,images,LVSIL_SMALL);
    if (old) ImageList_Destroy(old);
    SendMessageW(log, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(previewText, WM_SETFONT, reinterpret_cast<WPARAM>(mono), TRUE);
}

Window::~Window() {
    if (frameWait) UnregisterWaitEx(frameWait,INVALID_HANDLE_VALUE);
    if (frameTimer) CloseHandle(frameTimer);
    clearListFrame();
    if (report) report->cancelled=true;
    for (auto& p : panes) {
        if (p.scan) p.scan->cancel();
        if (p.engine) {
            p.engine->stopping=true;
            SetEvent(p.engine->wake);
        }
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
    const int left = dual && width < px(preview ? 1110 : 930) ? 0 : px(196);
    const int previewSize=std::clamp(px(previewWidth),px(210),std::max(px(210),width-left-px(dual?640:360)));
    const int right=width-int(previewSize*previewPart+.5f);
    sidebar = {0,0,left,height};
    content = {left,px(56),right,end};
    previewRect = {right,px(56),right+previewSize,end};
    auto changes=BeginDeferWindowPos(10);
    const auto move=[&](HWND child,int x,int y,int w,int h) {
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
    if (preview) move(previewText, right+px(16),px(170),previewSize-px(24),end-px(186));
    if (!preview) ShowWindow(previewText, SW_HIDE);
    const int minPane = std::min(px(308),(right-left)/2);
    const int center = std::clamp(left+(right-left)*split/100,left+minPane,right-minPane);
    for (int i = 0; i < 2; ++i) {
        auto& p = panes[i];
        const bool shown = !i || dual;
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
        const int nav = px(span < px(535) ? 62 : 124);
        const int row = px(narrow ? 148 : 104);
        p.addressBox = {x+nav,px(104),narrow ? edge-px(12) : edge-filterWidth-px(52),px(138)};
        p.filterBox = {narrow ? x+px(p.current().fast ? 124 : 10) : edge-filterWidth-px(44), row, edge-px(44),row+px(34)};
        const auto a = p.addressBox, f = p.filterBox;
        move(p.address, a.left+px(10), a.top+px(7), a.right-a.left-px(40),px(21));
        move(p.filter, f.left+px(31), f.top+px(7), f.right-f.left-px(56),px(21));
        const int listY = f.bottom+px(12);
        move(p.list, x+px(8),listY,span-px(16),end-listY);
        move(p.empty, x+px(12),listY+px(63),span-px(24),px(60));
        if (p.width != span) {
            SendMessageW(p.list,WM_SETREDRAW,FALSE,0);
            p.width = span;
            const int available = span-px(36);
            const int date = available >= px(370) ? px(165) : 0;
            const int type = available >= px(610) ? px(112) : 0;
            const int parent = p.current().searching() ? std::max(px(180), available/4) : 0;
            p.columns = {std::max(px(132),available-date-type-px(94)-parent),date,type,px(94),parent};
            for (int j=0;j<5;++j)
                if (ListView_GetColumnWidth(p.list,j)!=p.columns[j]) ListView_SetColumnWidth(p.list,j,p.columns[j]);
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
    RedrawWindow(hwnd,nullptr,nullptr,RDW_ALLCHILDREN|RDW_INVALIDATE|RDW_ERASE|RDW_FRAME);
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
    const int top=std::min(int(client.bottom),sheet+px(24));
    const RECT layoutKey{left,top,width,client.bottom};
    const bool home=tool==Tool::Computer;
    const bool cached=surface && home==backdropHome && EqualRect(&layoutKey,&backdropLayout);
    if (!cached) {
        fill(dc,client,white);
        backdrop(dc,client,left,top);
        glass(dc,{sidebar.right,sheet,width+px(24),client.bottom+px(24)},Material::Panel);
    }
    if (surface) {
        // 只缓存顶栏和侧栏，两块区域以外的内容区是纯色。
        if (!cached) {
            backdropPixels.resize(width*top+left*(client.bottom-top));
            backdropLayout=layoutKey;
            backdropHome=home;
        }
        GdiFlush();
        for (int y=bounds.top;y<bounds.bottom;++y) {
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
            if (span<bounds.right)
                std::fill(row+std::max(span,int(bounds.left)),row+bounds.right,home?RGBQUAD{246,245,244,255}:RGBQUAD{255,255,255,255});
        }
    }
    IntersectClipRect(dc,bounds.left,bounds.top,bounds.right,bounds.bottom);
    if (tool==Tool::Browse) {
        const int end=width-px(142);
        const int span=end-sidebar.right;
        const bool tight=span<px(750);
        const bool tiny=span<px(525);
        const int step=px(tiny?29:tight?34:39);
        const int createWidth=px(tiny?32:tight?38:84);
        button(dc,{x,px(9),x+createWidth,px(47)},NewFolder,active,0,L"\uE710",tight?L"":L"新建");
        x+=createWidth+px(8);
        glass(dc,{x,px(9),x+6*step,px(47)},Material::Glass);
        const auto edit=[&](Command cmd,LPCWSTR icon,bool enabled) {
            button(dc,{x+px(1),px(11),x+step-px(1),px(45)},cmd,active,0,icon,L"",false,enabled);
            x+=step;
        };
        edit(Cut,L"\uE8C6",has);
        edit(Copy,L"\uE8C8",has);
        edit(Paste,L"\uE77F",true);
        edit(Rename,L"\uE8AC",has);
        edit(Recycle,L"\uE74D",has);
        edit(More,L"\uE712",true);
        x+=px(8);
        const int basketWidth=px(tiny?32:tight?38:78);
        glass(dc,{x,px(9),x+basketWidth,px(47)},Material::Glass);
        button(dc,{x,px(9),x+basketWidth,px(47)},AddBasket,active,0,L"\uE7BF",tight?L"":L"暂存",false,has);
        x+=basketWidth+px(8);
        const int slot=px(tiny?31:span<px(835)?40:82);
        const int searchSpan=px(span<px(610)?36:116);
        const int groupX=end-3*slot;
        const int searchX=groupX-px(8)-searchSpan;
        if (dual && searchX-x>=px(142)) {
            button(dc,{x,px(9),x+px(128),px(47)},CopyAcross,active,0,
                active?L"\uE72B":L"\uE72A",L"复制到对侧",false,has);
        }
        glass(dc,{searchX,px(9),searchX+searchSpan,px(47)},Material::Glass);
        button(dc,{searchX,px(9),searchX+searchSpan,px(47)},Fast,active,0,L"\uE721",span<px(610)?L"":L"极速搜索",tab().fast);
        x=groupX;
        glass(dc,{x,px(9),end,px(47)},Material::Glass);
        const auto mode=[&](Command cmd,LPCWSTR icon,LPCWSTR name,bool selected) {
            button(dc,{x+px(2),px(10),x+slot-px(2),px(46)},cmd,active,0,icon,span<px(835)?L"":name,selected);
            x+=slot;
        };
        mode(Dual,L"\uE89F",L"双栏",dual);
        mode(Preview,L"\uE8A1",L"预览",preview);
        mode(Tasks,L"\uE9D5",L"任务",tasks);
    }
    if (sidebar.right) drawSidebar(dc);
    drawFrame(dc,width);
    if (tool!=Tool::Browse) return drawTool(dc);
    for (int i = 0; i <= int(dual); ++i) {
        auto& p = panes[i];
        const auto r = p.area;
        const int count = static_cast<int>(p.tabs.size());
        const int fit = std::max(1,int(r.right-r.left-px(80))/px(126));
        const int startIndex = std::max(0,p.index-fit+1);
        const int tabWidth = std::min(px(192), int(r.right-r.left-px(80))/std::min(fit,count));
        x = r.left+px(12);
        const int position=x+(p.index-startIndex)*tabWidth;
        RECT lens{position,px(59),position+tabWidth-px(3),px(93)};
        if (tabMotion.duration && motionSide==i && tabFrom>=startIndex && tabFrom<startIndex+fit) {
            OffsetRect(&lens,int((tabFrom-p.index)*tabWidth*(1-tabMotion.value)),0);
            const float stretch=std::max(0.f,4*tabMotion.value*(1-tabMotion.value));
            InflateRect(&lens,int(px(11)*stretch),-int(px(2)*stretch));
        }
        glass(dc,lens,active==i?Material::Glass:Material::Input);
        for (int j = startIndex; j < std::min(count,startIndex+fit); ++j) {
            RECT box{x,px(59),x+tabWidth-px(3),px(94)};
            const auto& t = p.tabs[j];
            const auto name = t.path.has_filename() ? t.path.filename().wstring() : t.path.wstring();
            button(dc,{x+px(2),px(62),box.right-px(28),px(92)},SwitchTab,i,j,t.searching()?L"\uE721":L"\uE8B7",name);
            button(dc,{box.right-px(28),px(65),box.right-px(4),px(89)},CloseTab,i,j,L"\uE711",L"");
            x += tabWidth;
        }
        button(dc,{x,px(61),x+px(32),px(93)},NewTab,i,0,L"\uE710",L"");
        if (count>fit) button(dc,{x+px(32),px(61),x+px(64),px(93)},TabMenu,i,0,L"\uE70D",L"");
        x = r.left+px(3);
        const auto nav = [&](Command cmd,LPCWSTR icon,bool enabled) {
            button(dc,{x,px(106),x+px(29),px(136)},cmd,i,0,icon,L"",false,enabled);
            x+=px(30);
        };
        nav(Back,L"\uE72B",!p.current().previous.empty() || p.current().searching());
        if (p.width>=px(535)) nav(Forward,L"\uE72A",!p.current().next.empty());
        nav(Up,L"\uE74A",true);
        if (p.width>=px(535)) nav(Refresh,L"\uE72C",true);
        const auto a=p.addressBox, f=p.filterBox;
        if (GetFocus()==p.address) glass(dc,{a.left-1,a.top-1,a.right+1,a.bottom+1},Material::Focus,focusMotion.value);
        glass(dc,a,Material::Input);
        if (pathMotion.duration && pathSide==i)
            glass(dc,a,Material::Focus,1-pathMotion.value);
        const bool pinned = std::find(pins.begin(),pins.end(),p.current().path) != pins.end();
        button(dc,{a.right-px(31),a.top+px(3),a.right-px(3),a.bottom-px(3)},Pin,i,0,
               pinned?L"\uE735":L"\uE734",L"",pinned);
        const auto& current=p.current();
        if (current.fast) {
            const auto scope=current.scope>1 ? wstring(1,wchar_t(current.scope))+L": 盘" :
                             current.scope==1 ? L"本地磁盘" : L"当前目录";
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
        if (active == i && dual) fill(dc,{r.left,r.bottom-px(2),r.right,r.bottom},accent);
    }
    if (dual) {
        RECT bar{panes[0].area.right,content.top,panes[1].area.left,content.bottom};
        fill(dc,{bar.left,std::max(bar.top,LONG(sheet+px(8))),bar.right,bar.bottom},line);
        hits.push_back({bar,Splitter,active,0,true});
    }
    if (previewPart>0) {
        const auto r = previewRect;
        RECT bar{r.left,r.top,r.left+px(4),r.bottom};
        fill(dc,{bar.left,std::max(bar.top,LONG(sheet+px(8))),bar.right,bar.bottom},line);
        hits.push_back({bar,PreviewSplitter,active,0,true});
        label(dc,{r.left+px(18),r.top,r.right-px(40),px(100)},L"快速预览",strong,ink);
        button(dc,{r.right-px(40),r.top+px(7),r.right-px(8),px(93)},Preview,active,0,L"\uE711",L"");
        label(dc,{r.left+px(18),px(100),r.right-px(14),px(133)},previewName,font,ink);
        label(dc,{r.left+px(18),px(133),r.right-px(12),px(157)},previewInfo,captionFont,muted);
        if (detail && bounds.right>r.left && bounds.bottom>px(170)) {
            std::lock_guard guard(detail->lock);
            if (!detail->pixels.empty()) {
                BITMAPINFO info{};
                info.bmiHeader = {sizeof(BITMAPINFOHEADER), detail->width, -detail->height,1,32,BI_RGB};
                const double scale = std::min({1.,double(r.right-r.left-px(28))/detail->width,
                                                double(r.bottom-px(181))/detail->height});
                const int w = int(detail->width*scale), h = int(detail->height*scale);
                SetStretchBltMode(dc,HALFTONE);
                StretchDIBits(dc,(r.right+r.left-w)/2,px(170),w,h,0,0,detail->width,detail->height,
                              detail->pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
            }
        }
    }
    if (taskPart>0) {
        const int saved=SaveDC(dc);
        IntersectClipRect(dc,content.left,content.bottom,width,bottom);
        const int y=content.bottom;
        fill(dc,{content.left,y,width,y+px(36)},panel);
        wstring taskTitle=L"文件任务    " + to_wstring(history.size()) + L" 条记录";
        if (!jobs.empty()) {
            const auto& job=jobs.front();
            const auto verb=job.action==Cut?L"正在移动到  ":L"正在复制到  ";
            taskTitle=job.action==Recycle?L"正在移入回收站":verb+job.target.wstring();
            if (job.action==CompressZip) taskTitle=L"正在压缩到  "+job.target.wstring();
            if (job.action==Extract) taskTitle=L"正在解压到  "+job.target.wstring();
            if (jobs.size()>1) taskTitle=to_wstring(jobs.size()-1)+L" 项排队    "+taskTitle;
        }
        label(dc,{content.left+px(16),y,width-px(jobs.size()>1?180:44),y+px(36)},taskTitle,strong,ink);
        if (jobs.size()>1) button(dc,{width-px(173),y,width-px(35),y+px(36)},CancelPending,active,0,L"\uE71A",L"取消排队任务");
        button(dc,{width-px(34),y,width,y+px(36)},Tasks,active,0,L"\uE711",L"");
        RestoreDC(dc,saved);
    }
    if (bounds.bottom<=bottom || bounds.right<=sidebar.right) return;
    fill(dc,{sidebar.right,bottom,width,bottom+1},line);
    auto& p=pane();
    wstring status = to_wstring(p.visible.size()) + L" 项";
    if (p.loading) status += p.current().searching() ? L"    搜索中  (Esc 停止)" : L"    正在读取…";
    if (has) {
        const auto count=ListView_GetSelectedCount(p.list);
        status += L"    已选 " + to_wstring(count) + L" 项";
        if (count<=1000) {
            Bytes total=0;
            for (int i=ListView_GetNextItem(p.list,-1,LVNI_SELECTED); i>=0; i=ListView_GetNextItem(p.list,i,LVNI_SELECTED))
                total+=p.visible[i]->size;
            if (total) status+=L"    "+formatSize(total);
        }
    }
    if (!p.summary.empty()) status += L"    " + p.summary;
    const int reserve=px(transfer?218:dual?80:16);
    label(dc,{sidebar.right+px(16),bottom,width-reserve,client.bottom},status,captionFont,muted);
    wstring right = dual ? (active ? L"右栏" : L"左栏") : L"";
    if (transfer) right = L"正在处理  " + to_wstring(transfer->done.load()) + L" / " + to_wstring(jobs.front().sources.size());
    if (transfer && jobs.front().action==CompressZip) right=L"正在压缩为 ZIP…";
    if (transfer && jobs.front().action==Extract) right=L"正在解压…";
    label(dc,{width-px(218),bottom,width-px(16),client.bottom},right,captionFont,accent,DT_RIGHT);
}


void Window::focus(int side) {
    active = side;
    SetFocus(pane().list);
    SetWindowTextW(hwnd,(tab().path.wstring()+L"  —  PaneScout").c_str());
    schedulePreview();
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::start(int side, bool rebuildIndex) {
    auto& p = panes[side];
    auto& t = p.current();
    KillTimer(hwnd,10+side);
    KillTimer(hwnd,40+side);
    const bool reuse=t.fast && p.engine && !rebuildIndex;
    p.stop(reuse);
    p.summary.clear();
    p.loading = true;
    p.failed = false;
    syncing = true;
    SetWindowTextW(p.address,t.path.c_str());
    SetWindowTextW(p.filter,t.fast?t.expression.c_str():t.filter.c_str());
    SendMessageW(p.filter,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(
        t.fast?L"输入名称、拼音首字母或搜索条件":L"筛选文件"));
    syncing = false;
    SetWindowTextW(p.empty,t.searching() ? L"正在搜索…" : L"正在读取…");
    ShowWindow(p.empty,t.searching()?SW_SHOWNA:SW_HIDE);
    if (!t.searching()) SetTimer(hwnd,40+side,140,nullptr);
    if (bool(p.columns[4]) != t.searching() || t.fast || p.filterBox.top==px(148)) {
        p.width = 0;
        layout();
    }
    for (int i=0; i<5; ++i) {
        HDITEMW item{HDI_FORMAT};
        const auto header = ListView_GetHeader(p.list);
        Header_GetItem(header,i,&item);
        const auto previous=item.fmt;
        item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i==t.sort) item.fmt |= t.descending ? HDF_SORTDOWN : HDF_SORTUP;
        if (item.fmt!=previous) Header_SetItem(header,i,&item);
    }
    if (t.fast && !reuse) {
        p.engine=std::make_shared<FastSearch>();
        auto& engine=*p.engine;
        engine.window=hwnd;
        engine.side=side;
        engine.cache=data/L"Index";
        if (t.scope==0) engine.roots.push_back(t.path);
        if (t.scope==1) {
            for (const auto& drive:drives)
                if (GetDriveTypeW(drive.path.c_str())==DRIVE_FIXED) engine.roots.push_back(drive.path);
        }
        if (t.scope>1) engine.roots.emplace_back(wstring(1,wchar_t(t.scope))+L":\\");
    }
    if (t.fast) {
        queryIndex(side);
        if (!reuse) std::thread(&FastSearch::run,p.engine,rebuildIndex).detach();
    }
    if (!t.fast) {
        p.scan = std::make_shared<Scan>();
        std::thread(readDirectory,hwnd,side,p.scan,t.path,hidden,t.sort,t.descending,t.recursive,t.query).detach();
    }
    if (side==active) {
        SetWindowTextW(hwnd,(t.path.wstring()+L"  —  PaneScout").c_str());
        schedulePreview();
    }
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::queryIndex(int side) {
    auto& p=panes[side];
    auto& t=p.current();
    p.scan=std::make_shared<Scan>();
    p.engine->submit({p.scan,t.expression,t.sort,t.descending,hidden});
}

void Window::refresh(int side) {
    auto& p=panes[side];
    if (!p.loading || ListView_GetSelectedCount(p.list)) p.remember();
    start(side);
}

void Window::navigate(Path path, bool historyStep, Path select) {
    auto& t=tab();
    if (!historyStep && path!=t.path) {
        t.previous.push_back(t.path);
        t.next.clear();
    }
    pane().entering=true;
    pane().returning=path==t.path.parent_path();
    pathSide=active;
    play(pathMotion,290);
    t.path=std::move(path);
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
    focus(active);
}

void Window::selectTab(int index) {
    pane().remember();
    pane().stop();
    if (pane().index!=index) {
        const int current=pane().index;
        tabFrom=motionSide==active?current+(tabFrom-current)*(1-tabMotion.value):float(current);
        motionSide=active;
        play(tabMotion,410);
        pane().entering=true;
    }
    pane().index=index;
    start(active);
    focus(active);
}

void Window::toggleDual() {
    if (dual) {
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
    if (header->hwndFrom==log && header->code==NM_DBLCLK) {
        const int row=reinterpret_cast<NMITEMACTIVATE*>(header)->iItem;
        if (row<0) return 0;
        const auto& result=history[row];
        const auto path=result.actual.empty()?result.source:result.actual;
        navigate(path.parent_path(),false,path);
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
        if (item.mask & LVIF_IMAGE) item.iImage=entry.directory()?0:fileImage(entry.extension());
        if (!(item.mask & LVIF_TEXT)) return 0;
        wstring value;
        switch (item.iSubItem) {
        case 0: value=extensions || entry.directory()?entry.name:Path(entry.name).stem().wstring(); break;
        case 1: value=formatTime(entry.modified); break;
        case 2: value=entry.directory()?L"文件夹":*entry.extension()?wstring(entry.extension()+1)+L" 文件":L"文件"; break;
        case 3: if (!entry.directory()) value=formatSize(entry.size); break;
        case 4: value=entry.folder->wstring(); break;
        }
        lstrcpynW(item.pszText,value.c_str(),item.cchTextMax);
        return 0;
    }
    case NM_SETFOCUS:
        active=side;
        SetWindowTextW(hwnd,(tab().path.wstring()+L"  —  PaneScout").c_str());
        schedulePreview();
        break;
    case LVN_COLUMNCLICK: {
        focus(side);
        const int columnIndex=reinterpret_cast<NMLISTVIEW*>(header)->iSubItem;
        tab().descending=tab().sort==columnIndex && !tab().descending;
        tab().sort=columnIndex;
        refresh(side);
        break;
    }
    case NM_DBLCLK:
        if (reinterpret_cast<NMITEMACTIVATE*>(header)->iItem>=0) command(Open);
        break;
    case LVN_ODSTATECHANGED:
    case LVN_ITEMCHANGED:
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
            if (StrStrIW(p.visible[pos]->name.c_str(),find.lvfi.psz)==p.visible[pos]->name.c_str()) return pos;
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
    case WM_NCHITTEST: {
        POINT cursor=pt;
        ScreenToClient(hwnd,&cursor);
        RECT rect;
        GetClientRect(hwnd,&rect);
        if (!IsZoomed(hwnd)) {
            const int border=px(6);
            const bool left=cursor.x<border, right=cursor.x>=rect.right-border;
            if (cursor.y<border) return left?HTTOPLEFT:right?HTTOPRIGHT:HTTOP;
            if (cursor.y>=rect.bottom-border) return left?HTBOTTOMLEFT:right?HTBOTTOMRIGHT:HTBOTTOM;
            if (left || right) return left?HTLEFT:HTRIGHT;
        }
        const int frame=frameButton(cursor);
        if (frame) return frame;
        if (cursor.y>=px(tool==Tool::Browse?96:56)) return HTCLIENT;
        for (const auto& hit:hits) if (PtInRect(&hit.rect,cursor)) return HTCLIENT;
        return HTCAPTION;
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
        paint(paintBuffer?buffer:dc);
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
        BOOL animation=FALSE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animation,0);
        animate=animation!=FALSE;
        if (!animate) tick();
        break;
    }
    case WM_SIZE:
        if (launchMotion.duration) finishLaunch();
        if (w!=SIZE_MINIMIZED && log) layout();
        return 0;
    case WM_SETFOCUS:
        if (tool!=Tool::Computer) SetFocus(tool==Tool::Browse?pane().list:results);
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
        SetBkColor(reinterpret_cast<HDC>(w),white);
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    }
    case WM_LBUTTONDOWN:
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
            if (hit.command==Splitter || hit.command==PreviewSplitter) {
                drag=hit.command;
                SetCapture(hwnd);
                return 0;
            }
            pressBox=hit.rect;
            play(pressMotion,340);
            if (tool==Tool::Browse) focus(hit.side);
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
            play(hoverMotion,140);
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
        play(hoverMotion,155);
        hint(ShowTool);
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (framePressed) {
            const int button=framePressed;
            ReleaseCapture();
            if (frameButton(pt)!=button) return 0;
            const int action=button==HTCLOSE?SC_CLOSE:button==HTMINBUTTON?SC_MINIMIZE:
                IsZoomed(hwnd)?SC_RESTORE:SC_MAXIMIZE;
            PostMessageW(hwnd,WM_SYSCOMMAND,action,0);
            return 0;
        }
        if (drag) {ReleaseCapture(); schedulePreview();}
        return 0;
    case WM_CAPTURECHANGED:
        framePressed=frameHover=drag=0;
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        POINT cursor=pt;
        ScreenToClient(hwnd,&cursor);
        const bool inTree=PtInRect(&sidebar,cursor);
        if (!inTree && tool!=Tool::Computer) break;
        auto& offset=inTree?scroll:computerScroll;
        offset=std::clamp(offset-GET_WHEEL_DELTA_WPARAM(w)*px(54)/120,0,inTree?maxScroll:computerMaxScroll);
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
            if (previewMotion.duration) ShowWindow(reinterpret_cast<HWND>(l),SW_SHOWNA);
            play(focusMotion,185);
            active=side;
            schedulePreview();
        }
        if (HIWORD(w)==EN_CHANGE && id>=220 && p.current().fast) {
            auto& current=p.current();
            current.expression=controlText(p.filter);
            current.selection.clear();
            current.top.clear();
            const bool hadSelection=ListView_GetSelectedCount(p.list)>0;
            p.stop(true);
            p.loading=true;
            p.summary.clear();
            queryIndex(side);
            ShowWindow(p.empty,SW_HIDE);
            if (preview) schedulePreview();
            if (hadSelection || preview) InvalidateRect(hwnd,nullptr,FALSE);
            return 0;
        }
        if (HIWORD(w)==EN_CHANGE && id>=220) {
            p.remember();
            p.current().filter=controlText(p.filter);
            p.current().top.clear();
            if (!p.failed && !p.loading)
                SetWindowTextW(p.empty,!p.current().filter.empty() || p.current().recursive ? L"没有匹配的项目" : L"此文件夹为空");
            p.rebuild(true);
            schedulePreview();
        }
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    }
    case WM_NOTIFY: return notify(reinterpret_cast<NMHDR*>(l));
    case DirectoryReady:
        if (panes[w].scan) {
            auto& p=panes[w];
            p.consume();
            if (!p.visible.empty() || !p.loading) {
                KillTimer(hwnd,40+w);
                if (p.entering && (!dual || int(w)==active)) enterList(p.list,p.returning);
                p.entering=false;
                p.returning=false;
            }
            if (preview && int(w)==active && !p.loading) schedulePreview();
            RECT status;
            GetClientRect(hwnd,&status);
            status.top=status.bottom-px(32);
            status.left=sidebar.right;
            InvalidateRect(hwnd,&status,FALSE);
            if (!p.loading && ListView_GetSelectedCount(p.list)) {
                const RECT toolbar{sidebar.right,0,content.right,px(56)};
                InvalidateRect(hwnd,&toolbar,FALSE);
            }
        }
        return 0;
    case WM_DEVICECHANGE:
        if (w==DBT_DEVICEARRIVAL || w==DBT_DEVICEREMOVECOMPLETE) refreshDrives();
        return TRUE;
    case DriveReady:
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case BranchReady:
        insertBranches();
        return 0;
    case DirectoryChanged:
        if (panes[w].scan) SetTimer(hwnd,10+w,240,nullptr);
        return 0;
    case AnimationFrame:
        tick();
        return 0;
    case WM_TIMER:
        if (w==40 || w==41) {
            KillTimer(hwnd,w);
            auto& p=panes[w-40];
            if (tool==Tool::Browse && (dual || w==40) && p.loading && p.visible.empty())
                ShowWindow(p.empty,SW_SHOWNA);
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
        if (editing) return 0;
        KillTimer(hwnd,w);
        if (w==20) showPreview();
        if ((w==10 || w==11) && tool==Tool::Browse) refresh(int(w)-10);
        return 0;
    case PreviewReady:
        if (detail) {
            std::lock_guard guard(detail->lock);
            if (!detail->ready) return 0;
            SetWindowTextW(previewText,detail->text.c_str());
            ShowWindow(previewText,detail->pixels.empty()?SW_SHOWNA:SW_HIDE);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        return 0;
    case TransferProgress: InvalidateRect(hwnd,nullptr,FALSE); return 0;
    case TransferReady: finishJob(); return 0;
    case WM_DROPFILES: drop(reinterpret_cast<HDROP>(w)); return 0;
    case ShellActionsFinished:
        if (--shellWorkers==0 && closing) DestroyWindow(hwnd);
        return 0;
    case WM_CLOSE:
        if (transfer) {
            MessageBoxW(hwnd,L"文件任务仍在执行。请等待完成或在系统进度窗口中取消任务。",L"PaneScout",MB_OK);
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
