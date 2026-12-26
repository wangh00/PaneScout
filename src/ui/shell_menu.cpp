#include "shell_menu.h"
#include "filesystem/remote.h"
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

struct ShellChannel {
    HANDLE signal;
    DWORD parent;
    ShellMode mode;
    Language language;
    POINT point;
    std::atomic<HWND> tracking=nullptr;
    std::atomic_bool abandoned=false;
    std::atomic_int ready=0,choice=0;
    DWORD modifiers=0;
    int count=0;
    struct Item {
        UINT verb=0;
        WCHAR title[512]{};
        RGBQUAD icon[16*16]{};
        bool bitmap=false;
    } items[actionCount];
};

ShellSession::~ShellSession() {
    if (channel && !channel->choice) channel->abandoned=true;
    if (signal) SetEvent(signal.get());
    if (channel) {
        if (const HWND owner=channel->tracking.load()) {
            DWORD processId=0;
            GetWindowThreadProcessId(owner,&processId);
            if (processId==pid) PostMessageW(owner,WM_CANCELMODE,0,0);
        }
        UnmapViewOfFile(channel);
    }
    for (auto icon:icons) if (icon) DeleteObject(icon);
}

std::shared_ptr<ShellSession> ShellSession::start(Window& window,POINT point,ShellMode mode,vector<Path>&& paths) {
    auto session=std::make_shared<ShellSession>();
    const auto directory=paths.empty()?window.tab().path:paths.front().parent_path();
    size_t length=sizeof(ShellChannel)+(directory.native().size()+1)*sizeof(wchar_t);
    for (const auto& path:paths) length+=(path.native().size()+1)*sizeof(wchar_t);
    if (length>MAXDWORD) return {};
    SECURITY_ATTRIBUTES security{sizeof(security),nullptr,TRUE};
    winrt::handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE,&security,PAGE_READWRITE,0,DWORD(length),nullptr));
    session->signal.attach(CreateEventW(&security,FALSE,FALSE,nullptr));
    if (!mapping || !session->signal) return {};
    const auto view=MapViewOfFile(mapping.get(),FILE_MAP_WRITE,0,0,length);
    if (!view) return {};
    auto& data=*(session->channel=new(view) ShellChannel{});
    data.parent=GetCurrentProcessId();
    data.signal=session->signal.get();
    data.language=displayLanguage();
    data.point=point;
    data.mode=mode;
    auto next=reinterpret_cast<wchar_t*>(&data+1);
    const auto append=[&](const Path& path) {
        next=std::copy_n(path.c_str(),path.native().size()+1,next);
    };
    append(directory);
    for (const auto& path:paths) append(path);

    // 只继承本次菜单的匿名映射和通知事件，命令行不包含文件路径列表。
    HANDLE handles[]{mapping.get(),data.signal};
    SIZE_T size=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&size);
    vector<BYTE> storage(size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList,1,0,&size)) return {};
    WCHAR image[32768];
    GetModuleFileNameW(nullptr,image,ARRAYSIZE(image));
    auto args=L"\""+wstring(image)+L"\" --shell-menu "+to_wstring(UINT_PTR(mapping.get()))+L" "+to_wstring(length);
    PROCESS_INFORMATION child{};
    const bool launched=UpdateProcThreadAttribute(startup.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        handles,sizeof(handles),nullptr,nullptr) &&
        CreateProcessW(image,args.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT,
                       nullptr,Path(image).parent_path().c_str(),&startup.StartupInfo,&child);
    const auto error=GetLastError();
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!launched) {
        if (mode!=ShellMode::Suggestions) showError(window.hwnd,errorText(error));
        return {};
    }
    CloseHandle(child.hThread);
    session->paths=std::move(paths);
    session->process.attach(child.hProcess);
    session->pid=child.dwProcessId;
    if (mode!=ShellMode::Suggestions) AllowSetForegroundWindow(child.dwProcessId);
    SetTimer(window.hwnd,72,60,nullptr);
    return session;
}

