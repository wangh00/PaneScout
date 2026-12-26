#include <winsock2.h>
#include <ws2tcpip.h>
#include "glass.h"
#include "menu.h"
#include "shell_menu.h"
#include "filesystem/remote.h"
#include <winnetwk.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.h>

#pragma comment(lib,"mpr.lib")
using Microsoft::WRL::ComPtr;

using namespace winrt::Windows::ApplicationModel::DataTransfer;

struct ShareSession {
    DataTransferManager manager{nullptr};
    DataTransferManager::DataRequested_revoker requested;
};

static winrt::fire_and_forget provideFiles(DataRequest request,vector<Path> paths) {
    using namespace winrt::Windows::Storage;
    const auto deferral=request.GetDeferral();
    try {
        co_await winrt::resume_background();
        vector<IStorageItem> items;
        items.reserve(paths.size());
        for (const auto& path:paths) {
            if (PathIsDirectoryW(path.c_str())) {
                items.push_back(co_await StorageFolder::GetFolderFromPathAsync(path.native()));
                continue;
            }
            items.push_back(co_await StorageFile::GetFileFromPathAsync(path.native()));
        }
        const auto package=request.Data();
        package.Properties().Title(paths.size()==1?paths.front().filename().native():L"Wclar");
        package.SetStorageItems(items,true);
    } catch (const winrt::hresult_error& error) {
        request.FailWithDisplayText(error.message());
    }
    deferral.Complete();
}

void Window::shareFiles(const vector<Path>& paths) {
    // WinRT can dispatch WM_CLOSE while the share UI is opening.
    ++shellWorkers;
    try {
        const auto interop=winrt::get_activation_factory<DataTransferManager,IDataTransferManagerInterop>();
        auto session=std::make_shared<ShareSession>();
        winrt::check_hresult(interop->GetForWindow(hwnd,winrt::guid_of<DataTransferManager>(),winrt::put_abi(session->manager)));
        sharing.reset();
        session->requested=session->manager.DataRequested(winrt::auto_revoke,
            [paths](const auto&,const DataRequestedEventArgs& args){provideFiles(args.Request(),paths);});
        if (!closing) winrt::check_hresult(interop->ShowShareUIForWindow(hwnd));
        if (!closing) sharing=std::move(session);
    } catch (const winrt::hresult_error& error) {
        if (!closing) showError(hwnd,error.message().c_str());
    }
    if (--shellWorkers==0 && closing) PostMessageW(hwnd,WM_CLOSE,0,0);
}

void Window::closeShell() {
    if (!browser) return;
    browser->Destroy();
    browser.Reset();
    shellRoot.Reset();
    archivePath.clear();
}

wstring Window::shellTitle() const {
    if (!archivePath.empty()) return shellPage==NetworkPage?archivePath.native():archivePath.filename().native();
    if (shellPage==PortableDevices) return tr(Text::Portable);
    return tr(shellPage==NetworkPage?Text::BrowseNetwork:Text::Bin);
}

void Window::openShell(const Path& zip,Command page,PCIDLIST_ABSOLUTE server) {
    if (tool==Tool::Shell) {
        if (archivePath==zip && shellPage==page) return;
        showTool(shellReturn);
    }
    ComPtr<IShellItem> folder;
    const auto& id=page==PortableDevices?FOLDERID_ComputerFolder:page==NetworkPage?FOLDERID_NetworkFolder:FOLDERID_RecycleBinFolder;
    HRESULT hr=server?SHCreateItemFromIDList(server,IID_PPV_ARGS(&folder)):
        zip.empty()?SHGetKnownFolderItem(id,KF_FLAG_DEFAULT,nullptr,IID_PPV_ARGS(&folder)):
        SHCreateItemFromParsingName(zip.c_str(),nullptr,IID_PPV_ARGS(&folder));
    SFGAOF flags{};
    if (SUCCEEDED(hr) && !server) hr=folder->GetAttributes(SFGAO_FOLDER,&flags);
    if (SUCCEEDED(hr) && !server && !(flags&SFGAO_FOLDER)) hr=HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (SUCCEEDED(hr)) hr=CoCreateInstance(CLSID_ExplorerBrowser,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&browser));
    if (SUCCEEDED(hr)) {
        RECT area{sidebar.right,px(110),content.right,content.bottom};
        FOLDERSETTINGS settings{FVM_DETAILS,FWF_AUTOARRANGE|FWF_FULLROWSELECT|FWF_NOGROUPING};
        browser->SetOptions(EBO_NOBORDER|EBO_NOPERSISTVIEWSTATE);
        hr=browser->Initialize(hwnd,&area,&settings);
    }
    if (SUCCEEDED(hr)) hr=browser->BrowseToObject(folder.Get(),SBSP_ABSOLUTE);
    if (FAILED(hr)) {
        closeShell();
        if (zip.empty() || page==NetworkPage) return showError(hwnd,errorText(hr));
        if (browseArchive(zip)) return;
        SHELLEXECUTEINFOW open{sizeof(open)};
        open.fMask=SEE_MASK_FLAG_NO_UI;
        open.hwnd=hwnd;
        open.lpFile=zip.c_str();
        open.nShow=SW_SHOWNORMAL;
        if (!ShellExecuteExW(&open)) showError(hwnd,errorText(GetLastError()));
        return;
    }
    shellRoot=std::move(folder);
    shellPage=page;
    archivePath=zip;
    shellReturn=tool==Tool::Computer?Tool::Computer:Tool::Browse;
    showTool(Tool::Shell);
}

