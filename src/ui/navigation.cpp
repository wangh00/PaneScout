#include "glass.h"
#include "menu.h"
#include <windowsx.h>

void Window::beginRename(int side,int row) {
    auto& p=panes[side];
    const auto path=p.visible[row]->path();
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

void Window::finishDrag(POINT point) {
    const int index=dragIndex,side=dragSide,destination=dragTarget;
    const bool moved=moving;
    const auto action=Command(drag);
    ReleaseCapture();
    if (!moved) {
        focus(side);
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
    if (!PtInRect(&boundsRect,point)) {
        POINT screen=point;
        ClientToScreen(hwnd,&screen);
        if (p.tabs.size()==1 && !dual) {
            SetWindowPos(hwnd,nullptr,screen.x-px(120),screen.y-px(75),0,0,SWP_NOSIZE|SWP_NOZORDER);
            return;
        }
        if (p.tabs.size()==1 && p.tabs[index].pinned) return;
        if (index==p.index) p.remember();
        if (!launch(p.tabs[index].path,&p.tabs[index])) return;
        active=side;
        if (p.tabs.size()>1) {
            p.tabs.erase(p.tabs.begin()+index);
            const bool current=index==p.index;
            if (index<p.index) --p.index;
            if (current) {
                p.index=std::min(index,int(p.tabs.size())-1);
                p.width=0;
                start(side);
            }
            InvalidateRect(hwnd,nullptr,FALSE);
            return;
        }
        command(CloseTab,index);
        return;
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
