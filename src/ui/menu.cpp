#include "menu.h"
#include "glass.h"
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cmath>
#include <list>
#include <wrl/client.h>

namespace {
constexpr UINT_PTR menuTimer=32;
constexpr int actionCount=3;
using Microsoft::WRL::ComPtr;

HRESULT bindSelection(const vector<Path>& paths,REFGUID handler,REFIID iid,void** result) {
    vector<PIDLIST_ABSOLUTE> ids(paths.size());
    HRESULT hr=S_OK;
    for (size_t i=0;i<paths.size();++i) {
        hr=SHParseDisplayName(paths[i].c_str(),nullptr,&ids[i],0,nullptr);
        if (FAILED(hr)) break;
    }
    ComPtr<IShellItemArray> items;
    vector<PCIDLIST_ABSOLUTE> selection(ids.begin(),ids.end());
    if (SUCCEEDED(hr)) hr=SHCreateShellItemArrayFromIDLists(UINT(selection.size()),selection.data(),&items);
    for (auto id:ids) CoTaskMemFree(id);
    if (FAILED(hr)) return hr;
    return items->BindToHandler(nullptr,handler,iid,result);
}

void invokeCommand(HWND owner,IContextMenu* context,UINT choice,const Path& directory,POINT point,DWORD modifiers) {
    CMINVOKECOMMANDINFOEX invoke{sizeof(invoke)};
    invoke.fMask=CMIC_MASK_UNICODE|CMIC_MASK_PTINVOKE|modifiers;
    invoke.hwnd=owner;
    invoke.lpVerb=MAKEINTRESOURCEA(choice-1);
    invoke.lpVerbW=MAKEINTRESOURCEW(choice-1);
    invoke.lpDirectoryW=directory.c_str();
    invoke.nShow=SW_SHOWNORMAL;
    invoke.ptInvoke=point;
    const auto hr=context->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&invoke));
    if (FAILED(hr) && hr!=HRESULT_FROM_WIN32(ERROR_CANCELLED)) showError(owner,errorText(hr));
}

struct ShellActions {
    HANDLE done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    enum class Stage { Waiting, Archive, Complete };
    std::atomic<Stage> ready=Stage::Waiting;
    UINT choice=0;
    DWORD modifiers=0;
    struct Action {
        Popup row;
        UINT verb=0;
    };
    std::array<Action,actionCount> actions;
    int filled=0;
    ~ShellActions() { CloseHandle(done); }

    void read(HWND owner,const vector<Path>& paths,POINT point) {
        const bool archive=paths.size()==1 && canExtract(paths.front());
        if (archive) {
            actions[filled++]={{Extract,tr(Text::ExtractHere),L"",L"\uE8B7"}};
            actions[filled++]={{ExtractTo,tr(Text::ExtractTo),L"",L"\uE8E5"}};
            ready=Stage::Archive;
            PostMessageW(owner,ShellActionsReady,0,0);
        }
        ComPtr<IContextMenu> context;
        const auto native=CreatePopupMenu();
        if (native && SUCCEEDED(bindSelection(paths,BHID_SFUIObject,IID_PPV_ARGS(&context))) &&
            SUCCEEDED(context->QueryContextMenu(native,0,1,0x7fff,CMF_NORMAL))) {
            struct Candidate { int priority; Action action; };
            vector<Candidate> candidates;
            const int count=GetMenuItemCount(native);
            for (int i=0;i<count;++i) {
                WCHAR text[512]{},verb[256]{};
                MENUITEMINFOW item{sizeof(item)};
                item.fMask=MIIM_ID|MIIM_STATE|MIIM_FTYPE|MIIM_SUBMENU|MIIM_STRING|MIIM_BITMAP;
                item.dwTypeData=text;
                item.cch=ARRAYSIZE(text);
                if (!GetMenuItemInfoW(native,i,TRUE,&item) || !text[0] || item.hSubMenu ||
                    item.fState&(MFS_DISABLED|MFS_DEFAULT) || item.fType&(MFT_OWNERDRAW|MFT_SEPARATOR) ||
                    !item.wID || item.wID>0x7fff || IS_INTRESOURCE(item.hbmpItem) || item.hbmpItem==HBMMENU_CALLBACK) continue;
                if (context->GetCommandString(item.wID-1,GCS_VERBW,nullptr,reinterpret_cast<LPSTR>(verb),ARRAYSIZE(verb))!=S_OK || !verb[0]) continue;
                const auto key=lower(verb);
                if (key==L"open" || key==L"openas" || key==L"properties" || key==L"cut" || key==L"copy" ||
                    key==L"paste" || key==L"delete" || key==L"rename" || key==L"runas" || key==L"link" ||
                    key.starts_with(L"windows.")) continue;
                int priority=5;
                const bool extract=key.find(L"extract")!=wstring::npos;
                if (paths.size()==1 && extract && (!archive || !key.ends_with(L"extracthere"))) continue;
                if (extract) priority=0;
                if (key.ends_with(L"openarchive")) priority=1;
                if (key.find(L"notepad++")!=wstring::npos) priority=1;
                if (key.ends_with(L"addoptions") || key.find(L"pycharm")!=wstring::npos) priority=2;
                if (key.ends_with(L"addarchive")) priority=3;
                wstring title=text;
                const auto suffix=title.find(L"(&");
                if (suffix!=wstring::npos && suffix+3<title.size() && title[suffix+3]==L')') title.erase(suffix,4);
                for (size_t pos=0;(pos=title.find(L'&',pos))!=wstring::npos;++pos) title.erase(pos,1);
                Popup row{ShellAction,title,L"",L"\uECAA"};
                row.bitmap=item.hbmpItem;
                candidates.push_back({priority,{std::move(row),item.wID}});
            }
            std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b) {
                return a.priority<b.priority;
            });
            for (auto& candidate:candidates) {
                if (std::ranges::any_of(actions,[&](const Action& item){return item.row.title==candidate.action.row.title;})) continue;
                actions[filled++]=std::move(candidate.action);
                if (filled==actionCount) break;
            }
        }
        // 扩展和菜单位图留在创建它们的 STA 中，直到用户选定命令或关闭菜单。
        ready=Stage::Complete;
        PostMessageW(owner,ShellActionsReady,0,0);
        DWORD index;
        const auto wait=CoWaitForMultipleHandles(COWAIT_DEFAULT,INFINITE,1,&done,&index);
        if (SUCCEEDED(wait) && choice)
            invokeCommand(owner,context.Get(),choice,paths.front().parent_path(),point,modifiers);
        if (native) DestroyMenu(native);
    }
};

