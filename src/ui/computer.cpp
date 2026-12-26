#include "glass.h"
#include "filesystem/watch.h"
#include "filesystem/remote.h"
#include <winioctl.h>
#include "app/update.h"
#include <objidl.h>
#include <propsys.h>
#include <gdiplus.h>

wstring Drive::title() const {
    const auto ready=volume->ready.load();
    const wstring name=ready && !volume->name.empty()?volume->name:tr(ready?volume->type:Text::Disk);
    return name+L" ("+path.root_name().native()+L")";
}

vector<Path> Window::fixedRoots() const {
    vector<Path> roots;
    for (const auto& drive:drives) {
        if ((drive.volume->ready && drive.volume->locked) || drive.kind()!=DRIVE_FIXED || std::ranges::find(ejecting,drive.path)!=ejecting.end()) continue;
        roots.push_back(drive.path);
    }
    return roots;
}

void Window::disconnectTasks(const Path& root) {
    for (auto& job:jobs) {
        if (job.disconnected || !job.uses(root)) continue;
        job.disconnected=true;
        if (&job!=&jobs.front()) continue;
        transfer->cancelled=true;
        transfer->paused=false;
        transfer->paused.notify_all();
    }
}

void Window::releaseDrive(const Path& root,DWORD serial,bool eject) {
    if (!eject) {
        disconnectTasks(root);
        for (auto& row:history)
            if (row.retry && (under(row.source,root) || under(row.retry->target,root))) row.retry.reset();
    }
    const auto offline=std::make_shared<OfflineDrive>(root,serial);
    const auto affectedByDrive=[&](const Location& location) {
        return under(location.path,root) || (location.fast && location.scope==root.native().front());
    };
    const auto suspendHistory=[&](Tab& tab) {
        for (auto* steps:{&tab.previous,&tab.next}) {
            for (auto& location:*steps)
                if (!location.offline && affectedByDrive(location)) location.offline=offline;
            if (!serial && !eject)
                std::erase_if(*steps,[&](const Location& location){return location.offline==offline;});
        }
    };
    if (report && (under(report->root,root) || under(report->right,root))) showTool(Tool::Computer);
    if (tool==Tool::Shell && under(archivePath,root)) showTool(Tool::Computer);
    for (int side=0;side<2;++side) {
        auto& p=panes[side];
        auto& t=p.current();
        for (auto& tab:p.closed) {
            suspendHistory(tab);
            if (!tab.offline && affectedByDrive(tab)) tab.offline=offline;
        }
        if (!serial && !eject)
            std::erase_if(p.closed,[&](const Tab& tab){return tab.offline==offline;});
        for (auto& other:p.tabs) {
            suspendHistory(other);
            if (&other==&t || other.suspended || !affectedByDrive(other)) continue;
            auto saved=std::make_shared<SuspendedLocation>(other,root,serial,false);
            static_cast<Location&>(other)=Location{};
            other.setPath(places.front().path);
            if (serial || eject) other.suspended=std::move(saved);
        }
        const bool indexed=p.engine && std::ranges::any_of(p.engine->roots,[&](const Path& path){return under(path,root);});
        if (indexed && !t.fast) p.stopIndex();
        const bool affected=affectedByDrive(t);
        if (!affected && !(indexed && t.fast)) continue;
        if (editing && side==active) ListView_CancelEditLabel(p.list);
        if (side==active) {
            stopMedia();
            detail.reset();
        }
        const bool reopen=tool==Tool::Browse && !dual && side==active && affected;
        if (affected && p.scan) p.remember();
        if (reopen) showTool(Tool::Computer);
        p.stop();
        if (affected) {
            const auto& home=places.front().path;
            auto saved=std::make_shared<SuspendedLocation>(t,root,serial,reopen);
            static_cast<Location&>(t)=Location{};
            t.setPath(under(home,root)?knownFolder(FOLDERID_Windows):home);
            if (serial || eject) t.suspended=std::move(saved);
        }
        if (tool!=Tool::Browse || side>int(dual)) continue;
        p.width=0;
        start(side);
    }
    if (under(driveTarget,root)) driveTarget.clear();
    invalidateIcons();
}

void Window::resumeDrives(bool rollback) {
    bool reopen=false;
    const auto restore=[&](Location& location,const Path& root,DWORD serial) {
        const auto sameVolume=[&](const Drive& d) {
            if (rollback) return d.path==root && std::ranges::find(ejecting,d.path)!=ejecting.end();
            return serial && d.volume->ready && d.volume->serial==serial;
        };
        const auto match=std::ranges::find_if(drives,sameVolume);
        if (match==drives.end() || std::ranges::count_if(drives,sameVolume)!=1) return false;
        if (root==match->path) return true;
        const auto relocate=[&](const Path& path) {
            return under(path,root)?match->path/path.relative_path():path;
        };
        location.path=relocate(location.path);
        location.top=relocate(location.top);
        std::unordered_set<wstring> selection;
        for (const auto& path:location.selection) selection.insert(relocate(path).native());
        location.selection=std::move(selection);
        if (location.scope==root.native().front()) location.scope=match->path.native().front();
        return true;
    };
    const auto reconnect=[&](Location& location) {
        const auto& saved=location.offline;
        if (saved && restore(location,saved->root,saved->serial)) location.offline.reset();
    };
    for (int side=0;side<2;++side) {
        auto& p=panes[side];
        for (auto* tabs:{&p.tabs,&p.closed}) {
            for (auto& tab:*tabs) {
                reconnect(tab);
                for (auto& step:tab.previous) reconnect(step);
                for (auto& step:tab.next) reconnect(step);
                const auto saved=tab.suspended;
                if (!saved) continue;
                auto location=saved->location;
                if (!restore(location,saved->root,saved->serial)) continue;
                tab.suspended.reset();
                static_cast<Location&>(tab)=std::move(location);
                if (&tab!=&p.current() || side>int(dual)) continue;
                if (saved->reopen && side==active && tool==Tool::Computer) reopen=true;
                if (tool!=Tool::Browse) continue;
                p.width=0;
                start(side);
            }
        }
    }
    if (reopen) showTool(Tool::Browse);
}

