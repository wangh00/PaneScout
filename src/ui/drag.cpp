#include "menu.h"
#include "filesystem/watch.h"
#include <wrl.h>

namespace {
struct Destination {
    Path path;
    HWND list{};
    POINT point{};
    int side=0;
};

Destination hitTarget(Window& window,POINT point) {
    if (window.tool!=Tool::Browse && window.tool!=Tool::Computer) return {};
    for (const auto& hit:window.hits) {
        if (!hit.enabled || !PtInRect(&hit.rect,point)) continue;
        const auto index=size_t(hit.index);
        if (hit.command==Place)
            return {index<window.places.size()?window.places[index].path:window.pins[index-window.places.size()]};
        if (hit.command==TreeOpen) return {window.tree[index].path};
        if (hit.command==DriveOpen) return {window.drives[index].path};
        if (hit.command==SwitchTab) return {window.panes[hit.side].tabs[index].path};
    }
    if (window.tool!=Tool::Browse) return {};
    for (int side=0;side<=int(window.dual);++side) {
        auto& pane=window.panes[side];
        POINT crumb=point;
        MapWindowPoints(window.hwnd,pane.address,&crumb,1);
        for (const auto& [box,path]:pane.crumbs)
            if (PtInRect(&box,crumb)) return {path};
        RECT area;
        GetClientRect(pane.list,&area);
        POINT local=point;
        MapWindowPoints(window.hwnd,pane.list,&local,1);
        if (!PtInRect(&area,local)) continue;
        const int row=pane.itemAt(local);
        if (row>=0 && pane.visible[row]->directory())
            return {pane.visible[row]->path(),pane.list,local,side};
        if (pane.current().searching() || pane.failed) return {};
        return {pane.current().path};
    }
    return {};
}

DWORD dragEffect(const vector<Path>& sources,const Path& target,DWORD keys,DWORD allowed) {
    if (target.empty() || sources.empty()) return DROPEFFECT_NONE;
    if (PathIsUNCW(target.c_str()) && !target.has_relative_path()) return DROPEFFECT_NONE;
    const bool ctrl=keys&MK_CONTROL,shift=keys&MK_SHIFT;
    if ((keys&MK_ALT) || (ctrl && shift)) return allowed&DROPEFFECT_LINK;
    bool sameVolume=true;
    for (const auto& path:sources) {
        if (under(target,path)) return DROPEFFECT_NONE;
        if (!ctrl && !_wcsicmp(path.parent_path().c_str(),target.c_str())) return DROPEFFECT_NONE;
        if (_wcsicmp(path.root_name().c_str(),target.root_name().c_str())) sameVolume=false;
    }
    if (ctrl) return allowed&DROPEFFECT_COPY;
    if (shift || (sameVolume && (allowed&DROPEFFECT_MOVE))) return allowed&DROPEFFECT_MOVE;
    return allowed&DROPEFFECT_COPY;
}

void submitDrop(Window& window,vector<Path> sources,const Path& target,DWORD effect) {
    if (!effect) return;
    const auto transfer=effect==DROPEFFECT_MOVE?Cut:Copy;
    window.queue({effect==DROPEFFECT_LINK?Shortcut:transfer,std::move(sources),target});
}

class FileDropTarget final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,IDropTarget> {
    Window& window;
    vector<Path> sources;
    Path hovering;
    ULONGLONG entered=0;
    POINT anchor{};
    bool springOpened=false,rightDrag=false;
    DWORD allowedEffects=0;
public:
    explicit FileDropTarget(Window& owner):window(owner) {}