LRESULT CALLBACK shellProcedure(HWND owner,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(owner,shellProcedure,id);
    const bool drawing=(msg==WM_DRAWITEM || msg==WM_MEASUREITEM) && !w;
    if (drawing || msg==WM_INITMENUPOPUP || msg==WM_UNINITMENUPOPUP || msg==WM_MENUCHAR) {
        auto context=reinterpret_cast<IContextMenu*>(data);
        ComPtr<IContextMenu3> menu3;
        ComPtr<IContextMenu2> menu2;
        LRESULT result=0;
        if (SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&menu3)))) {
            if (menu3->HandleMenuMsg2(msg,w,l,&result)==S_OK) return drawing?TRUE:result;
        }
        if (!menu3 && msg!=WM_MENUCHAR && SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&menu2)))) {
            if (menu2->HandleMenuMsg(msg,w,l)==S_OK) return drawing?TRUE:0;
        }
    }
    return DefSubclassProc(owner,msg,w,l);
}

LRESULT CALLBACK layerProcedure(HWND layer,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    const auto owner=reinterpret_cast<HWND>(data);
    switch (msg) {
    case WM_NCHITTEST: return HTCLIENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP: {
        POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        MapWindowPoints(layer,owner,&point,1);
        return SendMessageW(owner,msg,w,MAKELPARAM(point.x,point.y));
    }
    case WM_MOUSEWHEEL: return SendMessageW(owner,msg,w,l);
    case WM_NCDESTROY: RemoveWindowSubclass(layer,layerProcedure,id); break;
    }
    return DefSubclassProc(layer,msg,w,l);
}

struct Panel {
    Window& window;
    vector<Popup>& rows;
    HWND layer;
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bitmap;
    HGDIOBJ previous;
    RGBQUAD* pixels;
    vector<RGBQUAD> background,content;
    RECT box;
    int width,height,pad,inset,scroll=0,limit,hot=-1;
    vector<int> offsets;
    double start;
    float visibility=0,from=0;
    bool closing=false,opensLeft=false,opensUp=false;

    Panel(Window& owner,Popup& menu,POINT point,const RECT& work,const RECT* parent)
        :window(owner),rows(menu.rows) {
        pad=window.px(20);
        inset=window.px(9);
        int bodyWidth=window.px(198);
        offsets.push_back(0);
        for (const auto& row:rows) {
            offsets.push_back(offsets.back()+window.px(row.title.empty()?11:33));
            SIZE title{},keys{};
            SelectObject(dc,window.font);
            GetTextExtentPoint32W(dc,row.title.data(),int(row.title.size()),&title);
            SelectObject(dc,window.captionFont);
            GetTextExtentPoint32W(dc,row.shortcut.data(),int(row.shortcut.size()),&keys);
            bodyWidth=std::max(bodyWidth,int(title.cx+keys.cx)+window.px(row.shortcut.empty()?86:104));
        }
        bodyWidth=std::min({bodyWidth,window.px(500),int(work.right-work.left)});
        const int natural=offsets.back()+2*inset;
        const int bodyHeight=std::min(natural,int(work.bottom-work.top));
        limit=natural-bodyHeight;
        opensLeft=point.x+bodyWidth>work.right;
        opensUp=!parent && point.y+bodyHeight>work.bottom && point.y-bodyHeight>=work.top;
        const int x=opensLeft?(parent?parent->left:point.x)-bodyWidth:point.x;
        const int y=opensUp?point.y-bodyHeight:point.y;
        const int left=std::clamp(x,int(work.left),int(work.right)-bodyWidth);
        const int top=std::clamp(y,int(work.top),int(work.bottom)-bodyHeight);
        box={left,top,left+bodyWidth,top+bodyHeight};
        width=bodyWidth+2*pad;
        height=bodyHeight+2*pad;
        BITMAPINFO info{};
        info.bmiHeader={sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&pixels),nullptr,0);
        previous=SelectObject(dc,bitmap);
        layer=CreateWindowExW(WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
            WC_STATICW,L"",WS_POPUP,left-pad,top-pad,width,height,owner.hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
        SetWindowSubclass(layer,layerProcedure,1,reinterpret_cast<DWORD_PTR>(owner.hwnd));
        frost();
        paint();
        start=animationTime();
        frame(start);
        ShowWindow(layer,SW_SHOWNOACTIVATE);
    }