void Window::shellCommand(Command action) {
    if (action==UsePane) {
        ComPtr<IFolderView> current;
        ComPtr<IShellItem> folder;
        auto hr=browser->GetCurrentView(IID_PPV_ARGS(&current));
        if (SUCCEEDED(hr)) hr=current->GetFolder(IID_PPV_ARGS(&folder));
        PWSTR path{};
        if (SUCCEEDED(hr)) hr=folder->GetDisplayName(SIGDN_FILESYSPATH,&path);
        if (FAILED(hr)) return showError(hwnd,errorText(hr));
        const Path location(path);
        CoTaskMemFree(path);
        return navigate(location);
    }
    if (action==ShellBack) {
        if (shellPage==RecyclePage && archivePath.empty()) return showTool(shellReturn);
        ComPtr<IFolderView> current;
        ComPtr<IShellItem> folder;
        int order{};
        const auto direction=shellPage==RecyclePage?SBSP_PARENT:SBSP_NAVIGATEBACK;
        if (SUCCEEDED(browser->GetCurrentView(IID_PPV_ARGS(&current))) &&
            SUCCEEDED(current->GetFolder(IID_PPV_ARGS(&folder))) &&
            SUCCEEDED(folder->Compare(shellRoot.Get(),SICHINT_CANONICAL,&order)) && order!=0 &&
            browser->BrowseToIDList(nullptr,direction)==S_OK) return;
        return showTool(shellReturn);
    }
    ComPtr<IShellView> view;
    auto hr=browser->GetCurrentView(IID_PPV_ARGS(&view));
    if (FAILED(hr)) return;
    if (action==ShellRefresh) {
        view->Refresh();
        return;
    }
    if (action==BinEmpty) {
        hr=SHEmptyRecycleBinW(hwnd,nullptr,0);
        view->Refresh();
        if (FAILED(hr) && hr!=HRESULT_FROM_WIN32(ERROR_CANCELLED)) showError(hwnd,errorText(hr));
        return;
    }
    ComPtr<IFolderView2> selection;
    if (FAILED(view.As(&selection))) return;
    int count=0;
    if (FAILED(selection->ItemCount(SVGIO_SELECTION,&count)) || !count) return;
    if (action==BinDelete || action==BinRestore)
        hr=selection->InvokeVerbOnSelection(action==BinDelete?"delete":"undelete");
    if (action==ZipCopy) {
        ComPtr<IShellItemArray> items;
        hr=selection->GetSelection(FALSE,&items);
        if (SUCCEEDED(hr)) {
            const auto path=chooseFolder(hwnd,tr(shellPage==RecyclePage?Text::ExtractDestination:Text::CopyTo),shellPage==RecyclePage?archivePath.parent_path():tab().path);
            if (path.empty()) return;
            ComPtr<IShellItem> destination;
            hr=SHCreateItemFromParsingName(path.c_str(),nullptr,IID_PPV_ARGS(&destination));
            ComPtr<IFileOperation> copy;
            if (SUCCEEDED(hr)) hr=CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&copy));
            if (SUCCEEDED(hr)) hr=copy->SetOwnerWindow(hwnd);
            if (SUCCEEDED(hr)) hr=copy->CopyItems(items.Get(),destination.Get());
            if (SUCCEEDED(hr)) hr=copy->PerformOperations();
        }
    }
    if (FAILED(hr) && hr!=HRESULT_FROM_WIN32(ERROR_CANCELLED)) showError(hwnd,errorText(hr));
}