void ShellSession::choose(int action) {
    AllowSetForegroundWindow(pid);
    if (GetKeyState(VK_SHIFT)<0) channel->modifiers|=CMIC_MASK_SHIFT_DOWN;
    if (GetKeyState(VK_CONTROL)<0) channel->modifiers|=CMIC_MASK_CONTROL_DOWN;
    channel->choice=action;
    SetEvent(signal.get());
}

bool ShellSession::receive(Popup* rows,int& count) {
    const int stage=channel->ready.load();
    const bool failed=WaitForSingleObject(process.get(),0)==WAIT_OBJECT_0;
    if (received==stage && !failed) return false;
    received=failed?2:stage;
    count=stage==2?channel->count:stage==1?2:0;
    for (int i=0;i<count;++i) {
        const auto& item=channel->items[i];
        if (item.verb==0) {
            const auto cmd=i==0?Extract:ExtractTo;
            rows[i]={UINT(cmd),tr(i==0?Text::ExtractHere:Text::ExtractTo),L"",i==0?L"\uE8B7":L"\uE8E5"};
            continue;
        }
        rows[i]={ShellAction,item.title,L"",L"\uECAA"};
        if (item.bitmap) {
            icons[i]=CreateBitmap(16,16,1,32,item.icon);
            rows[i].bitmap=icons[i];
        }
    }
    return true;
}

void Window::sidebarMenu(const Path& path,POINT screen,bool extended) {
    shellSession=ShellSession::start(*this,screen,extended?ShellMode::Extended:ShellMode::Native,{path});
}

void Window::shellMenu(POINT point,bool extended) {
    if (isRemote(tab().path)) return menu(point,true);
    shellSession=ShellSession::start(*this,point,extended?ShellMode::Extended:ShellMode::Native,pane().selected());
}

namespace {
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

void readShortcuts(HMENU menu,IContextMenu* context,ShellChannel& channel,size_t selected,bool archive) {
    struct Candidate { int priority; UINT id; wstring title; HBITMAP bitmap; };
    vector<Candidate> candidates;
    const int count=GetMenuItemCount(menu);
    for (int i=0;i<count;++i) {
        WCHAR text[512]{},verb[256]{};
        MENUITEMINFOW item{sizeof(item)};
        item.fMask=MIIM_ID|MIIM_STATE|MIIM_FTYPE|MIIM_SUBMENU|MIIM_STRING|MIIM_BITMAP;
        item.dwTypeData=text;
        item.cch=ARRAYSIZE(text);
        if (!GetMenuItemInfoW(menu,i,TRUE,&item) || !text[0] || item.hSubMenu ||
            item.fState&(MFS_DISABLED|MFS_DEFAULT) || item.fType&(MFT_OWNERDRAW|MFT_SEPARATOR) ||
            !item.wID || item.wID>0x7fff || IS_INTRESOURCE(item.hbmpItem) || item.hbmpItem==HBMMENU_CALLBACK) continue;
        if (context->GetCommandString(item.wID-1,GCS_VERBW,nullptr,reinterpret_cast<LPSTR>(verb),ARRAYSIZE(verb))!=S_OK || !verb[0]) continue;
        const auto key=lower(verb);
        if (key==L"open" || key==L"openas" || key==L"properties" || key==L"cut" || key==L"copy" ||
            key==L"paste" || key==L"delete" || key==L"rename" || key==L"runas" || key==L"link" ||
            key.starts_with(L"windows.")) continue;
        if ((key.starts_with(L"winrar.") || key.starts_with(L"7-zip") || key.starts_with(L"bandizip")) &&
            (key.find(L"add")!=wstring::npos || key.find(L"compress")!=wstring::npos)) continue;
        const bool extract=key.find(L"extract")!=wstring::npos;
        if (selected==1 && extract && (!archive || !key.ends_with(L"extracthere"))) continue;
        int priority=5;
        if (extract) priority=0;
        if (key.ends_with(L"openarchive") || key.find(L"notepad++")!=wstring::npos) priority=1;
        if (key.ends_with(L"addoptions") || key.find(L"pycharm")!=wstring::npos) priority=2;
        if (key.ends_with(L"addarchive")) priority=3;
        wstring title=text;
        const auto suffix=title.find(L"(&");
        if (suffix!=wstring::npos && suffix+3<title.size() && title[suffix+3]==L')') title.erase(suffix,4);
        std::erase(title,L'&');
        candidates.push_back({priority,item.wID,std::move(title),item.hbmpItem});
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){return a.priority<b.priority;});
    for (const auto& candidate:candidates) {
        if (std::ranges::any_of(channel.items,[&](const auto& row){return candidate.title==row.title;})) continue;
        auto& out=channel.items[channel.count++];
        out.verb=candidate.id;
        wcscpy_s(out.title,candidate.title.c_str());
        BITMAP bitmap{};
        if (GetObjectW(candidate.bitmap,sizeof(bitmap),&bitmap)) {
            BITMAPINFO info{};
            info.bmiHeader={sizeof(BITMAPINFOHEADER),16,16,1,32,BI_RGB};
            void* bits=nullptr;
            const auto dest=CreateCompatibleDC(nullptr);
            const auto src=CreateCompatibleDC(nullptr);
            const auto copy=CreateDIBSection(dest,&info,DIB_RGB_COLORS,&bits,nullptr,0);
            const auto old=SelectObject(src,candidate.bitmap);
            const auto prev=SelectObject(dest,copy);
            if (bits && GdiAlphaBlend(dest,0,0,16,16,src,0,0,bitmap.bmWidth,bitmap.bmHeight,
                                     {AC_SRC_OVER,0,255,BYTE(bitmap.bmBitsPixel==32?AC_SRC_ALPHA:0)})) {
                GdiFlush();
                memcpy(out.icon,bits,sizeof(out.icon));
                out.bitmap=true;
            }
            SelectObject(src,old);
            SelectObject(dest,prev);
            DeleteObject(copy);
            DeleteDC(src);
            DeleteDC(dest);
        }
        if (channel.count==actionCount) break;
    }
}

