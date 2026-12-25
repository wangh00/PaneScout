#include "glass.h"
#include "menu.h"
#include "filesystem/remote.h"
#include <windowsx.h>

void Window::beginRename(int side,int row) {
    auto& p=panes[side];
    const auto path=p.visible[row]->path();
    if (isRemote(path)) {
        focus(side);
        return command(Rename);
    }
    inlineName={path};
    if (!identity(path,inlineName.volume,inlineName.id)) {
        showError(hwnd,tr(Text::IdentityError)+path.native());
        return;
    }
    editing=true;
    PostMessageW(hwnd,PrepareRename,side,row);
}

void Window::finishRename(int side,LPCWSTR name,int next) {
    editing=false;
    if (!name || !*name) return;
    if (!validName(name)) return showError(hwnd,tr(Text::InvalidFilename));
    inlineName.after=inlineName.before.parent_path()/name;
    auto& p=panes[side];
    const bool advance=next>=0 && next<int(p.visible.size());
    const auto target=advance?p.visible[next]->path():inlineName.after;
    if (inlineName.before!=inlineName.after) {
        Changes changes{inlineName};
        if (!applyNames(hwnd,changes,false)) return;
        updateTagPaths(changes,false);
        recordEdit({Rename,std::move(changes)});
    }
    if (inlineName.before==inlineName.after && !advance) return;
    if (advance) p.renameNew=target;
    p.current().selection={target.native()};
    PostMessageW(hwnd,RenameDone,side,0);
}