void Window::terminal(Command action) {
    const auto system=knownFolder(FOLDERID_System);
    Path program=system/L"cmd.exe";
    if (action==TerminalPS) program=system/L"WindowsPowerShell\\v1.0\\powershell.exe";
    if (action==TerminalWT) program=knownFolder(FOLDERID_LocalAppData)/L"Microsoft\\WindowsApps\\wt.exe";
    SHELLEXECUTEINFOW open{sizeof(open)};
    open.hwnd=hwnd;
    open.lpFile=program.c_str();
    open.lpDirectory=tab().path.c_str();
    open.lpParameters=action==TerminalWT?L"-d .":nullptr;
    open.nShow=SW_SHOWNORMAL;
    if (!ShellExecuteExW(&open)) showError(hwnd,errorText(GetLastError()));
}

void Window::networkPlaces() {
    Popup menu;
    menu.add(50001,tr(Text::RemoteConnections),L"\uE968");
    menu.add(1,tr(Text::AddServer),L"\uE710");
    menu.add(50000,tr(Text::Credentials),L"\uE72E");
    crumbChoices.clear();
    for (const auto& path:pins) {
        if (!PathIsUNCW(path.c_str())) continue;
        crumbChoices.push_back(path);
        menu.add(UINT(crumbChoices.size()*2),path.native(),L"\uE968");
    }
    if (!crumbChoices.empty()) {
        auto& remove=menu.group(tr(Text::RemoveServer),L"\uE711");
        for (int i=0;i<int(crumbChoices.size());++i)
            remove.add(3+2*i,crumbChoices[i].native(),L"\uE711");
    }
    POINT point;
    GetCursorPos(&point);
    openMenu(std::move(menu),point,NetworkPlaces);
}

void Window::rememberAddress(const Path& path) {
    if (addresses.empty() || _wcsicmp(path.c_str(),addresses.front().c_str()))
        saveSettings(L"addresses",path.native());
}