    ~Panel() {
        DestroyWindow(layer);
        SelectObject(dc,previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }

    void frost() {
        RECT area=box;
        InflateRect(&area,pad,pad);
        window.frostBackdrop(dc,area);
        GdiFlush();
        background.resize(width*height);
        const float radius=float(window.px(22));
        for (int y=0;y<height;++y) {
            const float dy=y+.5f-height*.5f;
            const float vy=std::max(0.f,std::abs(dy)-height*.5f+pad+radius);
            for (int x=0;x<width;++x) {
                const float dx=x+.5f-width*.5f;
                const float vx=std::max(0.f,std::abs(dx)-width*.5f+pad+radius);
                const float distance=std::sqrt(vx*vx+vy*vy);
                const float depth=radius-distance;
                auto& pixel=background[y*width+x];
                const float cover=std::clamp(depth+.5f,0.f,1.f);
                const float shadow=std::clamp(1+depth/pad,0.f,1.f);
                const float shade=(55.f+16.f*dy/height)*shadow*shadow*(1-cover);
                if (!cover) {
                    pixel={0,0,0,BYTE(shade)};
                    continue;
                }
                const float bend=std::max(0.f,1-depth/(radius*.55f));
                const float shift=.68f*bend*bend;
                const int sx=int(x+.5f-std::copysign(vx*shift,dx));
                const int sy=int(y+.5f-std::copysign(vy*shift,dy));
                const auto sample=pixels[sy*width+sx];
                const float rim=std::clamp(2.2f-depth*96.f/window.dpi,0.f,1.f);
                const float edge=bend*(std::copysign(vy/radius,-dy)*21-9*vx/radius);
                const auto tint=[&](BYTE color,float base) {
                    const float frost=.46f*color+.54f*base+edge;
                    return BYTE(std::clamp(frost+(255-frost)*rim,0.f,255.f)*cover);
                };
                pixel={tint(sample.rgbBlue,241),tint(sample.rgbGreen,233),tint(sample.rgbRed,228),BYTE(255*cover+shade)};
            }
        }
    }

    void paint() {
        std::copy(background.begin(),background.end(),pixels);
        const int saved=SaveDC(dc);
        const int startY=pad+inset;
        IntersectClipRect(dc,pad,startY,width-pad,height-startY);
        SetBkMode(dc,TRANSPARENT);
        for (int i=0;i<int(rows.size());++i) {
            const int y=startY+offsets[i]-scroll;
            const int bottom=startY+offsets[i+1]-scroll;
            if (bottom<=startY || y>=height-startY || bottom==y) continue;
            const auto& row=rows[i];
            if (row.id==ShellAction && row.disabled) {
                const int mid=(y+bottom)/2;
                fill(dc,{pad+window.px(47),mid-window.px(3),pad+window.px(156),mid+window.px(3)},RGB(215,219,223));
                continue;
            }
            if (row.title.empty()) {
                const int mid=(y+bottom)/2;
                fill(dc,{pad+window.px(18),mid,width-pad-window.px(18),mid+1},RGB(213,216,219));
                continue;
            }
            const bool selected=i==hot;
            if (selected) window.glass(dc,{pad+inset,y,width-pad-inset,bottom},Material::MenuHighlight);
            const auto color=row.disabled?RGB(143,145,147):selected?white:ink;
            const RECT symbol{pad+window.px(12),y,pad+window.px(44),bottom};
            bool painted=false;
            BITMAP bm{};
            if (row.bitmap && GetObjectW(row.bitmap,sizeof(bm),&bm)) {
                const int side=window.px(16);
                const auto image=CreateCompatibleDC(dc);
                const auto old=SelectObject(image,row.bitmap);
                const BLENDFUNCTION blend{AC_SRC_OVER,0,255,BYTE(bm.bmBitsPixel==32?AC_SRC_ALPHA:0)};
                painted=GdiAlphaBlend(dc,pad+window.px(20),(y+bottom-side)/2,side,side,image,0,0,bm.bmWidth,bm.bmHeight,blend);
                SelectObject(image,old);
                DeleteDC(image);
            }
            if (row.id>=tagMenuBase && row.id<tagMenuBase+allTags) {
                tagDot(dc,(symbol.left+symbol.right)/2,(y+bottom)/2,window.px(16),row.id-tagMenuBase);
                if (row.checked) label(dc,{width-pad-window.px(46),y,width-pad-window.px(14),bottom},L"\uE73E",window.icons,color,DT_CENTER);
                painted=true;
            }
            if (!painted) label(dc,symbol,row.checked?L"\uE73E":row.icon,window.icons,color,DT_CENTER);
            RECT text{pad+window.px(47),y,width-pad-window.px(22),bottom};
            if (!row.rows.empty()) {
                label(dc,text,L"\uE76C",window.symbolSmall,color,DT_RIGHT);
                text.right-=window.px(20);
            }
            if (!row.shortcut.empty()) {
                label(dc,text,row.shortcut,window.captionFont,selected || row.disabled?color:muted,DT_RIGHT);
                SIZE size;
                GetTextExtentPoint32W(dc,row.shortcut.data(),int(row.shortcut.size()),&size);
                text.right-=size.cx+window.px(12);
            }
            label(dc,text,row.title,window.font,color);
        }
        RestoreDC(dc,saved);
        if (limit) {
            const int length=height-2*startY;
            const int thumb=std::max(window.px(16),MulDiv(length,length,length+limit));
            const int y=startY+MulDiv(scroll,length-thumb,limit);
            fill(dc,{width-pad-window.px(7),y,width-pad-window.px(5),y+thumb},RGB(153,156,159));
        }
        GdiFlush();
        // GDI 文字和分隔线写入时会清空 alpha，保留圆角外的预乘阴影。
        for (int y=startY;y<height-startY;++y)
            for (int x=pad+inset;x<width-pad-window.px(4);++x) pixels[y*width+x].rgbReserved=255;
        content.assign(pixels,pixels+width*height);
    }

    bool frame(double now) {
        const float t=window.animate?std::min(1.f,float(now-start)/(closing?140.f:215.f)):1.f;
        const float remaining=1-t;
        visibility=closing?from*(1-t*t):1-remaining*remaining*remaining;
        if (visibility>=1) std::copy(content.begin(),content.end(),pixels);
        if (visibility<1) {
            using namespace Gdiplus;
            Bitmap source(width,height,width*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(content.data()));
            Bitmap target(width,height,width*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels));
            Graphics g(&target);
            g.Clear(Color(0U));
            g.SetInterpolationMode(InterpolationModeBilinear);
            const float scale=1-.085f*(1-visibility);
            const float x=float(opensLeft?width-pad:pad);
            const float y=float(opensUp?height-pad:pad);
            g.DrawImage(&source,RectF(x*(1-scale),y*(1-scale),width*scale,height*scale));
        }
        POINT origin{},destination{box.left-pad,box.top-pad};
        SIZE size{width,height};
        BLENDFUNCTION blend{AC_SRC_OVER,0,BYTE(247*visibility),AC_SRC_ALPHA};
        UpdateLayeredWindow(layer,nullptr,&destination,&size,dc,&origin,0,&blend,ULW_ALPHA);
        return t<1;
    }
};
}