int serve(ShellChannel& channel,const Path& directory,const vector<Path>& paths) {
    const auto point=channel.point;
    const auto owner=CreateWindowExW(WS_EX_TOOLWINDOW,WC_STATICW,L"Wclar.Menu",WS_POPUP,
                                    point.x,point.y,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!owner) return ERROR_INVALID_WINDOW_HANDLE;
    const bool suggestions=channel.mode==ShellMode::Suggestions;
    // 超时只覆盖扩展枚举，不打断用户正在操作的菜单、对话框或文件任务。
    HANDLE watchdog{};
    struct Deadline { ShellChannel& channel; ULONGLONG until; } deadline{channel,GetTickCount64()+8000};
    CreateTimerQueueTimer(&watchdog,nullptr,[](PVOID data,BOOLEAN) {
        const auto& limit=*static_cast<Deadline*>(data);
        if (limit.channel.abandoned || GetTickCount64()>=limit.until)
            TerminateProcess(GetCurrentProcess(),ERROR_TIMEOUT);
    },&deadline,250,250,WT_EXECUTEDEFAULT);
    const bool directorySelected=!suggestions && paths.size()==1 && PathIsDirectoryW(paths.front().c_str());
    const bool archive=suggestions && paths.size()==1 && canExtract(paths.front());
    if (archive) {
        channel.count=2;
        channel.ready=1;
    }
    ComPtr<IContextMenu> context;
    HRESULT hr=S_OK;
    if (paths.empty()) {
        ComPtr<IShellItem> item;
        ComPtr<IShellFolder> folder;
        hr=SHCreateItemFromParsingName(directory.c_str(),nullptr,IID_PPV_ARGS(&item));
        if (SUCCEEDED(hr)) hr=item->BindToHandler(nullptr,BHID_SFObject,IID_PPV_ARGS(&folder));
        if (SUCCEEDED(hr)) hr=folder->CreateViewObject(owner,IID_PPV_ARGS(&context));
    }
    if (!paths.empty()) hr=bindSelection(paths,BHID_SFUIObject,IID_PPV_ARGS(&context));
    const auto native=CreatePopupMenu();
    UINT flags=CMF_EXPLORE;
    if (!paths.empty()) flags|=CMF_CANRENAME|CMF_ITEMMENU;
    if (channel.mode==ShellMode::Extended) flags|=CMF_EXTENDEDVERBS;
    if (!native) hr=E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) hr=context->QueryContextMenu(native,0,1,0x7fff,flags);
    if (SUCCEEDED(hr) && !GetMenuItemCount(native)) hr=E_FAIL;
    if (SUCCEEDED(hr) && suggestions) readShortcuts(native,context.Get(),channel,paths.size(),archive);
    UINT choice=0;
    if (watchdog) DeleteTimerQueueTimer(nullptr,watchdog,INVALID_HANDLE_VALUE);
    if (channel.abandoned) return 0;
    if (suggestions) {
        channel.ready=2;
        winrt::handle parent(OpenProcess(SYNCHRONIZE,FALSE,channel.parent));
        HANDLE events[]{channel.signal,parent.get()};
        DWORD index;
        if (!parent || FAILED(CoWaitForMultipleHandles(COWAIT_DEFAULT,INFINITE,2,events,&index)) || index || !channel.choice)
            return 0;
        const int requested=channel.choice;
        if (requested!=ShellMenu) {
            if (requested<1 || requested>actionCount || requested>channel.count) return ERROR_INVALID_DATA;
            choice=channel.items[requested-1].verb;
        }
    }
    if (FAILED(hr)) return ERROR_NOT_SUPPORTED;
    if (choice) {
        invokeCommand(owner,context.Get(),choice,directory,point,channel.modifiers);
        DestroyMenu(native);
        return 0;
    }
    constexpr UINT openWindow=0x8000;
    if (directorySelected) {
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
    channel.tracking=owner;
    if (WaitForSingleObject(channel.signal,0)==WAIT_OBJECT_0) return 0;
    SetWindowSubclass(owner,shellProcedure,1,reinterpret_cast<DWORD_PTR>(context.Get()));
    SetForegroundWindow(owner);
    choice=TrackPopupMenuEx(native,TPM_RETURNCMD|TPM_RIGHTBUTTON,point.x,point.y,owner,nullptr);
    channel.tracking=nullptr;
    RemoveWindowSubclass(owner,shellProcedure,1);
    DestroyMenu(native);
    if (!choice) return 0;
    if (choice==openWindow) return NewWindow;
    WCHAR verb[128]{};
    if (context->GetCommandString(choice-1,GCS_VERBW,nullptr,reinterpret_cast<LPSTR>(verb),ARRAYSIZE(verb))==S_OK &&
        _wcsicmp(verb,L"rename")==0) return Rename;
    DWORD modifiers=0;
    if (GetKeyState(VK_SHIFT)<0) modifiers|=CMIC_MASK_SHIFT_DOWN;
    if (GetKeyState(VK_CONTROL)<0) modifiers|=CMIC_MASK_CONTROL_DOWN;
    invokeCommand(owner,context.Get(),choice,directory,point,modifiers);
    return 0;
}
}

int runShellMenu(HANDLE mapping,size_t length) {
    if (length<=sizeof(ShellChannel) || length>MAXDWORD || length%sizeof(wchar_t)) return ERROR_INVALID_DATA;
    winrt::handle memory(mapping);
    const auto data=static_cast<ShellChannel*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,length));
    if (!data) return ERROR_INVALID_HANDLE;
    const auto unmap=[](ShellChannel* channel){UnmapViewOfFile(channel);};
    std::unique_ptr<ShellChannel,decltype(unmap)> view(data,unmap);
    if (unsigned(data->language)>unsigned(Language::System) || unsigned(data->mode)>unsigned(ShellMode::Extended))
        return ERROR_INVALID_DATA;
    selectLanguage(data->language);
    std::wstring_view items(reinterpret_cast<const wchar_t*>(data+1),(length-sizeof(ShellChannel))/sizeof(wchar_t));
    vector<Path> paths;
    while (!items.empty()) {
        const auto end=items.find(L'\0');
        if (end==wstring::npos) return ERROR_INVALID_DATA;
        paths.emplace_back(items.substr(0,end));
        items.remove_prefix(end+1);
    }
    const auto directory=std::move(paths.front());
    paths.erase(paths.begin());
    return serve(*data,directory,paths);
}