void Window::crumbMenu(int side,int index) {
    auto& p=panes[side];
    const auto parent=p.crumbs[index].second;
    if (isRemote(parent) || parent==L"remote:") {
        focus(side);
        return navigate(parent);
    }
    if (PathIsUNCW(parent.c_str()) && !parent.has_relative_path()) {
        focus(side);
        return openLocation(parent);
    }
    POINT point{p.arrows[index].left,p.arrows[index].bottom+px(6)};
    ClientToScreen(p.address,&point);
    focus(side);
    crumbChoices.clear();
    const auto generation=++crumbGeneration;
    ++shellWorkers;
    std::thread([window=hwnd,generation,parent,point,showHidden=hidden] {
        vector<Path> children;
        WIN32_FIND_DATAW item{};
        const auto find=FindFirstFileExW((parent/L"*").c_str(),FindExInfoBasic,&item,
                                         FindExSearchLimitToDirectories,nullptr,FIND_FIRST_EX_LARGE_FETCH);
        if (find!=INVALID_HANDLE_VALUE) {
            do {
                if (!(item.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) continue;
                if (visibilityOf(item.dwFileAttributes)&~showHidden) continue;
                if (!wcscmp(item.cFileName,L".") || !wcscmp(item.cFileName,L"..")) continue;
                children.push_back(parent/item.cFileName);
            } while (FindNextFileW(find,&item));
            FindClose(find);
        }
        std::ranges::sort(children,[](const Path& a,const Path& b){return StrCmpLogicalW(a.c_str(),b.c_str())<0;});
        auto* result=new CrumbResult{generation,point,std::move(children)};
        PostMessageW(window,CrumbsReady,0,reinterpret_cast<LPARAM>(result));
    }).detach();
}

void Window::showCrumbs(CrumbResult& result) {
    if (result.generation!=crumbGeneration || closing || popupMenu || tool!=Tool::Browse) return;
    crumbChoices=std::move(result.paths);
    Popup menu;
    for (int i=0;i<int(crumbChoices.size());++i) {
        const auto& path=crumbChoices[i];
        menu.add(i+1,path.filename().native(),L"\uE8B7",L"",path==tab().path);
    }
    if (menu.rows.empty()) {
        menu.add(0,tr(Text::NoSubfolders),L"");
        menu.rows.back().disabled=true;
    }
    openMenu(std::move(menu),result.point,CrumbMenu);
}

void Window::tabAction(int action) {
    auto& p=pane();
    auto& current=p.tabs[menuTab];
    if (action==1) {
        current.pinned=!current.pinned;
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    if (action==2) return command(CloseTab,menuTab);
    if (action==6) return moveTab(active,menuTab,nullptr,0);
    if (action==3) {
        if (menuTab==p.index) p.remember();
        auto copy=current;
        copy.pinned=false;
        p.tabs.insert(p.tabs.begin()+menuTab+1,std::move(copy));
        if (p.index>menuTab) ++p.index;
        return selectTab(menuTab+1,true);
    }
    p.remember();
    const bool replace=p.index!=menuTab && !p.current().pinned && (action==4 || p.index>menuTab);
    int selected=replace?menuTab:p.index;
    for (int i=int(p.tabs.size())-1;i>=0;--i) {
        if (i==menuTab || p.tabs[i].pinned || (action==5 && i<menuTab)) continue;
        p.closed.push_back(std::move(p.tabs[i]));
        if (p.closed.size()>12) p.closed.erase(p.closed.begin());
        p.tabs.erase(p.tabs.begin()+i);
        if (i<selected) --selected;
    }
    p.index=selected;
    hits.clear();
    tabMotion={};
    if (replace) start(active);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::moveTab(int side,int index,Window* target,int to) {
    auto& source=panes[side];
    const bool single=source.tabs.size()==1;
    if (source.tabs[index].suspended) return;
    if (single && !dual && (transfer || shellWorkers || !target)) return;
    if (index==source.index) source.remember();
    if (!target && !launch(source.tabs[index].path,&source.tabs[index])) return;
    if (target) {
        auto& dest=target->panes[to];
        dest.tabs.push_back(source.tabs[index]);
        target->active=to;
        const bool computer=target->tool==Tool::Computer;
        if (computer) {
            dest.index=int(dest.tabs.size())-1;
            target->showTool(Tool::Browse);
        }
        if (!computer) target->selectTab(int(dest.tabs.size())-1);
        SetForegroundWindow(target->hwnd);
    }
    if (single && !dual) {
        reopenWindows=false;
        SendMessageW(hwnd,WM_CLOSE,0,0);
        return;
    }
    if (single) {
        source.tabs[index].pinned=false;
        active=side;
        command(CloseTab,index);
        return;
    }
    source.tabs.erase(source.tabs.begin()+index);
    if (index==source.index) {
        source.index=std::min(index,int(source.tabs.size())-1);
        source.width=0;
        start(side);
    }
    if (index<source.index) --source.index;
    hits.clear();
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::finishDrag(POINT point) {
    const int index=dragIndex,side=dragSide,destination=dragTarget;
    const bool moved=moving;
    const auto action=Command(drag);
    ReleaseCapture();
    if (!moved) {
        if (tool==Tool::Browse) focus(side);
        command(action,index);
        return;
    }
    if (action==Place) {
        const int offset=int(places.size());
        if (destination<offset || destination==index) return;
        auto pin=std::move(pins[index-offset]);
        pins.erase(pins.begin()+index-offset);
        pins.insert(pins.begin()+destination-offset,std::move(pin));
        saveSettings(L"pins");
        hits.clear();
        InvalidateRect(hwnd,&sidebar,FALSE);
        return;
    }
    auto& p=panes[side];
    RECT boundsRect;
    GetClientRect(hwnd,&boundsRect);
    POINT screen=point;
    ClientToScreen(hwnd,&screen);
    const auto over=GetAncestor(WindowFromPoint(screen),GA_ROOT);
    for (auto* other:liveWindows) {
        if (other->hwnd!=over || other->closing || !IsWindowEnabled(over)) continue;
        if (other->tool!=Tool::Browse && other->tool!=Tool::Computer) continue;
        POINT local=screen;
        ScreenToClient(over,&local);
        if (local.x<other->sidebar.right) continue;
        const int to=other->dual && local.x>=other->panes[1].area.left?1:0;
        if (other!=this || side!=to) return moveTab(side,index,other,to);
    }
    if (!PtInRect(&boundsRect,point)) {
        if (p.tabs.size()==1 && !dual) {
            SetWindowPos(hwnd,nullptr,screen.x-px(120),screen.y-px(75),0,0,SWP_NOSIZE|SWP_NOZORDER);
            return;
        }
        return moveTab(side,index,nullptr,0);
    }
    if (destination<0 || destination==index) return;
    auto movingTab=std::move(p.tabs[index]);
    p.tabs.erase(p.tabs.begin()+index);
    p.tabs.insert(p.tabs.begin()+destination,std::move(movingTab));
    const int original=p.index;
    if (original==index) p.index=destination;
    if (original>index && original<=destination) --p.index;
    if (original<index && original>=destination) ++p.index;
    tabMotion={};
    hits.clear();
    InvalidateRect(hwnd,nullptr,FALSE);
}