struct Menu {
    Window& window;
    Popup root;
    Command source;
    POINT origin;
    RECT work;
    std::list<Panel> panels,leaving;
    int result=0;
    double expandAt=0;
    const Popup* pressed=nullptr;
    Path file;
    vector<LPCWSTR> folderVerbs;
    std::shared_ptr<ShellActions> extensions;
    int firstAction=0;
    vector<ComPtr<IAssocHandler>> handlers;
    int appIndex=-1;

    Menu(Window& owner,Popup popup,POINT point,Command command)
        :window(owner),root(std::move(popup)),source(command),origin(point) {
        if (source==More && ListView_GetSelectedCount(owner.pane().list)) loadActions();
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromPoint(point,MONITOR_DEFAULTTONEAREST),&monitor);
        work=monitor.rcWork;
        InflateRect(&work,-window.px(8),-window.px(8));
        panels.emplace_back(window,root,point,work,nullptr);
        SetTimer(window.hwnd,menuTimer,15,nullptr);
    }

    ~Menu() {
        if (extensions) SetEvent(extensions->done);
    }

    void loadActions() {
        const auto at=std::ranges::find(root.rows,UINT(ShellMenu),&Popup::id);
        if (at==root.rows.end()) return;
        firstAction=int(at-root.rows.begin());
        const auto& pane=window.pane();
        auto paths=pane.selected();
        if (paths.size()==1) file=paths.front();
        if (pane.visible[ListView_GetNextItem(pane.list,-1,LVNI_SELECTED)]->directory()) {
            if (paths.size()!=1 || file==file.root_path()) return;
            // 部分目录扩展在后台 STA 中等待主线程，只读取已注册的静态命令。
            for (const auto verb:{L"git_shell",L"VSCode",L"PyCharm",L"Cursor",L"git_gui",L"ZCode.OpenInZCode"}) {
                const auto key=wstring(L"Directory\\shell\\")+verb;
                WCHAR title[256]{};
                DWORD size=sizeof(title);
                if (RegGetValueW(HKEY_CLASSES_ROOT,key.c_str(),nullptr,RRF_RT_REG_SZ,nullptr,title,&size)!=ERROR_SUCCESS ||
                    !title[0] || title[0]==L'@') continue;
                if (RegGetValueW(HKEY_CLASSES_ROOT,(key+L"\\command").c_str(),nullptr,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,nullptr,nullptr)!=ERROR_SUCCESS) continue;
                if (RegGetValueW(HKEY_CLASSES_ROOT,key.c_str(),L"LegacyDisable",RRF_RT_ANY,nullptr,nullptr,nullptr)==ERROR_SUCCESS) continue;
                wstring name=title;
                std::erase(name,L'&');
                const auto icon=std::wstring_view(verb).starts_with(L"git_")?L"\uE756":L"\uE943";
                root.rows.insert(root.rows.begin()+firstAction+folderVerbs.size(),Popup{FolderAction,name,L"",icon});
                folderVerbs.push_back(verb);
                if (folderVerbs.size()==actionCount) break;
            }
            return;
        }
        root.rows.insert(at,actionCount,Popup{ShellAction,L" ",L"",L"\uECAA",false,true});
        extensions=std::make_shared<ShellActions>();
        ++window.shellWorkers;
        std::thread([actions=extensions,hwnd=window.hwnd,paths=std::move(paths),point=origin] {
            const auto hr=OleInitialize(nullptr);
            if (FAILED(hr)) {
                actions->ready=ShellActions::Stage::Complete;
                PostMessageW(hwnd,ShellActionsReady,0,0);
            }
            if (SUCCEEDED(hr)) {
                actions->read(hwnd,paths,point);
                OleUninitialize();
            }
            PostMessageW(hwnd,ShellActionsFinished,0,0);
        }).detach();
    }

    void populateActions() {
        const auto stage=extensions->ready.exchange(ShellActions::Stage::Waiting);
        if (stage==ShellActions::Stage::Waiting) return;
        auto& sheet=panels.front();
        const int count=stage==ShellActions::Stage::Archive?2:extensions->filled;
        for (int i=0;i<count;++i) root.rows[firstAction+i]=extensions->actions[i].row;
        if (stage==ShellActions::Stage::Complete && count<actionCount) {
            const int step=window.px(33);
            for (int i=firstAction+count+1;i<int(sheet.offsets.size());++i)
                sheet.offsets[i]-=step*(std::min(i,firstAction+actionCount)-firstAction-count);
            const int removed=step*(actionCount-count);
            const int shrink=std::max(0,removed-sheet.limit);
            sheet.limit=std::max(0,sheet.limit-removed);
            sheet.scroll=std::min(sheet.scroll,sheet.limit);
            sheet.box.bottom-=shrink;
            sheet.height-=shrink;
            if (shrink) sheet.frost();
            if (sheet.hot>=firstAction+actionCount) {
                pressed=nullptr;
                sheet.hot=-1;
                expandAt=0;
            }
        }
        sheet.paint();
        sheet.frame(animationTime());
    }

    void dismiss(std::list<Panel>::iterator first) {
        expandAt=0;
        pressed=nullptr;
        for (auto i=first;i!=panels.end();++i) {
            i->closing=true;
            i->from=i->visibility;
            i->start=animationTime();
        }
        leaving.splice(leaving.end(),panels,first,panels.end());
        SetTimer(window.hwnd,menuTimer,15,nullptr);
    }

    void select(Panel& sheet,int index) {
        sheet.hot=index;
        if (index>=0) {
            const int visible=sheet.offsets.back()-sheet.limit;
            sheet.scroll=std::clamp(sheet.scroll,sheet.offsets[index+1]-visible,sheet.offsets[index]);
        }
        sheet.paint();
        sheet.frame(animationTime());
    }

    void loadApplications(Popup& apps) {
        ComPtr<IEnumAssocHandlers> choices;
        if (SHAssocEnumHandlers(file.extension().c_str(),ASSOC_FILTER_RECOMMENDED,&choices)!=S_OK) return;
        auto options=std::move(apps.rows);
        ComPtr<IAssocHandler> handler;
        ULONG fetched;
        while (choices->Next(1,&handler,&fetched)==S_OK) {
            PWSTR name{};
            if (handler->GetUIName(&name)!=S_OK) continue;
            apps.add(OpenWith,name,L"\uECAA");
            CoTaskMemFree(name);
            handlers.push_back(std::move(handler));
        }
        if (!handlers.empty()) apps.divider();
        for (auto& option:options) apps.rows.push_back(std::move(option));
    }

    void openFile() const {
        if (result==ChooseApp || result==FolderAction) {
            SHELLEXECUTEINFOW info{sizeof(info)};
            info.hwnd=window.hwnd;
            info.fMask=SEE_MASK_INVOKEIDLIST|SEE_MASK_ASYNCOK|SEE_MASK_FLAG_NO_UI;
            info.lpVerb=result==ChooseApp?L"openas":folderVerbs[appIndex-firstAction];
            info.lpFile=file.c_str();
            info.nShow=SW_SHOWNORMAL;
            if (!ShellExecuteExW(&info)) {
                const auto error=GetLastError();
                if (error!=ERROR_CANCELLED) showError(window.hwnd,errorText(error));
            }
            return;
        }
        if (appIndex<int(handlers.size())) {
            ComPtr<IShellItem> item;
            ComPtr<IDataObject> data;
            auto hr=SHCreateItemFromParsingName(file.c_str(),nullptr,IID_PPV_ARGS(&item));
            if (SUCCEEDED(hr)) hr=item->BindToHandler(nullptr,BHID_DataObject,IID_PPV_ARGS(&data));
            if (SUCCEEDED(hr)) hr=handlers[appIndex]->Invoke(data.Get());
            if (FAILED(hr) && hr!=HRESULT_FROM_WIN32(ERROR_CANCELLED)) showError(window.hwnd,errorText(hr));
            return;
        }
        ComPtr<IFileOpenDialog> dialog;
        auto hr=CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog));
        const COMDLG_FILTERSPEC filter{tr(Text::Application),L"*.exe"};
        if (SUCCEEDED(hr)) hr=dialog->SetTitle(tr(Text::ChooseApp));
        if (SUCCEEDED(hr)) hr=dialog->SetFileTypes(1,&filter);
        if (SUCCEEDED(hr)) hr=dialog->SetOptions(FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_STRICTFILETYPES|FOS_DONTADDTORECENT);
        if (SUCCEEDED(hr)) hr=dialog->Show(window.hwnd);
        if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
        ComPtr<IShellItem> program;
        if (SUCCEEDED(hr)) hr=dialog->GetResult(&program);
        PWSTR executable{};
        if (SUCCEEDED(hr)) hr=program->GetDisplayName(SIGDN_FILESYSPATH,&executable);
        if (FAILED(hr)) return showError(window.hwnd,errorText(hr));
        const wstring programPath(executable);
        CoTaskMemFree(executable);
        auto arguments=L"\""+programPath+L"\" \""+file.native()+L"\"";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(programPath.c_str(),arguments.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&process))
            return showError(window.hwnd,errorText(GetLastError()));
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }

    void activate(bool keyboard) {
        auto& sheet=panels.back();
        expandAt=0;
        if (sheet.hot<0) return;
        auto& row=sheet.rows[sheet.hot];
        if (row.rows.empty()) {
            result=row.id;
            if (source==More && result==ShellAction) {
                extensions->choice=extensions->actions[sheet.hot-firstAction].verb;
                if (GetKeyState(VK_SHIFT)<0) extensions->modifiers|=CMIC_MASK_SHIFT_DOWN;
                if (GetKeyState(VK_CONTROL)<0) extensions->modifiers|=CMIC_MASK_CONTROL_DOWN;
                result=0;
            }
            if (source==More && (result==OpenWith || result==ChooseApp || result==FolderAction)) appIndex=sheet.hot;
            dismiss(panels.begin());
            return;
        }
        if (row.id==OpenWith && handlers.empty()) loadApplications(row);
        POINT point{sheet.box.right,sheet.box.top+sheet.offsets[sheet.hot]-sheet.scroll};
        panels.emplace_back(window,row,point,work,&sheet.box);
        if (keyboard) select(panels.back(),0);
        SetTimer(window.hwnd,menuTimer,15,nullptr);
    }

    void tick() {
        if (expandAt && animationTime()>=expandAt) activate(false);
        const auto now=animationTime();
        leaving.remove_if([&](Panel& sheet) {return !sheet.frame(now);});
        bool running=false;
        for (auto& sheet:panels) {
            if (sheet.visibility<1 && sheet.frame(now)) running=true;
        }
        if (!running && leaving.empty() && !expandAt) KillTimer(window.hwnd,menuTimer);
    }

    void mouse(UINT msg,WPARAM w,POINT point) {
        if (panels.empty()) return;
        const bool down=msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN;
        const bool up=msg==WM_LBUTTONUP || msg==WM_RBUTTONUP;
        auto target=std::find_if(panels.rbegin(),panels.rend(),[&](const Panel& sheet) {
            return PtInRect(&sheet.box,point);
        });
        if (target==panels.rend()) {
            if (down) dismiss(panels.begin());
            if (up) pressed=nullptr;
            if (msg==WM_MOUSEMOVE && expandAt) {
                expandAt=0;
                select(panels.back(),-1);
            }
            return;
        }
        auto& sheet=*target;
        if (msg==WM_MOUSEWHEEL) {
            if (!sheet.limit) return;
            dismiss(target.base());
            sheet.scroll=std::clamp(sheet.scroll-window.px(66)*GET_WHEEL_DELTA_WPARAM(w)/120,0,sheet.limit);
            select(sheet,-1);
            return;
        }
        if (point.y<sheet.box.top+sheet.inset || point.y>=sheet.box.bottom-sheet.inset) return;
        const int y=point.y-sheet.box.top-sheet.inset+sheet.scroll;
        const int index=int(std::upper_bound(sheet.offsets.begin(),sheet.offsets.end(),y)-sheet.offsets.begin())-1;
        const auto& row=sheet.rows[index];
        const int hot=row.disabled || row.title.empty()?-1:index;
        if (sheet.hot!=hot) {
            dismiss(target.base());
            select(sheet,hot);
            if (!row.rows.empty()) expandAt=animationTime()+165;
        }
        if (hot<0) return;
        if (down) pressed=&row;
        if (up && pressed==&row && &sheet==&panels.back()) activate(false);
        if (up) pressed=nullptr;
    }
};