    IFACEMETHODIMP DragEnter(IDataObject* object,DWORD keys,POINTL point,DWORD* effect) override {
        rightDrag=(keys&MK_RBUTTON)!=0;
        allowedEffects=*effect;
        FORMATETC format{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
        STGMEDIUM data{};
        if (SUCCEEDED(object->GetData(&format,&data))) {
            sources=droppedPaths(static_cast<HDROP>(data.hGlobal));
            ReleaseStgMedium(&data);
        }
        return DragOver(keys,point,effect);
    }

    IFACEMETHODIMP DragOver(DWORD keys,POINTL point,DWORD* effect) override {
        POINT client{point.x,point.y};
        ScreenToClient(window.hwnd,&client);
        if (springOpened && (abs(client.x-anchor.x)>4 || abs(client.y-anchor.y)>4)) springOpened=false;
        const auto target=hitTarget(window,client);
        if (springOpened) {
            *effect=dragEffect(sources,hovering,rightDrag?MK_CONTROL:keys,*effect);
            return S_OK;
        }
        *effect=dragEffect(sources,target.path,rightDrag?MK_CONTROL:keys,*effect);
        if (!*effect || !target.list) {
            window.trackRow(nullptr,{});
            hovering.clear();
            return S_OK;
        }
        window.trackRow(target.list,target.point);
        if (hovering!=target.path) {
            hovering=target.path;
            entered=GetTickCount64();
            return S_OK;
        }
        if (GetTickCount64()-entered>=850) {
            springOpened=true;
            anchor=client;
            window.trackRow(nullptr,{});
            window.focus(target.side);
            window.navigate(target.path);
        }
        return S_OK;
    }

    IFACEMETHODIMP DragLeave() override {
        window.trackRow(nullptr,{});
        sources.clear();
        hovering.clear();
        springOpened=false;
        return S_OK;
    }

    IFACEMETHODIMP Drop(IDataObject*,DWORD keys,POINTL point,DWORD* effect) override {
        POINT client{point.x,point.y};
        ScreenToClient(window.hwnd,&client);
        const auto destination=springOpened && abs(client.x-anchor.x)<=4 && abs(client.y-anchor.y)<=4
            ?hovering:hitTarget(window,client).path;
        if (rightDrag && !destination.empty() && !sources.empty()) {
            Popup popup;
            if (dragEffect(sources,destination,MK_CONTROL,allowedEffects))
                popup.add(Copy,tr(Text::CopyHere),L"\uE8C8");
            if (dragEffect(sources,destination,MK_SHIFT,allowedEffects))
                popup.add(Cut,tr(Text::MoveHere),L"\uE8DE");
            if (allowedEffects&DROPEFFECT_LINK) popup.add(Shortcut,tr(Text::CreateShortcut),L"\uE71B");
            popup.divider();
            popup.add(0,tr(Text::Cancel),L"\uE711");
            window.dropSources=std::move(sources);
            window.dropPath=destination;
            *effect=DROPEFFECT_NONE;
            window.openMenu(std::move(popup),{point.x,point.y},DropMenu);
            return DragLeave();
        }
        const auto action=dragEffect(sources,destination,keys,*effect);
        submitDrop(window,std::move(sources),destination,action);
        // PaneScout moves the files itself. The source must never delete them after an asynchronous drop.
        *effect=action==DROPEFFECT_MOVE?DROPEFFECT_NONE:action;
        return DragLeave();
    }
};
}

void Window::registerDrops() {
    auto target=Microsoft::WRL::Make<FileDropTarget>(*this);
    if (FAILED(RegisterDragDrop(hwnd,target.Get()))) DragAcceptFiles(hwnd,TRUE);
}

void Window::drop(HDROP files) {
    POINT point{};
    DragQueryPoint(files,&point);
    auto items=droppedPaths(files);
    DragFinish(files);
    const auto target=hitTarget(*this,point);
    DWORD keys=0;
    if (GetKeyState(VK_CONTROL)<0) keys|=MK_CONTROL;
    if (GetKeyState(VK_SHIFT)<0) keys|=MK_SHIFT;
    if (GetKeyState(VK_MENU)<0) keys|=MK_ALT;
    const auto effect=dragEffect(items,target.path,keys,DROPEFFECT_COPY|DROPEFFECT_MOVE|DROPEFFECT_LINK);
    submitDrop(*this,std::move(items),target.path,effect);
}