void Window::refreshDrives(bool force,DWORD changedMask) {
    const auto& current=liveWindows.front()->drives;
    const DWORD mask=GetLogicalDrives();
    if (!mask) return;
    DWORD oldMask=0;
    std::array<DWORD,26> serials{};
    for (const auto& drive:current) {
        const auto index=drive.path.native().front()-L'A';
        oldMask|=1u<<index;
        serials[index]=drive.serial();
    }
    const auto removed=(oldMask&~mask)|removedVolumes;
    const auto changed=(mask^oldMask)|changedMask|removed;
    const auto now=GetTickCount64();
    if (!changed && !force && !tree.empty() && std::ranges::all_of(current,[&](const Drive& d) {
        return now-d.volume->started<5000;
    })) return;
    vector<Drive> updated;
    for (int i=0;i<26;++i) {
        if (!(mask & (1u<<i))) continue;
        const Path root=wstring(1,wchar_t(L'A'+i))+L":\\";
        const auto previous=std::find_if(current.begin(),current.end(),[&](const Drive& drive) {
            return drive.path==root;
        });
        if (previous!=current.end() && !(changed&(1u<<i)) &&
            (!previous->volume->ready || (!force && now-previous->volume->started<5000) || changed)) {
            updated.push_back(*previous);
            continue;
        }
        auto volume=std::make_shared<Volume>();
        if (!(changed&(1u<<i))) volume->priorSerial=serials[i];
        updated.push_back({root,volume});
        std::thread([ui=GetCurrentThreadId(),root,volume] {
            SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
            const auto type=GetDriveTypeW(root.c_str());
            volume->kind=type;
            if (type==DRIVE_FIXED || type==DRIVE_REMOVABLE) {
                const auto device=CreateFileW((L"\\\\.\\"+root.root_name().native()).c_str(),0,
                    FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
                if (device!=INVALID_HANDLE_VALUE) {
                    STORAGE_PROPERTY_QUERY query{StorageDeviceProperty,PropertyStandardQuery};
                    STORAGE_DEVICE_DESCRIPTOR descriptor{};
                    DWORD bytes{};
                    if (DeviceIoControl(device,IOCTL_STORAGE_QUERY_PROPERTY,&query,sizeof(query),
                                        &descriptor,sizeof(descriptor),&bytes,nullptr))
                        volume->usb=descriptor.BusType==BusTypeUsb;
                    STORAGE_DEVICE_NUMBER number{};
                    if (DeviceIoControl(device,IOCTL_STORAGE_GET_DEVICE_NUMBER,nullptr,0,&number,sizeof(number),&bytes,nullptr))
                        volume->disk=number.DeviceNumber;
                    CloseHandle(device);
                }
            }
            wchar_t name[MAX_PATH+1]{};
            if (!GetVolumeInformationW(root.c_str(),name,ARRAYSIZE(name),&volume->serial,nullptr,nullptr,nullptr,0))
                volume->locked=GetLastError()==DWORD(FVE_E_LOCKED_VOLUME);
            volume->name=name;
            if (volume->name.empty()) {
                switch (type) {
                case DRIVE_REMOTE: volume->type=Text::Network; break;
                case DRIVE_REMOVABLE: volume->type=Text::Removable; break;
                case DRIVE_CDROM: volume->type=Text::Optical; break;
                default: volume->type=Text::LocalDisk;
                }
            }
            ULARGE_INTEGER available{},capacity{};
            if (GetDiskFreeSpaceExW(root.c_str(),&available,&capacity,nullptr)) {
                volume->total=capacity.QuadPart;
                volume->free=available.QuadPart;
            }
            const bool checkLock=!volume->total && !volume->locked && (type==DRIVE_FIXED || type==DRIVE_REMOVABLE);
            if ((volume->total || checkLock) && SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) {
                if (checkLock) {
                    PROPERTYKEY protection{};
                    Microsoft::WRL::ComPtr<IShellItem2> item;
                    ULONG state=0;
                    if (SUCCEEDED(PSGetPropertyKeyFromName(L"System.Volume.BitLockerProtection",&protection)) &&
                        SUCCEEDED(SHCreateItemFromParsingName(root.c_str(),nullptr,IID_PPV_ARGS(&item))) &&
                        SUCCEEDED(item->GetUInt32(protection,&state))) volume->locked=state==6;
                }
                if (volume->total) {
                    SHFILEINFOW info{};
                    SHGetFileInfoW(root.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON);
                    if (info.hIcon) volume->icon=monochromeIcon(info.hIcon);
                }
                CoUninitialize();
            }
            volume->ready=true;
            EnumThreadWindows(ui,[](HWND target,LPARAM)->BOOL {
                wchar_t name[64];
                GetClassNameW(target,name,ARRAYSIZE(name));
                if (!wcscmp(name,L"Wclar.Window")) PostMessageW(target,DriveReady,0,0);
                return TRUE;
            },0);
        }).detach();
    }
    removedVolumes=0;
    for (auto peer:liveWindows) {
        peer->drives=updated;
        if (changed || peer->tree.empty()) peer->resetTree();
        InvalidateRect(peer->hwnd,nullptr,FALSE);
    }
    if (!oldMask || !changed) return;
    for (int i=0;i<26;++i) {
        const DWORD bit=1u<<i;
        if (!(changed&bit)) continue;
        const Path root=wstring(1,wchar_t(L'A'+i))+L":\\";
        folderSizes.invalidate(root,true);
        std::erase_if(spaceHistory,[&](const auto& entry){return under(entry->root,root);});
        if (removed&bit) for (auto peer:liveWindows) peer->releaseDrive(root,serials[i],false);
    }
    for (auto peer:liveWindows) {
        if (peer->tool!=Tool::Browse) continue;
        for (int side=0;side<=int(peer->dual);++side) {
            auto& p=peer->panes[side];
            const auto& t=p.current();
            if (t.fast && t.scope==1) {
                if (p.engine && p.engine->matches(peer->fixedRoots())) continue;
                p.remember();
                peer->start(side);
                continue;
            }
            const auto drive=t.fast && t.scope>1?t.scope:PathGetDriveNumberW(t.path.c_str())+L'A';
            if (drive<L'A' || drive>L'Z' || !(changed&mask&(1u<<(drive-L'A')))) continue;
            p.remember();
            peer->start(side,t.fast);
        }
    }
}

void Window::resetTree() {
    treeMotion={};
    foldIndex=-2;
    tree.clear();
    treeCursor=cardCursor=-1;
    revealTree.clear();
    expandChildren.clear();
    for (int i=1;i<int(places.size());++i)
        if (!places[i].path.empty()) tree.push_back({places[i].path,1,i});
    for (int i=0;i<int(drives.size());++i) tree.push_back({drives[i].path,1,-1,i});
    hits.clear();
    previousHover=hover=-1;
}

void Window::finishFold() {
    if (foldIndex==-1 && !opening) {
        computerExpanded=false;
        treeCursor=-1;
    }
    if (foldIndex>=0 && !opening) {
        tree[foldIndex].branch.reset();
        const auto first=tree.begin()+foldIndex+1;
        tree.erase(first,first+foldCount);
        if (treeCursor>foldIndex) treeCursor=std::max(foldIndex,treeCursor-foldCount);
    }
    foldIndex=-2;
    treeMotion={};
    hits.clear();
    previousHover=hover=-1;
}

void Window::toggleBranch(int index) {
    hits.clear();
    previousHover=hover=-1;
    InvalidateRect(hwnd,&sidebar,FALSE);
    if (index==foldIndex) {
        foldFrom=foldFrom+(float(opening)-foldFrom)*treeMotion.value;
        opening=!opening;
        play(treeMotion,270);
        return;
    }
    if (foldIndex!=-2) {
        if (!opening && foldIndex>=0 && index>foldIndex) {
            if (index<=foldIndex+foldCount) opening=true;
            if (!opening) index-=foldCount;
        }
        finishFold();
    }
    foldIndex=index;
    opening=index<0?!computerExpanded:!tree[index].branch;
    foldFrom=opening?0.f:1.f;
    play(treeMotion,300);
    if (index<0) {
        computerExpanded=true;
        foldCount=int(tree.size());
        if (!animate) finishFold();
        return;
    }
    auto& node=tree[index];
    const int depth=node.depth+1;
    const auto first=tree.begin()+index+1;
    if (!opening) {
        const auto end=std::find_if(first,tree.end(),[depth](const TreeItem& child) {
            return child.depth<depth;
        });
        foldCount=int(end-first);
        if (!animate) finishFold();
        return;
    }
    foldCount=1;
    auto branch=std::make_shared<Branch>();
    node.branch=branch;
    std::thread([window=hwnd,path=node.path,depth,showHidden=hidden,branch] {
        SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
        WIN32_FIND_DATAW data{};
        const auto handle=FindFirstFileExW((path/L"*").c_str(),FindExInfoBasic,&data,
                                            FindExSearchLimitToDirectories,nullptr,FIND_FIRST_EX_LARGE_FETCH);
        DWORD error=ERROR_SUCCESS;
        if (handle==INVALID_HANDLE_VALUE) error=GetLastError();
        if (handle!=INVALID_HANDLE_VALUE) {
            do {
                if (branch.use_count()==1) {
                    FindClose(handle);
                    return;
                }
                const auto attr=data.dwFileAttributes;
                if (!(attr&FILE_ATTRIBUTE_DIRECTORY) || (visibilityOf(attr)&~showHidden)) continue;
                if (wcscmp(data.cFileName,L".")==0 || wcscmp(data.cFileName,L"..")==0) continue;
                branch->children.push_back({path/data.cFileName,depth,-1,-1,bool(attr&FILE_ATTRIBUTE_REPARSE_POINT)});
            } while (FindNextFileW(handle,&data));
            error=GetLastError();
            FindClose(handle);
        }
        const bool complete=error==ERROR_NO_MORE_FILES || error==ERROR_FILE_NOT_FOUND;
        branch->status=complete?Text::NoChildren:Text::Unreadable;
        std::sort(branch->children.begin(),branch->children.end(),[](const TreeItem& a,const TreeItem& b) {
            return StrCmpLogicalW(a.path.c_str(),b.path.c_str())<0;
        });
        branch->ready=true;
        PostMessageW(window,BranchReady,0,0);
    }).detach();
    if (treeCursor>index) ++treeCursor;
    tree.insert(first,TreeItem{{},depth});
    if (!animate) finishFold();
}

void Window::insertBranches() {
    for (int i=int(tree.size())-1;i>=0;--i) {
        const auto branch=tree[i].branch;
        if (!branch || branch->inserted || !branch->ready) continue;
        branch->inserted=true;
        auto& children=branch->children;
        if (children.empty()) continue;
        const int added=int(children.size())-1;
        if (foldIndex==-1 || (i>=foldIndex && i<=foldIndex+foldCount && foldIndex>=0)) foldCount+=added;
        if (foldIndex>i) foldIndex+=added;
        if (treeCursor>i) treeCursor+=added;
        const auto first=tree.begin()+i+1;
        *first=std::move(children.front());
        tree.insert(first+1,std::make_move_iterator(children.begin()+1),std::make_move_iterator(children.end()));
        vector<TreeItem>().swap(children);
    }
    hits.clear();
    previousHover=hover=-1;
    if (sidebarFocus && (!revealTree.empty() || !expandChildren.empty())) revealBranch();
    InvalidateRect(hwnd,&sidebar,FALSE);
}

void Window::revealBranch() {
    InvalidateRect(hwnd,&sidebar,FALSE);
    if (!expandChildren.empty()) {
        for (int i=treeCursor+1;i<int(tree.size());++i) {
            const auto& node=tree[i];
            if (node.path.empty()) {
                if (!tree[i-1].branch->inserted) return;
                continue;
            }
            if (treeCursor>=0 && node.depth<=tree[treeCursor].depth) break;
            if (node.link || node.branch || node.path.parent_path()!=expandChildren) continue;
            toggleBranch(i);
            return;
        }
        expandChildren.clear();
        return;
    }
    treeCursor=-1;
    for (int i=0;i<int(tree.size());++i) {
        const auto& node=tree[i];
        if (node.path.empty() || !PathIsPrefixW(node.path.c_str(),revealTree.c_str())) continue;
        if (treeCursor<0 || node.path.native().size()>tree[treeCursor].path.native().size()) treeCursor=i;
        if (!_wcsicmp(node.path.c_str(),revealTree.c_str())) break;
    }
    if (treeCursor>=0) {
        const auto& node=tree[treeCursor];
        if (!node.link && _wcsicmp(node.path.c_str(),revealTree.c_str())) {
            if (!node.branch) return toggleBranch(treeCursor);
            if (!node.branch->inserted) return;
        }
    }
    revealTree.clear();
}

struct SidebarRows {
    int header,tools,spaces,settings;
    explicit SidebarRows(const Window& w) {
        header=-int(w.pins.size())-1;
        tools=2+(w.tagsExpanded?allTags+1:0);
        spaces=tools+5;
        settings=spaces+int(w.spaces.size())+1;
    }
};

bool Window::navigationKey(UINT key,bool shift) {
    const SidebarRows rows(*this);
    const bool home=tool==Tool::Computer;
    if (key==VK_F6 || (key==VK_TAB && (home || sidebarFocus))) {
        if (tool!=Tool::Browse && !home) {
            sidebarFocus=!sidebarFocus;
            sideCursor=rows.header;
            SetFocus(sidebarFocus?hwnd:results);
            InvalidateRect(hwnd,&sidebar,FALSE);
            return true;
        }
        const auto& p=pane();
        const int current=sidebarFocus?0:home?1:GetFocus()==p.address?2:GetFocus()==p.filter?3:1;
        const int count=home?2:4;
        int next=(current+(shift?count-1:1))%count;
        if (!next && !sidebar.right) next=shift?count-1:1;
        sidebarFocus=next==0;
        if (sidebarFocus) sideCursor=rows.header;
        revealTree.clear();
        expandChildren.clear();
        if (sidebarFocus || home) SetFocus(hwnd);
        if (home && !sidebarFocus) cardCursor=std::max(0,cardCursor);
        if (!home && next==1) focus(active);
        if (next>=2) {
            const auto edit=next==2?p.address:p.filter;
            SetFocus(edit);
            SendMessageW(edit,EM_SETSEL,0,-1);
        }
        InvalidateRect(hwnd,nullptr,FALSE);
        return true;
    }
    if (!sidebarFocus && !home) return false;
    const bool context=key==VK_APPS || (key==VK_F10 && shift);
    const auto menu=[&](Command action,int index,const Path& path) {
        POINT pt{sidebar.right,px(140)};
        for (auto& hit:hits) {
            if (hit.command!=action || hit.index!=index || bool(hit.rect.left<sidebar.right)!=sidebarFocus) continue;
            pt={hit.rect.left,hit.rect.bottom};
            break;
        }
        ClientToScreen(hwnd,&pt);
        if (action==DriveOpen) return driveMenu(path,pt);
        quickMenu(path,pt);
    };
    if (!sidebarFocus) {
        const int disks=int(drives.size()), links=disks+int(places.size())-1, last=links+1;
        const int width=content.right-content.left-px(52);
        const int cols=std::clamp((width+px(16))/px(314),1,4);
        const int folders=std::clamp(width/px(166),2,3);
        if (context && cardCursor>=0 && cardCursor<disks) {
            menu(DriveOpen,cardCursor,drives[cardCursor].path);
            return true;
        }
        if (context && cardCursor>=disks && cardCursor<links) {
            const int index=cardCursor-disks+1;
            menu(Place,index,places[index].path);
            return true;
        }
        if (key==VK_RETURN && cardCursor>=0) {
            const int card=cardCursor;
            if (card<disks) command(DriveOpen,card);
            if (card>=disks && card<links) command(Place,card-disks+1);
            if (card>=links) command(card==links?PortableDevices:NetworkPage);
            return true;
        }
        switch (key) {
        case VK_HOME: cardCursor=0;break;
        case VK_END: cardCursor=last;break;
        case VK_LEFT: --cardCursor;break;
        case VK_RIGHT: ++cardCursor;break;
        case VK_UP:
            cardCursor-=cardCursor<disks?cols:folders;
            break;
        case VK_DOWN:
            if (cardCursor<0) {cardCursor=0;break;}
            cardCursor+=cardCursor<disks?cols:folders;
            break;
        default: return false;
        }
        cardCursor=std::clamp(cardCursor,0,last);
        InvalidateRect(hwnd,&content,FALSE);
        return true;
    }
    if (key==VK_ESCAPE) {
        sidebarFocus=false;
        if (tool==Tool::Browse) focus(active);
        if (!home && tool!=Tool::Browse) SetFocus(results);
        InvalidateRect(hwnd,&sidebar,FALSE);
        return true;
    }
    if (key==VK_SHIFT || key==VK_CONTROL || key==VK_MENU) return false;
    revealTree.clear();
    expandChildren.clear();
    if (foldIndex!=-2) finishFold();
    const int i=treeCursor;
    const int last=computerExpanded?int(tree.size())-1:-1;
    sideCursor=std::clamp(sideCursor,rows.header,rows.settings);
    const auto selectRow=[&](int next) {
        if (!next) {
            treeCursor=sideCursor<0?-1:last;
            while (treeCursor>=0 && tree[treeCursor].path.empty()) --treeCursor;
        }
        sideCursor=next;
        InvalidateRect(hwnd,&sidebar,FALSE);
        return true;
    };
    if (key==VK_HOME) return selectRow(rows.header);
    if (key==VK_END) return selectRow(rows.settings);
    if (key==VK_UP && (sideCursor || i<0)) return selectRow(std::max(rows.header,sideCursor-1));
    if (key==VK_DOWN && (sideCursor || i==last)) return selectRow(std::min(rows.settings,sideCursor+1));
    if (sideCursor) {
        const int pin=sideCursor-rows.header-1;
        if (context && sideCursor<0 && pin>=0) {
            menu(Place,int(places.size())+pin,pins[pin]);
            return true;
        }
        if (sideCursor==1 && (key==VK_LEFT || key==VK_RIGHT)) {
            if (tagsExpanded!=(key==VK_RIGHT)) command(ToggleTags);
            return true;
        }
        if (key!=VK_RETURN && key!=VK_SPACE) return false;
        if (sideCursor==rows.header) {editQuickAccess();return true;}
        if (sideCursor==1) {command(ToggleTags);return true;}
        if (sideCursor==rows.settings) {settings();return true;}
        sidebarFocus=false;
        if (sideCursor<0) command(Place,int(places.size())+pin);
        if (sideCursor>=2 && sideCursor<rows.tools) command(ShowTag,sideCursor-2);
        if (sideCursor==rows.tools) showTool(Tool::Compare);
        if (sideCursor==rows.tools+1) showTool(Tool::TextDiff);
        if (sideCursor==rows.tools+2) showTool(Tool::Space);
        if (sideCursor==rows.tools+3) command(RecyclePage);
        if (sideCursor==rows.tools+4) command(RemoteConnections);
        if (sideCursor>=rows.spaces) {
            const int index=sideCursor-rows.spaces;
            command(index==int(spaces.size())?SaveSpace:LoadSpace,index);
        }
        if (tool==Tool::Browse) focus(active);
        return true;
    }
    const bool expanded=i<0?computerExpanded:bool(tree[i].branch);
    if (context && i>=0 && tree[i].drive>=0) {
        menu(DriveOpen,tree[i].drive,tree[i].path);
        return true;
    }
    if (context && i>=0 && !tree[i].path.empty()) {
        menu(TreeOpen,i,tree[i].path);
        return true;
    }
    switch (key) {
    case VK_SPACE:
    case VK_RETURN:
        if (i<0) showTool(Tool::Computer);
        if (i>=0 && tree[i].drive>=0) {command(DriveOpen,tree[i].drive);return true;}
        if (i>=0) navigate(tree[i].path);
        return true;
    case VK_DOWN:
        while (treeCursor<last && tree[++treeCursor].path.empty()) {}
        if (treeCursor>=0 && tree[treeCursor].path.empty()) {
            treeCursor=i;
            return selectRow(1);
        }
        break;
    case VK_UP:
        while (treeCursor>=0 && --treeCursor>=0 && tree[treeCursor].path.empty()) {}
        break;
    case VK_LEFT:
    case VK_SUBTRACT:
        if (expanded) {toggleBranch(i);break;}
        if (key==VK_LEFT && i>=0)
            while (--treeCursor>=0 && tree[treeCursor].depth>=tree[i].depth) {}
        break;
    case VK_MULTIPLY:
    case VK_RIGHT:
    case VK_ADD:
        if (i>=0 && tree[i].link) break;
        if (i>=0 && key==VK_MULTIPLY) expandChildren=tree[i].path;
        if (!expanded) {toggleBranch(i);break;}
        if (key==VK_MULTIPLY && i>=0) revealBranch();
        if (key==VK_RIGHT && i<last && !tree[i+1].path.empty()) ++treeCursor;
        break;
    default: return false;
    }
    InvalidateRect(hwnd,&sidebar,FALSE);
    return true;
}

void Window::drawSidebar(HDC dc) {
    const int step=px(34), height=px(32), gap=px(10), right=sidebar.right-px(8);
    const int quick=px(39);
    const RECT view{0,0,sidebar.right,sidebar.bottom-px(52)};
    const int computer=quick+step*int(pins.size())+gap;
    const int count=computerExpanded?int(tree.size()):0;
    const float progress=foldFrom+(float(opening)-foldFrom)*treeMotion.value;
    const int folded=treeMotion.duration?foldCount:0;
    const int extent=std::min(folded*step,int(view.bottom));
    const int shown=int(progress*extent);
    const int hiddenHeight=folded*step-shown;
    const int foldTop=computer+(foldIndex+2)*step;
    const int tagsTop=computer+(1+count)*step+gap+height-hiddenHeight;
    const int tools=tagsTop+(tagsExpanded?(allTags+1)*step:0)+gap+height;
    const int workspaces=tools+5*step+gap+height;
    maxScroll=std::max(0,workspaces+(1+int(spaces.size()))*step+gap-int(view.bottom));
    const SidebarRows rows(*this);
    int focusTop=computer+(treeCursor+1)*step;
    if (sidebarFocus) {
        sideCursor=std::clamp(sideCursor,rows.header,rows.settings);
        if (sideCursor<0) focusTop=quick+(sideCursor-rows.header-1)*step;
        if (sideCursor==rows.header) focusTop=quick-height;
        if (sideCursor==1) focusTop=tagsTop-height;
        if (sideCursor>=2) focusTop=tagsTop+(sideCursor-2)*step;
        if (sideCursor>=rows.tools) focusTop=tools+(sideCursor-rows.tools)*step;
        if (sideCursor>=rows.spaces) focusTop=workspaces+(sideCursor-rows.spaces)*step;
        if (sideCursor!=rows.settings) scroll=std::clamp(scroll,focusTop+height-int(view.bottom),focusTop);
    }
    scroll=std::min(scroll,maxScroll);
    const int begin=std::max(0,(scroll-computer-step)/step);
    const int end=std::min(count,(scroll+int(view.bottom)-computer+hiddenHeight)/step);
    const auto treeY=[&](int i) {
        return computer+(1+i)*step-(i>foldIndex+folded?hiddenHeight:0);
    };
    const auto nextRow=[&](int i) {
        if (folded && i>foldIndex && i<=foldIndex+folded && treeY(i)+step>=foldTop+shown)
            return foldIndex+folded+1;
        return i+1;
    };
    const int saved=SaveDC(dc);
    const auto first=hits.size();
    IntersectClipRect(dc,0,0,sidebar.right,view.bottom);
    int selected=-1;
    if (tool==Tool::Computer) selected=computer;
    if (tool==Tool::Tags && tagsExpanded) selected=tagsTop+tagFilter*step;
    if (tool==Tool::Compare) selected=tools;
    if (tool==Tool::TextDiff) selected=tools+step;
    if (tool==Tool::Space) selected=tools+2*step;
    if (tool==Tool::Shell && shellPage==RecyclePage && archivePath.empty()) selected=tools+3*step;
    if (tool==Tool::Browse && isRemote(tab().path)) selected=tools+4*step;
    if (tool==Tool::Browse) {
        const auto current=[&](const Path& path) {return !_wcsicmp(path.c_str(),tab().path.c_str());};
        for (int i=0;i<int(pins.size()) && selected<0;++i)
            if (current(pins[i])) selected=quick+i*step;
        int ancestor=-1;
        for (int i=begin;i<end && selected<0;i=nextRow(i)) {
            const auto& path=tree[i].path;
            if (current(path)) selected=treeY(i);
            if (!path.empty() && PathIsPrefixW(path.c_str(),tab().path.c_str())) ancestor=treeY(i);
        }
        if (selected<0) selected=ancestor;
    }
    if (selected!=sideTarget) {
        sideFrom=sideTarget<0?selected-px(12):sideFrom+int((sideTarget-sideFrom)*sideMotion.value);
        sideTarget=selected;
        if (firstFrame || treeMotion.duration) sideFrom=selected;
        if (selected>=0 && sideFrom!=selected) play(sideMotion,290);
    }
    const int lensTop=sideFrom+int((selected-sideFrom)*sideMotion.value);
    if (selected>=0) {
        const int y=lensTop-scroll;
        const float pulse=tool==Tool::Browse?4*pathMotion.value*(1-pathMotion.value):0;
        const int inset=int(px(4)*std::max(pulse,4*sideMotion.value*(1-sideMotion.value)));
        if (y+height>0 && y<sidebar.bottom)
            glass(dc,{px(8)+inset,y-inset,right-inset,y+height+inset},Material::Selection);
    }
    const auto group=[&](int top,LPCWSTR name) {
        label(dc,{px(20),top-height-scroll,right,top-scroll},name,captionFont,muted);
    };
    const auto row=[&](int top,Command cmd,int index,const wstring& icon,const wstring& name,int left) {
        const int y=top-scroll;
        if (y+height<=0 || y>=sidebar.bottom) return;
        button(dc,{left,y,right,y+height},cmd,active,index,icon,name,top==selected);
    };
    const auto arrow=[&](int top,int left,int index,bool expanded,Command command=TreeToggle) {
        const int y=top-scroll;
        if (y+height<=0 || y>=sidebar.bottom) return;
        RECT box{left-px(20),y,left,y+height};
        const bool hot=hover==int(hits.size());
        auto target=box;
        if (command==ToggleTags) target.left=gap;
        hits.push_back({target,command,active,index,true});
        const float amount=command==TreeToggle && index==foldIndex?progress:float(expanded);
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.TranslateTransform((box.left+box.right)*.5f,(box.top+box.bottom)*.5f);
        g.RotateTransform(90.f*amount);
        g.ScaleTransform(dpi/96.f,dpi/96.f);
        Gdiplus::Pen pen(Gdiplus::Color(night?0xffd2d6dc:hot || top==selected?0xff151515:0xff737373),1.55f);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        const Gdiplus::Point shape[]{{-2,-4},{2,0},{-2,4}};
        g.DrawLines(&pen,shape,3);
    };
    button(dc,{gap,quick-height-scroll,right,quick-scroll},EditQuickAccess,active,0,L"",tr(Text::QuickAccess));
    for (int i=0;i<int(pins.size());++i) {
        const int top=quick+i*step;
        if (top+height<=scroll || top-scroll>=view.bottom) continue;
        const auto& path=pins[i];
        const auto place=placeAt(path);
        const int index=int(places.size())+i;
        if (place!=places.end()) {
            row(top,Place,index,place->icon,tr(place->name),gap);
            continue;
        }
        row(top,Place,index,L"\uE840",path.has_filename()?path.filename().native():path.native(),gap);
    }

    arrow(computer,px(28),-1,computerExpanded);
    row(computer,ShowTool,int(Tool::Computer),L"\uE7F4",tr(Text::Computer),px(28));
    for (int i=begin;i<end;i=nextRow(i)) {
        const auto& item=tree[i];
        const int top=treeY(i);
        const bool revealing=folded && i>foldIndex && i<=foldIndex+folded;
        if (revealing && top+height>foldTop+shown) continue;
        const int slide=revealing?int((1-progress)*px(16)):0;
        const int left=px(28+std::min(item.depth,5)*14)+slide;
        if (item.path.empty()) {
            const auto& parent=*tree[i-1].branch;
            label(dc,{left,top-scroll,right,top-scroll+height},
                  tr(parent.inserted?parent.status:Text::Reading),captionFont,muted);
            continue;
        }
        if (!item.link) arrow(top,left,i,bool(item.branch));
        if (item.place>=0) {
            const auto& place=places[item.place];
            row(top,Place,item.place,place.icon,tr(place.name),left);
            continue;
        }
        if (item.drive>=0) {
            row(top,DriveOpen,item.drive,L"\uEDA2",drives[item.drive].title(),left);
            continue;
        }
        row(top,TreeOpen,i,L"\uE8B7",item.path.filename().native(),left);
    }

    group(tagsTop,tr(Text::Tags));
    arrow(tagsTop-height,right-px(4),0,tagsExpanded,ToggleTags);
    if (tagsExpanded) {
        for (int i=0;i<=allTags;++i)
            row(tagsTop+i*step,ShowTag,i,L"\uE8EC",tr(tagNames[i]),gap);
    }
    group(tools,tr(Text::Tools));
    row(tools,ShowTool,int(Tool::Compare),L"\uE8AB",tr(Text::Compare),gap);
    row(tools+step,ShowTool,int(Tool::TextDiff),L"\uE8A5",tr(Text::TextDiff),gap);
    row(tools+2*step,ShowTool,int(Tool::Space),L"\uEB05",tr(Text::Space),gap);
    row(tools+3*step,RecyclePage,0,L"\uE74D",tr(Text::Bin),gap);
    row(tools+4*step,RemoteConnections,0,L"\uE968",tr(Text::RemoteConnections),gap);
    group(workspaces,tr(Text::Workspaces));
    for (int i=0;i<int(spaces.size());++i)
        row(workspaces+step*i,LoadSpace,i,L"\uE8B7",spaces[i].name,gap);
    row(workspaces+step*int(spaces.size()),SaveSpace,0,L"\uE74E",tr(Text::SaveWorkspace),gap);
    for (size_t n=first;n<hits.size();++n) IntersectRect(&hits[n].rect,&hits[n].rect,&view);
    if (maxScroll>0) {
        const int length=MulDiv(view.bottom,view.bottom,view.bottom+maxScroll);
        const int top=MulDiv(scroll,view.bottom-length,maxScroll);
        fill(dc,{sidebar.right-px(4),top,sidebar.right-px(1),top+length},RGB(192,192,192));
    }
    RestoreDC(dc,saved);
    fill(dc,{px(16),view.bottom,sidebar.right-px(16),view.bottom+1},line);
    button(dc,{gap,view.bottom+px(8),right,sidebar.bottom-px(8)},Settings,active,0,L"\uE713",tr(Text::Settings));
    if (sidebarFocus) {
        const int y=sideCursor==rows.settings?view.bottom+px(9):focusTop-scroll;
        RECT highlight{gap,y,right,y+height};
        DrawFocusRect(dc,&highlight);
    }
    static const wstring version=L"v"+wstring(currentVersion());
    const bool hasUpdate=updates.notify();
    label(dc,{px(106),view.bottom,right-px(hasUpdate?30:14),sidebar.bottom},version,captionFont,muted,DT_RIGHT);
    if (hasUpdate) tagDot(dc,right-px(18),(view.bottom+sidebar.bottom)/2,px(9),0);
}

void Window::drawComputer(HDC dc) {
    const int left=content.left+px(26), right=content.right-px(26), width=right-left;
    const int top=px(58), bottom=content.bottom+px(32);
    const int gap=px(16), step=px(116);
    const int columns=std::clamp((width+gap)/px(314),1,4);
    const int rows=(int(drives.size())+columns-1)/columns;
    const int folders=std::clamp(width/px(166),2,3);
    const int folderRows=(int(places.size())-2+folders)/folders;
    const int needed=px(182)+rows*step+folderRows*px(60);
    computerMaxScroll=std::max(0,needed-(bottom-top));
    if (!sidebarFocus && cardCursor>=0) {
        const int place=cardCursor-int(drives.size());
        const int row=place>=int(places.size())-1?folderRows:place/folders;
        const int y=place<0?px(56)+(cardCursor/columns)*step:px(111)+rows*step+row*px(60);
        const int height=place<0?step:px(60);
        computerScroll=std::clamp(computerScroll,y+height-(bottom-top),y);
    }
    computerScroll=std::min(computerScroll,computerMaxScroll);
    const int saved=SaveDC(dc);
    const auto first=hits.size();
    const RECT view{content.left,top,content.right,bottom};
    IntersectClipRect(dc,view.left,top,view.right,bottom);
    const int heading=top+px(16)-computerScroll;
    label(dc,{left,heading,right,heading+px(32)},tr(Text::Devices),strong,ink);
    button(dc,{right-px(206),heading,right,heading+px(32)},MapDrive,active,0,L"\uE8CE",tr(Text::MapDrive));
    const int grid=heading+px(40);
    for (int i=0;i<int(drives.size());++i) {
        const int y=grid+(i/columns)*step;
        if (y>=bottom || y+step<=top) continue;
        const int x=left+(width+gap)*(i%columns)/columns;
        const int edge=left+(width+gap)*(i%columns+1)/columns-gap;
        const RECT card{x,y,edge,y+step-gap};
        const auto& drive=drives[i];
        const auto& volume=*drive.volume;
        const bool ready=volume.ready;
        const bool hot=hover==int(hits.size());
        hits.push_back({card,DriveOpen,active,i,true});
        glass(dc,card,cardCursor==i && !sidebarFocus?Material::Selection:Material::Card);
        if (hot) glass(dc,card,Material::Hover,hoverMotion.value*.55f);
        const bool narrow=edge-x<px(284);
        const int start=x+px(narrow?52:64), end=edge-px(narrow?10:16);
        if (ready && volume.icon)
            DrawIconEx(dc,x+px(narrow?8:15),y+px(30),volume.icon,px(38),px(38),0,nullptr,DI_NORMAL);
        if (!ready || !volume.icon)
            label(dc,{x,y,start,y+px(100)},L"\uEDA2",titleFont,accent,DT_CENTER);
        const bool hasCapacity=ready && volume.total;
        const double used=hasCapacity?1.-double(volume.free)/volume.total:0;
        const bool low=used>=.9;
        label(dc,{start,y+px(10),end-px(hasCapacity?46:0),y+px(40)},drive.title(),strong,ink);
        if (hasCapacity)
            label(dc,{end-px(46),y+px(10),end,y+px(40)},to_wstring(int(used*100+.5))+L"%",
                  low?strong:captionFont,low?accent:muted,DT_RIGHT);
        if (!ready || hasCapacity) {
            using namespace Gdiplus;
            Graphics graphics(dc);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            const float thickness=float(px(8)), radius=thickness/2;
            const float lineY=float(y+px(50));
            Pen track(Color(night?0xff414348:0xffe6e6e6),thickness);
            Pen bar(night?Color(0xffe3e4e6):low?Color(0xff000000):Color(0xff282828),thickness);
            for (auto pen:{&track,&bar}) pen->SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            graphics.DrawLine(&track,start+radius,lineY,end-radius,lineY);
            if (used>0) graphics.DrawLine(&bar,start+radius,lineY,
                start+radius+float(used)*(end-start-thickness),lineY);
        }
        const RECT details{start,y+px(59),end,y+px(88)};
        if (!hasCapacity) {
            auto state=ready?Text::NoCapacity:Text::Reading;
            if (ready && volume.kind==DRIVE_REMOTE) state=Text::Unavailable;
            if (ready && volume.locked) state=Text::LockedDisk;
            label(dc,details,tr(state),captionFont,muted);
            continue;
        }
        const auto capacity=low?tr(Text::LowSpace)+formatSize(volume.free)+L" / "+formatSize(volume.total):
            formatSize(volume.free)+tr(Text::FreeOf)+formatSize(volume.total);
        label(dc,details,capacity,captionFont,low?accent:muted);
    }
    const int folderTop=grid+rows*step+px(15);
    label(dc,{left,folderTop,right,folderTop+px(32)},tr(Text::Folders),strong,ink);
    for (int i=1;i<int(places.size());++i) {
        const int col=(i-1)%folders;
        const int x=left+(width+gap)*col/folders;
        const int edge=left+(width+gap)*(col+1)/folders-gap;
        const int y=folderTop+px(40)+(i-1)/folders*px(60);
        const RECT box{x,y,edge,y+px(46)};
        glass(dc,box,cardCursor==int(drives.size())+i-1 && !sidebarFocus?Material::Selection:Material::Card);
        button(dc,box,Place,active,i,places[i].icon,tr(places[i].name));
    }
    const int linksTop=folderTop+px(40)+folderRows*px(60);
    const int middle=(left+right)/2;
    const RECT devices{left,linksTop,middle-gap/2,linksTop+px(46)};
    const RECT network{middle+gap/2,linksTop,right,linksTop+px(46)};
    const int links=int(drives.size()+places.size())-1;
    glass(dc,devices,!sidebarFocus && cardCursor==links?Material::Selection:Material::Card);
    glass(dc,network,!sidebarFocus && cardCursor==links+1?Material::Selection:Material::Card);
    button(dc,devices,PortableDevices,active,0,L"\uE8EA",tr(Text::Portable));
    button(dc,network,NetworkPage,active,0,L"\uE968",tr(Text::BrowseNetwork));
    for (size_t i=first;i<hits.size();++i) IntersectRect(&hits[i].rect,&hits[i].rect,&view);
    if (computerMaxScroll) {
        const int length=MulDiv(bottom-top,bottom-top,needed);
        const int y=top+MulDiv(computerScroll,bottom-top-length,computerMaxScroll);
        fill(dc,{content.right-px(6),y,content.right-px(2),y+length},RGB(192,192,192));
    }
    RestoreDC(dc,saved);
}