HRESULT sendToCompressedFolder(const vector<Path>& paths) {
    const auto sendTo=knownFolder(FOLDERID_SendTo);
    if (sendTo.empty()) return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    WIN32_FIND_DATAW entry;
    const auto search=FindFirstFileW((sendTo/L"*.ZFSendToTarget").c_str(),&entry);
    if (search==INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    FindClose(search);

    ComPtr<IShellItem> item;
    HRESULT hr=SHCreateItemFromParsingName((sendTo/entry.cFileName).c_str(),nullptr,IID_PPV_ARGS(&item));
    if (FAILED(hr)) return hr;
    ComPtr<IDropTarget> target;
    hr=item->BindToHandler(nullptr,BHID_SFUIObject,IID_PPV_ARGS(&target));
    if (FAILED(hr)) return hr;
    ComPtr<IDataObject> data;
    hr=bindSelection(paths,BHID_DataObject,IID_PPV_ARGS(&data));
    if (FAILED(hr)) return hr;
    DWORD effect=DROPEFFECT_COPY;
    hr=target->DragEnter(data.Get(),MK_LBUTTON,{},&effect);
    if (FAILED(hr)) return hr;
    if (!(effect&DROPEFFECT_COPY)) {
        target->DragLeave();
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    return target->Drop(data.Get(),0,{},&effect);
}

void Window::multiProperties(const vector<Path>& paths) {
    ComPtr<IDataObject> items;
    auto hr=bindSelection(paths,BHID_DataObject,IID_PPV_ARGS(&items));
    if (SUCCEEDED(hr)) hr=SHMultiFileProperties(items.Get(),0);
    if (FAILED(hr)) showError(hwnd,errorText(hr));
}

void Window::dragSelection(int side) {
    focus(side);
    const auto paths=pane().selected();
    if (paths.empty()) return;
    ComPtr<IDataObject> dataObject;
    const auto hr=bindSelection(paths,BHID_DataObject,IID_PPV_ARGS(&dataObject));
    if (FAILED(hr)) return showError(hwnd,errorText(hr));
    DWORD effect=0;
    ++shellWorkers;
    SHDoDragDrop(hwnd,dataObject.Get(),nullptr,DROPEFFECT_COPY|DROPEFFECT_MOVE|DROPEFFECT_LINK,&effect);
    --shellWorkers;
    if (closing) PostMessageW(hwnd,WM_CLOSE,0,0);
    if (effect==DROPEFFECT_MOVE) {
        recordEdit({});
        refresh(side);
    }
}

void Window::shellMenu(POINT point,bool extended) {
    const auto paths=pane().selected();
    const auto directory=paths.empty()?tab().path:paths.front().parent_path();
    ComPtr<IContextMenu> context;
    HRESULT hr=S_OK;
    if (paths.empty()) {
        ComPtr<IShellItem> item;
        ComPtr<IShellFolder> folder;
        hr=SHCreateItemFromParsingName(directory.c_str(),nullptr,IID_PPV_ARGS(&item));
        if (SUCCEEDED(hr)) hr=item->BindToHandler(nullptr,BHID_SFObject,IID_PPV_ARGS(&folder));
        if (SUCCEEDED(hr)) hr=folder->CreateViewObject(hwnd,IID_PPV_ARGS(&context));
    }
    if (!paths.empty()) hr=bindSelection(paths,BHID_SFUIObject,IID_PPV_ARGS(&context));
    if (FAILED(hr)) return showError(hwnd,tr(Text::ShellError)+errorText(hr));

    const auto native=CreatePopupMenu();
    if (!native) return showError(hwnd,errorText(GetLastError()));
    constexpr UINT first=1;
    UINT flags=CMF_EXPLORE;
    if (!paths.empty()) flags|=CMF_CANRENAME|CMF_ITEMMENU;
    if (extended) flags|=CMF_EXTENDEDVERBS;
    hr=context->QueryContextMenu(native,0,first,0x7fff,flags);
    if (FAILED(hr) || !GetMenuItemCount(native)) {
        DestroyMenu(native);
        return showError(hwnd,FAILED(hr)?errorText(hr):tr(Text::NoShellAction));
    }
    // 资源管理器将 opennewwindow 标为 OnlyInBrowserWindow，独立宿主需自行接入。
    constexpr UINT openWindow=0x8000;
    if (paths.size()==1 && pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->directory()) {
        HKEY key;
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT,L"Folder\\shell\\opennewwindow",0,KEY_READ,&key)==ERROR_SUCCESS) {
            WCHAR resource[256]{},title[256]{};
            DWORD size=sizeof(resource);
            if (RegGetValueW(key,nullptr,L"OnlyInBrowserWindow",RRF_RT_ANY,nullptr,nullptr,nullptr)==ERROR_SUCCESS &&
                RegGetValueW(key,nullptr,L"MUIVerb",RRF_RT_REG_SZ,nullptr,resource,&size)==ERROR_SUCCESS &&
                SUCCEEDED(SHLoadIndirectString(resource,title,ARRAYSIZE(title),nullptr))) {
                InsertMenuW(native,1,MF_BYPOSITION|MF_STRING,openWindow,title);
            }
            RegCloseKey(key);
        }
    }
    SetWindowSubclass(hwnd,shellProcedure,1,reinterpret_cast<DWORD_PTR>(context.Get()));
    const UINT choice=TrackPopupMenuEx(native,TPM_RETURNCMD|TPM_RIGHTBUTTON,point.x,point.y,hwnd,nullptr);
    RemoveWindowSubclass(hwnd,shellProcedure,1);
    DestroyMenu(native);
    if (!choice) return;
    if (choice==openWindow) {launch(paths.front());return;}

    WCHAR verb[128]{};
    if (context->GetCommandString(choice-first,GCS_VERBW,nullptr,reinterpret_cast<LPSTR>(verb),ARRAYSIZE(verb))==S_OK &&
        _wcsicmp(verb,L"rename")==0) return command(Rename);

    DWORD modifiers=0;
    if (GetKeyState(VK_SHIFT)<0) modifiers|=CMIC_MASK_SHIFT_DOWN;
    if (GetKeyState(VK_CONTROL)<0) modifiers|=CMIC_MASK_CONTROL_DOWN;
    invokeCommand(hwnd,context.Get(),choice,directory,point,modifiers);
}