void Window::addressInput(wstring text) {
    SetWindowTextW(pane().address,tab().path.c_str());
    focus(active);
    if (networkRequest && networkRequest->side==active && networkRequest->path==text) return;
    networkRequest.reset();
    const auto commandName=lower(text);
    if (commandName==L"cmd" || commandName==L"cmd.exe") return terminal(TerminalCmd);
    if (commandName==L"powershell" || commandName==L"powershell.exe") return terminal(TerminalPS);
    if (commandName==L"wt" || commandName==L"wt.exe") return terminal(TerminalWT);
    if (!_wcsicmp(text.c_str(),L"shell:MyComputerFolder") || text==tr(Text::Computer)) return showTool(Tool::Computer);
    if (!_wcsicmp(text.c_str(),L"shell:NetworkPlacesFolder") || text==tr(Text::BrowseNetwork) || text==L"\\\\")
        return openShell({},NetworkPage);
    if (!_wcsicmp(text.c_str(),L"shell:RecycleBinFolder") || text==tr(Text::Bin)) return openShell();
    if (!_wcsnicmp(text.c_str(),L"shell:",6) || text.starts_with(L"::{")) {
        ComPtr<IShellItem> item;
        auto hr=SHCreateItemFromParsingName(text.c_str(),nullptr,IID_PPV_ARGS(&item));
        if (FAILED(hr)) return showError(hwnd,errorText(hr));
        PWSTR name{};
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&name))) {
            Path path(name);
            CoTaskMemFree(name);
            return navigate(path);
        }
        if (INT_PTR(ShellExecuteW(hwnd,L"open",text.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
            showError(hwnd,errorText(GetLastError()));
        return;
    }
    if (text.starts_with(L"remote:\\")) {
        const Path path(text);
        for (const auto& part:path.relative_path())
            if (part!=L"remote:" && !validName(part.native())) return showError(hwnd,tr(Text::InvalidFilename));
        return navigate(path);
    }
    openLocation(absolutePath(text,tab().path),true);
}

// This only supplies an early hint. Windows still decides whether the share opens.
bool smbUnreachable(const Path& path) {
    auto root=path.root_name().native();
    if (!PathIsUNCW(path.c_str())) {
        wchar_t remote[1024];
        DWORD length=ARRAYSIZE(remote);
        if (WNetGetConnectionW(root.c_str(),remote,&length)!=NO_ERROR) return false;
        root=Path(remote).root_name().native();
    }
    if (!root.starts_with(L"\\\\") || root.size()<=2 || root.find_first_of(L"@?")!=root.npos) return false;
    WSADATA data;
    if (WSAStartup(MAKEWORD(2,2),&data)) return false;
    ADDRINFOW hints{},*addresses=nullptr;
    hints.ai_socktype=SOCK_STREAM;
    const auto status=GetAddrInfoW(root.c_str()+2,L"445",&hints,&addresses);
    fd_set writable{},errors{};
    vector<SOCKET> sockets;
    bool connected=false;
    for (auto address=addresses;address && sockets.size()<FD_SETSIZE;address=address->ai_next) {
        const auto handle=socket(address->ai_family,SOCK_STREAM,IPPROTO_TCP);
        if (handle==INVALID_SOCKET) continue;
        sockets.push_back(handle);
        u_long nonblocking=1;
        if (ioctlsocket(handle,FIONBIO,&nonblocking)) continue;
        if (!connect(handle,address->ai_addr,int(address->ai_addrlen))) {
            connected=true;
            break;
        }
        FD_SET(handle,&writable);
        FD_SET(handle,&errors);
    }
    if (addresses) FreeAddrInfoW(addresses);
    bool down=status==WSAHOST_NOT_FOUND;
    if (!connected && writable.fd_count) {
        timeval timeout{1,200000};
        down=select(0,nullptr,&writable,&errors,&timeout)!=SOCKET_ERROR && writable.fd_count==0;
    }
    for (auto handle:sockets) closesocket(handle);
    WSACleanup();
    return down;
}

void Window::openLocation(Path path,bool typed,Path shortcut) {
    const bool server=PathIsUNCW(path.c_str()) && !path.has_relative_path();
    if (!server && PathIsUNCServerShareW(path.c_str())) {
        if (typed) rememberAddress(path);
        return navigate(path);
    }
    if (PathIsUNCW(path.c_str()) || PathIsNetworkPathW(path.c_str())) {
        if (server) path=path.root_name();
        if (networkRequest && networkRequest->path==path && networkRequest->side==active) return;
        networkRequest=std::make_shared<NetworkRequest>();
        networkRequest->path=std::move(path);
        networkRequest->side=active;
        networkRequest->typed=typed;
        networkRequest->shortcut=std::move(shortcut);
        networkRequest->server=server;
        SetTimer(hwnd,105,400,nullptr);
        if (animate) SetTimer(hwnd,94,32,nullptr);
        std::thread([window=hwnd,request=networkRequest] {
            if (request->server) {
                request->status=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
                if (SUCCEEDED(request->status)) {
                    request->status=SHParseDisplayName(request->path.c_str(),nullptr,&request->id,0,nullptr);
                    CoUninitialize();
                }
            }
            if (!request->server) {
                request->attributes=GetFileAttributesW(request->path.c_str());
                if (request->attributes==INVALID_FILE_ATTRIBUTES) request->status=HRESULT_FROM_WIN32(GetLastError());
            }
            request->ready=true;
            PostMessageW(window,NetworkReady,0,0);
        }).detach();
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    const auto attr=GetFileAttributesW(path.c_str());
    if (attr==INVALID_FILE_ATTRIBUTES) return showError(hwnd,errorText(GetLastError()));
    openResolved(path,attr,typed);
}

void Window::networkReady() {
    if (!networkRequest) return;
    if (!networkRequest->ready) {
        if (networkRequest->unreachable) {
            if (!networkRequest->server && networkRequest->side==active &&
                networkSnapshot(networkRequest->path,hidden,ERROR_BAD_NETPATH)) {
                const auto request=std::move(networkRequest);
                return navigate(request->path);
            }
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        return;
    }
    const auto request=std::move(networkRequest);
    InvalidateRect(hwnd,nullptr,FALSE);
    if (closing || request->side!=active) return;
    if (FAILED(request->status)) {
        if (!request->server && networkSnapshot(request->path,hidden,HRESULT_CODE(request->status)))
            return navigate(request->path);
        return showError(hwnd,errorText(request->status));
    }
    if (!request->shortcut.empty() && !(request->attributes&FILE_ATTRIBUTE_DIRECTORY)) {
        if (INT_PTR(ShellExecuteW(hwnd,nullptr,request->shortcut.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
            showError(hwnd,errorText(GetLastError()));
        return;
    }
    if (!request->server) return openResolved(request->path,request->attributes,request->typed);
    if (request->typed) rememberAddress(request->path);
    openShell(request->path,NetworkPage,request->id);
}

bool browsableArchive(const Path& path) {
    return PathMatchSpecW(path.c_str(),L"*.zip;*.7z;*.rar;*.tar;*.tar.gz;*.tgz;*.tar.bz2;*.tar.xz;*.tar.zst;*.cab");
}

void Window::openResolved(const Path& path,DWORD attributes,bool typed) {
    if (attributes&FILE_ATTRIBUTE_DIRECTORY) {
        if (typed) rememberAddress(path);
        return navigate(path);
    }
    if (!_wcsicmp(path.extension().c_str(),L".lnk")) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> saved;
        wchar_t target[32768]{};
        WIN32_FIND_DATAW targetInfo{};
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link))) &&
            SUCCEEDED(link.As(&saved)) && SUCCEEDED(saved->Load(path.c_str(),STGM_READ)) &&
            link->GetPath(target,ARRAYSIZE(target),&targetInfo,SLGP_RAWPATH)==S_OK) {
            if (PathIsUNCW(target) || PathIsNetworkPathW(target)) return openLocation(target,false,path);
            if (PathIsDirectoryW(target)) return navigate(target);
        }
    }
    if (browsableArchive(path)) return openShell(path);
    SHELLEXECUTEINFOW open{sizeof(open)};
    open.hwnd=hwnd;
    open.lpFile=path.c_str();
    open.nShow=SW_SHOWNORMAL;
    if (!ShellExecuteExW(&open)) showError(hwnd,errorText(GetLastError()));
}

void Window::driveMenu(const Path& root,POINT screen) {
    driveTarget=root;
    const auto& drive=*std::ranges::find(drives,root,&Drive::path);
    const auto type=drive.volume->ready?drive.volume->kind:DRIVE_UNKNOWN;
    const bool usb=drive.volume->ready && drive.volume->usb;
    Popup popup;
    if (drive.volume->ready && drive.volume->locked) {
        popup.add(UnlockDrive,tr(Text::UnlockDrive),L"\uE785");
        popup.add(DriveShell,tr(Text::ShellMenu),L"\uE712");
        return openMenu(std::move(popup),screen,DriveMenu);
    }
    popup.add(Open,tr(Text::Open),L"\uE8B7");
    popup.add(NewTab,tr(Text::DriveTab),L"\uE8F9");
    popup.add(NewWindow,tr(Text::NewWindow),L"\uE8A7");
    popup.divider();
    popup.add(DriveSpace,tr(Text::Space),L"\uEB05");
    popup.add(DriveSearch,tr(Text::QuickSearch),L"\uE721");
    const bool pinned=std::ranges::find(pins,root)!=pins.end();
    popup.add(Pin,tr(pinned?Text::UnpinDrive:Text::PinDrive),L"\uE840");
    if (type==DRIVE_FIXED || type==DRIVE_REMOVABLE) popup.add(DriveRename,tr(Text::Rename),L"\uE8AC");
    if (usb || type==DRIVE_REMOVABLE || type==DRIVE_CDROM) popup.add(DriveEject,tr(Text::Eject),L"\uE898");
    if (type==DRIVE_REMOTE) popup.add(DriveDisconnect,tr(Text::Disconnect),L"\uE8CD");
    popup.divider();
    popup.add(DriveShell,tr(Text::ShellMenu),L"\uE712");
    popup.add(Properties,tr(Text::Properties),L"\uE946");
    openMenu(std::move(popup),screen,DriveMenu);
}

void Window::driveCommand(Command action) {
    const auto root=driveTarget;
    if (root.empty()) return;
    if (action==UnlockDrive) {
        if (INT_PTR(ShellExecuteW(hwnd,L"open",root.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
            showError(hwnd,errorText(GetLastError()));
        return;
    }
    if (action==Open) return navigate(root);
    if (action==NewTab) return openTab(root);
    if (action==NewWindow) {launch(root);return;}
    if (action==DriveSearch || action==DriveSpace) {
        navigate(root);
        if (action==DriveSpace) return showTool(Tool::Space);
        return command(Fast,0);
    }
    if (action==Pin) {
        if (!std::erase(pins,root)) pins.push_back(root);
        saveSettings(L"pins",root.native());
        InvalidateRect(hwnd,&sidebar,FALSE);
        return;
    }
    if (action==DriveShell) {
        POINT pt;
        GetCursorPos(&pt);
        sidebarMenu(root,pt,false);
        return;
    }
    if (action==DriveRename) {
        wchar_t name[MAX_PATH]{};
        GetVolumeInformationW(root.c_str(),name,MAX_PATH,nullptr,nullptr,nullptr,nullptr,0);
        const auto label=prompt(hwnd,tr(Text::Rename),name);
        if (label.empty()) return;
        if (!SetVolumeLabelW(root.c_str(),label.c_str())) return showError(hwnd,errorText(GetLastError()));
        refreshDrives(true);
        return;
    }
    if (action==DriveDisconnect) {
        const auto error=WNetCancelConnection2W(root.root_name().c_str(),CONNECT_UPDATE_PROFILE,FALSE);
        if (error) return showError(hwnd,errorText(error));
        refreshDrives();
        return;
    }
    std::shared_ptr<void> reservation;
    if (action==DriveEject) {
        const auto& target=std::ranges::find(drives,root,&Drive::path)->volume;
        vector<Path> volumes{root};
        if (target->ready && target->disk!=MAXDWORD) {
            for (const auto& drive:drives)
                if (drive.path!=root && drive.volume->ready && drive.volume->disk==target->disk)
                    volumes.push_back(drive.path);
        }
        for (auto peer:liveWindows)
            for (const auto& job:peer->jobs)
                for (const auto& volume:volumes)
                    if (job.uses(volume)) return showError(hwnd,tr(Text::DriveBusy));
        reservation=Job{DriveEject,volumes}.reserve();
        if (!reservation) return showError(hwnd,tr(Text::DriveBusy));
        ejecting=std::move(volumes);
        for (auto peer:liveWindows) {
            peer->resetTree();
            for (const auto& volume:ejecting) {
                const auto info=std::ranges::find(peer->drives,volume,&Drive::path);
                peer->releaseDrive(volume,info->serial(),true);
            }
        }
    }
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.hwnd=hwnd;
    info.fMask=SEE_MASK_INVOKEIDLIST|SEE_MASK_FLAG_NO_UI;
    info.lpFile=root.c_str();
    info.lpVerb=action==DriveEject?L"eject":L"properties";
    info.nShow=SW_SHOWNORMAL;
    const DWORD error=ShellExecuteExW(&info)?ERROR_SUCCESS:GetLastError();
    if (action==DriveEject) {
        if (error) for (auto peer:liveWindows) peer->resumeDrives(true);
        ejecting.clear();
        SetTimer(hwnd,82,1400,nullptr);
        for (auto peer:liveWindows) {
            if (peer->tool!=Tool::Browse) continue;
            for (int i=0;i<=int(peer->dual);++i) {
                auto& p=peer->panes[i];
                if (!p.current().fast || p.current().scope!=1 || p.engine->matches(peer->fixedRoots())) continue;
                p.remember();
                peer->start(i);
            }
        }
    }
    if (error) showError(hwnd,errorText(error));
}

static vector<Window::Template> readTemplates() {
    vector<Window::Template> items;
    const auto user=knownFolder(FOLDERID_Templates);
    const auto common=knownFolder(FOLDERID_CommonTemplates);
    const auto windows=knownFolder(FOLDERID_Windows)/L"ShellNew";
    for (DWORD i=0;;++i) {
        wchar_t extension[256]{};
        const auto status=RegEnumKeyW(HKEY_CLASSES_ROOT,i,extension,256);
        if (status!=ERROR_SUCCESS && status!=ERROR_MORE_DATA) break;
        if (status==ERROR_MORE_DATA || extension[0]!=L'.' || !validName(extension)) continue;
        if (!_wcsicmp(extension,L".lnk")) continue;
        wchar_t prog[256]{};
        DWORD len=sizeof(prog);
        RegGetValueW(HKEY_CLASSES_ROOT,extension,nullptr,RRF_RT_REG_SZ,nullptr,prog,&len);
        const auto key=wstring(extension)+L"\\";
        for (const auto& sub:{key+L"ShellNew",key+prog+L"\\ShellNew"}) {
            HKEY raw{};
            if (RegOpenKeyExW(HKEY_CLASSES_ROOT,sub.c_str(),0,KEY_QUERY_VALUE,&raw)!=ERROR_SUCCESS) continue;
            Window::Template entry{extension};
            wchar_t name[MAX_PATH]{};
            len=sizeof(name);
            const bool file=RegGetValueW(raw,nullptr,L"FileName",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,name,&len)==ERROR_SUCCESS;
            const bool blank=RegGetValueW(raw,nullptr,L"NullFile",RRF_RT_ANY,nullptr,nullptr,nullptr)==ERROR_SUCCESS;
            if (!blank && !file && RegGetValueW(raw,nullptr,L"Data",RRF_RT_REG_BINARY,nullptr,nullptr,&len)==ERROR_SUCCESS && len<=1024*1024) {
                entry.bytes.resize(len);
                if (RegGetValueW(raw,nullptr,L"Data",RRF_RT_REG_BINARY,nullptr,entry.bytes.data(),&len)!=ERROR_SUCCESS)
                    entry.bytes.clear();
            }
            RegCloseKey(raw);
            if (file) {
                for (const auto& base:{user,common,windows}) {
                    const auto path=base/name;
                    if (!PathFileExistsW(path.c_str())) continue;
                    entry.source=path;
                    break;
                }
                if (entry.source.empty()) continue;
            }
            if (!blank && !file && entry.bytes.empty()) continue;
            SHFILEINFOW info{};
            SHGetFileInfoW(extension,FILE_ATTRIBUTE_NORMAL,&info,sizeof(info),SHGFI_USEFILEATTRIBUTES|SHGFI_TYPENAME);
            entry.name=wstring(info.szTypeName)+L"  "+extension;
            items.push_back(std::move(entry));
            break;
        }
    }
    return items;
}

void Window::templateMenu(POINT point) {
    const auto generation=++crumbGeneration;
    ++shellWorkers;
    std::thread([window=hwnd,generation,point] {
        const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        auto* list=new TemplateList{generation,point,readTemplates()};
        if (SUCCEEDED(hr)) CoUninitialize();
        PostMessageW(window,TemplatesReady,0,reinterpret_cast<LPARAM>(list));
    }).detach();
}

void Window::showTemplates(TemplateList& list) {
    if (list.generation!=crumbGeneration || closing || popupMenu || tool!=Tool::Browse) return;
    templates=std::move(list.items);
    Popup popup;
    for (size_t i=0;i<templates.size();++i) popup.add(UINT(i+1),templates[i].name,L"\uE8A5");
    if (templates.empty()) {
        popup.add(0,tr(Text::NoTemplates),L"");
        popup.rows.back().disabled=true;
    }
    openMenu(std::move(popup),list.origin,Templates);
}

void Window::createItem(Command action,int index) {
    const bool folder=action==NewFolder;
    const Template blank{};
    const auto& item=action==Templates?templates[index]:blank;
    const Path name=action==Templates?wstring(tr(Text::NewFile))+item.extension:
        wstring(tr(folder?Text::NewFolder:Text::NewText));
    auto& p=pane();
    Path path=p.current().path/name;
    for (int n=2;;++n) {
        const Job creation{NewFile,{path}};
        const auto reservation=creation.reserve();
        if (!reservation || conflicts(creation,nullptr)) return showError(hwnd,tr(Text::PathBusy));
        if (folder && CreateDirectoryW(path.c_str(),nullptr)) break;
        if (!item.source.empty() && CopyFileW(item.source.c_str(),path.c_str(),TRUE)) break;
        if (!folder && item.source.empty()) {
            const auto file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (file!=INVALID_HANDLE_VALUE) {
                DWORD written{};
                const bool ok=item.bytes.empty() || (WriteFile(file,item.bytes.data(),DWORD(item.bytes.size()),&written,nullptr) &&
                    written==item.bytes.size());
                const DWORD error=GetLastError();
                CloseHandle(file);
                if (ok) break;
                DeleteFileW(path.c_str());
                return showError(hwnd,errorText(error?error:ERROR_WRITE_FAULT));
            }
        }
        const auto error=GetLastError();
        if (error!=ERROR_ALREADY_EXISTS && error!=ERROR_FILE_EXISTS) return showError(hwnd,errorText(error));
        path=p.current().path/(name.stem().native()+L" ("+to_wstring(n)+L")"+name.extension().native());
    }
    recordCreated(path);
    p.renameNew=path;
    navigate(p.current().path,false,path);
}
