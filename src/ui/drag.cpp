#include "menu.h"
#include "filesystem/remote.h"
#include "filesystem/watch.h"
#include <wrl.h>
#include <roapi.h>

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
        if (hit.command==Place) {
            if (index<window.places.size()) return {window.places[index].path};
            const auto& path=window.pins[index-window.places.size()];
            if (window.pinUnavailable(path)) return {};
            return {path};
        }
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
        if (pane.failed) return {};
        const int row=pane.itemAt(local);
        if (row>=0 && pane.visible[row]->directory())
            return {pane.visible[row]->path(),pane.list,local,side};
        if (pane.current().searching()) return {};
        return {pane.current().path};
    }
    return {};
}

DWORD dragEffect(const vector<Path>& sources,const Path& target,DWORD keys,DWORD allowed) {
    if (target.empty() || sources.empty()) return DROPEFFECT_NONE;
    if (isRemote(target) || isRemote(sources.front())) {
        if (keys&(MK_SHIFT|MK_ALT)) return DROPEFFECT_NONE;
        return isRemote(target)==isRemote(sources.front())?DROPEFFECT_NONE:allowed&DROPEFFECT_COPY;
    }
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

bool offersFiles(IDataObject* object) {
    for (const auto name:{CFSTR_FILEDESCRIPTORW,CFSTR_SHELLIDLIST}) {
        FORMATETC format{CLIPFORMAT(RegisterClipboardFormatW(name)),nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
        if (object->QueryGetData(&format)==S_OK) return true;
    }
    return false;
}

DWORD copyVirtual(Window& window,IDataObject* object,Path destination,POINTL point) {
    using Microsoft::WRL::ComPtr;
    FORMATETC format{CLIPFORMAT(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW)),nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM medium{};
    if (SUCCEEDED(object->GetData(&format,&medium))) {
        Job job{Copy,{},destination};
        const auto bytes=GlobalSize(medium.hGlobal);
        const auto group=static_cast<const FILEGROUPDESCRIPTORW*>(GlobalLock(medium.hGlobal));
        const auto offset=offsetof(FILEGROUPDESCRIPTORW,fgd);
        if (group && bytes>=offset && group->cItems<=(bytes-offset)/sizeof(FILEDESCRIPTORW)) {
            job.attachments=std::make_shared<Attachments>();
            for (UINT i=0;i<group->cItems;++i) {
                const auto& file=group->fgd[i];
                const wstring name(file.cFileName,wcsnlen(file.cFileName,MAX_PATH));
                if (!validName(name) || ((file.dwFlags&FD_ATTRIBUTES) && (file.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY))) {
                    job.sources.clear();
                    break;
                }
                job.sources.emplace_back(name);
                const auto size=(Bytes(file.nFileSizeHigh)<<32)|file.nFileSizeLow;
                job.attachments->sizes.push_back((file.dwFlags&FD_FILESIZE)?size:ULLONG_MAX);
            }
        }
        if (group) GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        if (!job.sources.empty()) {
            const auto hr=RoGetAgileReference(AGILEREFERENCE_DEFAULT,IID_IDataObject,object,&job.attachments->data);
            if (FAILED(hr)) {
                showError(window.hwnd,errorText(hr));
                return DROPEFFECT_NONE;
            }
            window.queue(std::move(job));
            return DROPEFFECT_COPY;
        }
    }
    ComPtr<IShellItem> item;
    ComPtr<IShellFolder> folder;
    ComPtr<IDropTarget> target;
    ++window.shellWorkers;
    auto status=SHCreateItemFromParsingName(destination.c_str(),nullptr,IID_PPV_ARGS(&item));
    if (SUCCEEDED(status)) status=item->BindToHandler(nullptr,BHID_SFObject,IID_PPV_ARGS(&folder));
    if (SUCCEEDED(status)) status=folder->CreateViewObject(window.hwnd,IID_PPV_ARGS(&target));
    DWORD effect=DROPEFFECT_COPY;
    if (SUCCEEDED(status)) status=target->DragEnter(object,MK_CONTROL,point,&effect);
    if (SUCCEEDED(status) && !(effect&DROPEFFECT_COPY)) {
        target->DragLeave();
        status=DV_E_FORMATETC;
    }
    if (SUCCEEDED(status)) {
        effect=DROPEFFECT_COPY;
        status=target->Drop(object,MK_CONTROL,point,&effect);
    }
    if (FAILED(status) && status!=HRESULT_FROM_WIN32(ERROR_CANCELLED)) showError(window.hwnd,errorText(status));
    if (--window.shellWorkers==0 && window.closing) PostMessageW(window.hwnd,WM_CLOSE,0,0);
    return SUCCEEDED(status)?effect&DROPEFFECT_COPY:DROPEFFECT_NONE;
}

bool quickHeader(const Window& window,POINT point) {
    return std::ranges::any_of(window.hits,[&](const Hit& hit) {
        return hit.command==EditQuickAccess && PtInRect(&hit.rect,point);
    });
}

void pinFolders(Window& window,vector<Path> sources) {
    ++window.shellWorkers;
    std::thread([owner=window.hwnd,paths=std::move(sources)]() mutable {
        SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
        std::erase_if(paths,[](const Path& path){return !PathIsDirectoryW(path.c_str());});
        auto folders=std::make_unique<vector<Path>>(std::move(paths));
        if (PostMessageW(owner,PinsReady,0,reinterpret_cast<LPARAM>(folders.get()))) folders.release();
    }).detach();
}

class FileDropTarget final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,IDropTarget> {
    Window& window;
    vector<Path> sources;
    Path hovering;
    ULONGLONG entered=0,scrolled=0;
    bool virtualFiles=false,canPin=false;
    POINT anchor{};
    bool springOpened=false,rightDrag=false;
    DWORD allowedEffects=0;
public:
    explicit FileDropTarget(Window& owner):window(owner) {}

    IFACEMETHODIMP DragEnter(IDataObject* object,DWORD keys,POINTL point,DWORD* effect) override {
        rightDrag=(keys&MK_RBUTTON)!=0;
        allowedEffects=*effect;
        FORMATETC format{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
        FORMATETC remote{remoteFormat(),nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
        if (object->QueryGetData(&remote)==S_OK) format=remote;
        STGMEDIUM data{};
        if (SUCCEEDED(object->GetData(&format,&data))) {
            sources=droppedPaths(static_cast<HDROP>(data.hGlobal));
            ReleaseStgMedium(&data);
        }
        virtualFiles=sources.empty() && offersFiles(object);
        canPin=(allowedEffects&(DROPEFFECT_LINK|DROPEFFECT_COPY)) && !sources.empty() && !isRemote(sources.front());
        return DragOver(keys,point,effect);
    }

    IFACEMETHODIMP DragOver(DWORD keys,POINTL point,DWORD* effect) override {
        POINT client{point.x,point.y};
        ScreenToClient(window.hwnd,&client);
        if (springOpened && (abs(client.x-anchor.x)>4 || abs(client.y-anchor.y)>4)) springOpened=false;
        const auto now=GetTickCount64();
        if (window.tool==Tool::Browse && !springOpened && now-scrolled>=90 && (virtualFiles || !sources.empty())) {
            for (int side=0;side<=int(window.dual);++side) {
                const auto list=window.panes[side].list;
                RECT area;
                GetClientRect(list,&area);
                MapWindowPoints(list,window.hwnd,reinterpret_cast<POINT*>(&area),2);
                if (!PtInRect(&area,client)) continue;
                const auto step=window.px(36);
                const int direction=(client.y>area.bottom-step)-(client.y<area.top+step);
                if (direction && ListView_Scroll(list,0,direction*step)) {
                    scrolled=now;
                    hovering.clear();
                }
            }
        }
        if (canPin && quickHeader(window,client)) {
            window.trackRow(nullptr,{});
            hovering.clear();
            springOpened=false;
            *effect=allowedEffects&DROPEFFECT_LINK?DROPEFFECT_LINK:DROPEFFECT_COPY;
            return S_OK;
        }
        const auto target=hitTarget(window,client);
        const auto& path=springOpened?hovering:target.path;
        *effect=virtualFiles?(!path.empty()?allowedEffects&DROPEFFECT_COPY:DROPEFFECT_NONE):
            dragEffect(sources,path,rightDrag?MK_CONTROL:keys,allowedEffects);
        if (springOpened) return S_OK;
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
        virtualFiles=canPin=false;
        sources.clear();
        hovering.clear();
        springOpened=false;
        return S_OK;
    }

    IFACEMETHODIMP Drop(IDataObject* object,DWORD keys,POINTL point,DWORD* effect) override {
        POINT client{point.x,point.y};
        ScreenToClient(window.hwnd,&client);
        if (canPin && quickHeader(window,client)) {
            pinFolders(window,std::move(sources));
            *effect=allowedEffects&DROPEFFECT_LINK?DROPEFFECT_LINK:DROPEFFECT_COPY;
            return DragLeave();
        }
        const auto destination=springOpened && abs(client.x-anchor.x)<=4 && abs(client.y-anchor.y)<=4
            ?hovering:hitTarget(window,client).path;
        if (virtualFiles) {
            const bool copy=!destination.empty() && (allowedEffects&DROPEFFECT_COPY);
            DragLeave();
            *effect=copy?copyVirtual(window,object,destination,point):DROPEFFECT_NONE;
            return S_OK;
        }
        if (rightDrag && !destination.empty() && !sources.empty()) {
            Popup popup;
            if (dragEffect(sources,destination,MK_CONTROL,allowedEffects))
                popup.add(Copy,tr(Text::CopyHere),L"\uE8C8");
            if (dragEffect(sources,destination,MK_SHIFT,allowedEffects))
                popup.add(Cut,tr(Text::MoveHere),L"\uE8DE");
            if ((allowedEffects&DROPEFFECT_LINK) && !isRemote(destination)) popup.add(Shortcut,tr(Text::CreateShortcut),L"\uE71B");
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
        // Wclar moves the files itself. The source must never delete them after an asynchronous drop.
        *effect=action==DROPEFFECT_MOVE?DROPEFFECT_NONE:action;
        return DragLeave();
    }
};
}

void Window::virtualPaste(const Path& destination) {
    Microsoft::WRL::ComPtr<IDataObject> object;
    const auto hr=OleGetClipboard(&object);
    if (FAILED(hr)) return showError(hwnd,errorText(hr));
    if (!object || !offersFiles(object.Get())) return pasteContent(destination);
    copyVirtual(*this,object.Get(),destination,{});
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
    if (quickHeader(*this,point)) {
        pinFolders(*this,std::move(items));
        return;
    }
    const auto target=hitTarget(*this,point);
    DWORD keys=0;
    if (GetKeyState(VK_CONTROL)<0) keys|=MK_CONTROL;
    if (GetKeyState(VK_SHIFT)<0) keys|=MK_SHIFT;
    if (GetKeyState(VK_MENU)<0) keys|=MK_ALT;
    const auto effect=dragEffect(items,target.path,keys,DROPEFFECT_COPY|DROPEFFECT_MOVE|DROPEFFECT_LINK);
    submitDrop(*this,std::move(items),target.path,effect);
}