void Window::openMenu(Popup popup,POINT point,Command source) {
    SendMessageW(tooltips,TTM_POP,0,0);
    popupMenu=std::make_shared<Menu>(*this,std::move(popup),point,source);
    SetCapture(hwnd);
}

bool Window::menuKey(WPARAM key) {
    auto& menu=*popupMenu;
    if (menu.panels.empty()) return true;
    menu.expandAt=0;
    auto& sheet=menu.panels.back();
    if (key==VK_ESCAPE || key==VK_LEFT) {
        if (key==VK_ESCAPE || menu.panels.size()>1) menu.dismiss(std::prev(menu.panels.end()));
        return true;
    }
    if (key==VK_MENU || key==VK_F10) {
        menu.dismiss(menu.panels.begin());
        return true;
    }
    if (key==VK_RETURN || key==VK_SPACE || key==VK_RIGHT) {
        if (key!=VK_RIGHT || (sheet.hot>=0 && !sheet.rows[sheet.hot].rows.empty())) menu.activate(true);
        return true;
    }
    if (key!=VK_UP && key!=VK_DOWN && key!=VK_HOME && key!=VK_END) return true;
    const int step=key==VK_UP || key==VK_END?-1:1;
    const int count=int(sheet.rows.size());
    const bool reset=key==VK_HOME || key==VK_END || sheet.hot<0;
    int index=reset?(step<0?0:count-1):sheet.hot;
    for (int visited=0;visited<count;++visited) {
        index=(index+step+count)%count;
        if (sheet.rows[index].disabled || sheet.rows[index].title.empty()) continue;
        menu.select(sheet,index);
        break;
    }
    return true;
}

bool Window::menuMessage(UINT msg,WPARAM w,LPARAM l) {
    auto& menu=*popupMenu;
    if (msg==ShellActionsReady) {
        if (menu.extensions && !menu.panels.empty()) menu.populateActions();
        return true;
    }
    if (msg==WM_TIMER && w==menuTimer) {
        menu.tick();
        if (!menu.panels.empty() || !menu.leaving.empty()) return true;
        const auto closed=std::move(popupMenu);
        if (GetCapture()==hwnd) ReleaseCapture();
        if (closed->source==More && (closed->result==Extract || closed->result==ExtractTo)) {
            const auto& file=closed->file;
            const auto parent=closed->result==Extract?file.parent_path():chooseFolder(hwnd,tr(Text::ExtractDestination),file.parent_path());
            if (parent.empty()) return true;
            auto name=file.stem();
            if (lower(file.filename().native()).ends_with(L".tar.gz")) name=name.stem();
            if (!validName(name.native())) name=tr(Text::ExtractFiles);
            queue({Extract,{file},parent/name});
            return true;
        }
        if (closed->appIndex>=0) closed->openFile();
        if (closed->result && closed->appIndex<0) chooseMenu(closed->source,closed->result,closed->origin);
        return true;
    }
    if (msg==WM_CAPTURECHANGED || msg==WM_CANCELMODE || msg==WM_DPICHANGED ||
        msg==WM_SIZE || (msg==WM_ACTIVATE && LOWORD(w)==WA_INACTIVE)) {
        if (!menu.panels.empty()) menu.dismiss(menu.panels.begin());
        return false;
    }
    if (msg==WM_MOUSEMOVE || msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN ||
        msg==WM_LBUTTONUP || msg==WM_RBUTTONUP || msg==WM_MOUSEWHEEL) {
        POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (msg!=WM_MOUSEWHEEL) ClientToScreen(hwnd,&point);
        menu.mouse(msg,w,point);
        return true;
    }
    return false;
}
