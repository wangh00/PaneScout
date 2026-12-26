#include "glass.h"
#include <cstring>
#include <winnetwk.h>
#include "menu.h"
#include "filesystem/remote.h"

constexpr int savedSearchBase=1000000;
constexpr int runningBase=0x30000000;
constexpr int speedBase=0x60000000;
constexpr Bytes speedOptions[]{0,1,2,5,10,20,50,100};

wstring shortcutName(WORD key) {
    if (!key) return {};
    wstring text;
    if (HIBYTE(key)&HOTKEYF_CONTROL) text+=L"Ctrl+";
    if (HIBYTE(key)&HOTKEYF_ALT) text+=L"Alt+";
    if (HIBYTE(key)&HOTKEYF_SHIFT) text+=L"Shift+";
    const int code=LOBYTE(key);
    if (code==VK_RETURN) return text+L"Enter";
    if (code>=VK_F1 && code<=VK_F12) return text+L"F"+to_wstring(code-VK_F1+1);
    return text+wchar_t(code);
}

bool shortcutAllowed(WORD key) {
    if (!key || key==MAKEWORD(VK_RETURN,HOTKEYF_ALT)) return true;
    const wchar_t code=LOBYTE(key);
    const auto mods=HIBYTE(key);
    if (mods>7) return false;
    if (code>=VK_F1 && code<=VK_F12)
        return code!=VK_F3 && code!=VK_F4 && code!=VK_F5 && code!=VK_F6 && code!=VK_F10 && code!=VK_F11;
    if (code<'A' || code>'Z' || !(mods&(HOTKEYF_CONTROL|HOTKEYF_ALT))) return false;
    if (mods==HOTKEYF_CONTROL) return !wcschr(L"ACDEFLNRTVWXYZ",code);
    if (mods==(HOTKEYF_CONTROL|HOTKEYF_SHIFT)) return !wcschr(L"CEKMTZ",code);
    if (mods==HOTKEYF_ALT && code=='D') return false;
    return true;
}

vector<Path> droppedPaths(HDROP drop) {
    vector<Path> items;
    const auto count=DragQueryFileW(drop,0xffffffff,nullptr,0);
    for (UINT i=0;i<count;++i) {
        wstring path(DragQueryFileW(drop,i,nullptr,0)+1,0);
        DragQueryFileW(drop,i,path.data(),UINT(path.size()));
        path.pop_back();
        items.emplace_back(path);
        if (isRemote(items.back())) {
            const auto root=remoteRoot(items.back());
            if (!validName(root.filename().native()) || root==items.back()) return {};
            for (const auto& part:items.back().lexically_relative(root))
                if (!validName(part.native())) return {};
            if (remoteRoot(items.front())!=root) return {};
        }
        if (isRemote(items.front())!=isRemote(items.back())) return {};
    }
    return items;
}

static bool clipboardMove() {
    const auto effect=GetClipboardData(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
    if (GlobalSize(effect)<sizeof(DWORD)) return false;
    const auto value=static_cast<const DWORD*>(GlobalLock(effect));
    if (!value) return false;
    const bool move=(*value&(DROPEFFECT_COPY|DROPEFFECT_MOVE|DROPEFFECT_LINK))==DROPEFFECT_MOVE;
    GlobalUnlock(effect);
    return move;
}

void Window::syncCutPaths() {
    KillTimer(hwnd,61);
    vector<Path> paths;
    if (IsClipboardFormatAvailable(CF_HDROP) &&
        IsClipboardFormatAvailable(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT))) {
        if (!OpenClipboard(hwnd)) {
            SetTimer(hwnd,61,150,nullptr);
            return;
        }
        if (clipboardMove()) {
            const auto files=static_cast<HDROP>(GetClipboardData(CF_HDROP));
            if (files) paths=droppedPaths(files);
        }
        CloseClipboard();
        std::sort(paths.begin(),paths.end(),PathOrder{});
    }
    if (paths==cutPaths) return;
    cutPaths=std::move(paths);
    clearListFrame();
    for (const auto list:{panes[0].list,panes[1].list,results})
        if (IsWindowVisible(list)) InvalidateRect(list,nullptr,FALSE);
}

void Window::updateCutClipboard() {
    KillTimer(hwnd,62);
    if (!clipboard(hwnd,Cut,remainingCut,pendingClipboard)) {
        SetTimer(hwnd,62,150,nullptr);
        return;
    }
    pendingClipboard=0;
    remainingCut.clear();
    syncCutPaths();
}

HGLOBAL selectionData(const vector<Path>& sources,bool text) {
    wstring paths;
    for (const auto& path:sources) {
        paths+=path.wstring();
        if (text) paths+=L"\r\n";
        if (!text) paths+=L'\0';
    }
    if (text) paths.resize(paths.size()-2);
    const size_t offset=text?0:sizeof(DROPFILES);
    const size_t size=(paths.size()+1)*sizeof(wchar_t);
    const auto memory=GlobalAlloc(GHND,offset+size);
    const auto block=static_cast<BYTE*>(GlobalLock(memory));
    if (!block) {
        GlobalFree(memory);
        return nullptr;
    }
    if (!text) {
        auto header=reinterpret_cast<DROPFILES*>(block);
        header->pFiles=sizeof(DROPFILES);
        header->fWide=TRUE;
    }
    memcpy(block+offset,paths.c_str(),size);
    GlobalUnlock(memory);
    return memory;
}

bool clipboard(HWND owner,Command action,const vector<Path>& sources,DWORD expected) {
    if (expected && GetClipboardSequenceNumber()!=expected) return true;
    if (expected && sources.empty()) {
        if (!OpenClipboard(owner)) return false;
        if (GetClipboardSequenceNumber()==expected) EmptyClipboard();
        CloseClipboard();
        return true;
    }
    const bool text=action==CopyPath;
    const auto memory=selectionData(sources,text);
    if (!memory) {
        showError(owner,tr(Text::ClipboardMemory));
        return false;
    }
    if (!OpenClipboard(owner)) {
        GlobalFree(memory);
        if (!expected) showError(owner,tr(Text::ClipboardBusy));
        return false;
    }
    if (expected && GetClipboardSequenceNumber()!=expected) {
        CloseClipboard();
        GlobalFree(memory);
        return true;
    }
    EmptyClipboard();
    const auto format=text?CF_UNICODETEXT:isRemote(sources.front())?remoteFormat():CF_HDROP;
    if (!SetClipboardData(format,memory)) {
        GlobalFree(memory);
        CloseClipboard();
        showError(owner,tr(Text::ClipboardError));
        return false;
    }
    if (!text) {
        auto effect=GlobalAlloc(GHND,sizeof(DWORD));
        auto value=static_cast<DWORD*>(GlobalLock(effect));
        if (value) {
            *value=action==Cut?DROPEFFECT_MOVE:DROPEFFECT_COPY;
            GlobalUnlock(effect);
        }
        if (!value || !SetClipboardData(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT),effect)) {
            GlobalFree(effect);
            EmptyClipboard();
            CloseClipboard();
            showError(owner,tr(Text::ClipboardError));
            return false;
        }
    }
    CloseClipboard();
    return true;
}

DWORD Window::tagVolume(const Path& path) const {
    const auto letter=PathGetDriveNumberW(path.c_str());
    if (letter<0) return 0;
    for (const auto& drive:drives) {
        if (drive.path.native().front()!=L'A'+letter) continue;
        if (drive.volume->ready && drive.volume->kind==DRIVE_REMOTE) return 0;
        return drive.serial();
    }
    return 0;
}

unsigned Window::tagMask(const Path& path) const {
    const auto item=tags.find(path);
    if (item==tags.end()) return 0;
    const auto volume=tagVolume(path);
    for (const auto& tag:item->second)
        if (!tag.replaced && (!tag.serial || tag.serial==volume)) return tag.mask;
    return 0;
}

void Window::tagChoices(Popup& popup,const vector<Path>& paths) const {
    unsigned common=(1u<<allTags)-1, present=0;
    for (const auto& path:paths) {
        const auto mask=tagMask(path);
        common&=mask;
        present|=mask;
    }
    for (int i=0;i<allTags;++i)
        popup.add(tagMenuBase+i,tr(tagNames[i]),L"",L"",common&(1u<<i));
    if (present) {
        popup.divider();
        popup.add(tagMenuBase+allTags,tr(Text::ClearTags),L"\uE711");
    }
}

void Window::tagMenu(POINT point,bool context) {
    const auto paths=toolSelection(false);
    if (paths.empty()) return;
    Popup popup;
    tagChoices(popup,paths);
    if (context) {
        popup.divider();
        popup.add(CopyTagged,tr(Text::CopyTo),L"\uE8C8");
        popup.add(MoveTagged,tr(Text::MoveTo),L"\uE8DE");
        popup.add(RenameTagged,tr(Text::Rename),L"\uE8AC",L"F2");
    }
    openMenu(std::move(popup),point,EditTags);
}

void Window::changeTags(int color,bool remove) {
    const auto paths=tool==Tool::Tags || tool==Tool::Space?toolSelection(false):pane().selected();
    if (paths.empty()) return;
    const unsigned bit=1u<<color;
    const bool clear=remove || std::ranges::all_of(paths,[&](const Path& path){return tagMask(path)&bit;});
    vector<FileTag> selected;
    selected.reserve(paths.size());
    for (const auto& path:paths) {
        FileTag record{0,tagVolume(path)};
        if (!clear && paths.size()<=32 && !PathIsNetworkPathW(path.c_str())) {
            DWORD serial{};
            Bytes id{};
            if (identity(path,serial,id)) record={0,serial,id};
        }
        selected.push_back(record);
    }
    saveSettings(L"tags",{},[&] {
        for (size_t i=0;i<paths.size();++i) {
            const auto& path=paths[i];
            auto record=selected[i];
            auto& records=tags[path];
            const auto it=std::ranges::find_if(records,[&](const FileTag& tag) {
                return !tag.serial || tag.serial==record.serial;
            });
            if (it!=records.end()) {
                if (!it->replaced && (!record.id || !it->id || record.id==it->id)) {
                    record.mask=it->mask;
                    if (!record.id) record.id=it->id;
                }
                records.erase(it);
            }
            record.mask=color==allTags?0u:clear?record.mask&~bit:record.mask|bit;
            if (record.mask) records.push_back(record);
            if (records.empty()) tags.erase(path);
        }
        return true;
    });
    scheduleTags();
    refreshTagSearch();
    if (tool==Tool::Tags) return beginReport(tab().path);
    if (tool==Tool::Space) {
        InvalidateRect(results,nullptr,FALSE);
        return;
    }
    for (auto& p:panes) InvalidateRect(p.list,nullptr,FALSE);
    if (infoPane) schedulePreview();
}

bool Window::pinUnavailable(const Path& path) const {
    const auto saved=pinIDs.find(path);
    if (saved==pinIDs.end()) return false;
    return saved->second.replaced || saved->second.serial!=tagVolume(path);
}

void Window::togglePin(Path path) {
    const auto found=pinAt(path);
    const bool add=found==pins.end();
    if (!add) pins.erase(found);
    if (add) pins.push_back(path);
    hits.clear();
    saveSettings(L"pins",path.native());
}

void Window::quickMenu(const Path& path,POINT point) {
    quickTarget=path;
    Popup popup;
    popup.add(Open,tr(Text::Open),L"\uE8E5");
    popup.add(NewTab,tr(Text::DriveTab),L"\uE8F9");
    popup.add(NewWindow,tr(Text::NewWindow),L"\uE8A7");
    popup.divider();
    popup.add(Pin,tr(pinAt(path)==pins.end()?Text::PinDrive:Text::UnpinDrive),L"\uE840");
    popup.add(EditQuickAccess,tr(Text::EditQuickAccess),L"\uE70F");
    popup.add(ShellMenu,tr(Text::ShellMenu),L"\uE712");
    openMenu(std::move(popup),point,QuickMenu);
}

void Window::menu(POINT point,bool context) {
    const auto addExport=[&](Popup& menu,bool selected) {
        auto& exports=menu.group(tr(Text::ExportRows),L"\uE74E");
        exports.add(ExportRows,tr(Text::ExportCurrent),L"\uE8FD");
        if (selected) exports.add(ExportPicked,tr(Text::ExportPicked),L"\uE73E");
    };
    const auto addPanes=[&](Popup& menu) {
        if (!dual) return;
        menu.add(SwapViews,tr(Text::SwapViews),L"\uE8AB");
        menu.add(PairNav,tr(Text::PairNav),L"\uE71B",L"",paired);
    };
    if (isRemote(tab().path)) {
        Popup menu;
        addPanes(menu);
        const auto count=ListView_GetSelectedCount(pane().list);
        if (count) {
            if (count==1 && pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->directory())
                menu.add(Open,tr(Text::Open),L"\uE8E5");
            menu.add(RemoteDownload,tr(Text::RemoteDownload),L"\uE896");
            if (dual) menu.add(CopyAcross,tr(Text::CopyAcross),L"\uE8C8",L"Ctrl+Shift+C");
            menu.add(Copy,tr(Text::Copy),L"\uE8C8",L"Ctrl+C");
            if (count==1) {
                const auto& option=*std::ranges::find(commands,Rename,&CommandOption::action);
                if (!context || !option.hidden) menu.add(Rename,tr(Text::Rename),L"\uE8AC",shortcutName(option.key).c_str());
            }
            menu.add(PermanentDelete,tr(Text::DeleteForever),L"\uE74D",L"Delete");
            menu.divider();
        }
        addExport(menu,count>0);
        menu.add(CompareOptions,tr(Text::CompareTitle),L"\uE713");
        menu.add(RemoteUpload,tr(Text::RemoteUpload),L"\uE898");
        menu.add(Paste,tr(Text::Paste),L"\uE77F",L"Ctrl+V");
        for (const auto& option:commands)
            if ((option.action==NewFile || option.action==NewFolder) && (!context || !option.hidden))
                menu.add(option.action,tr(option.label),L"\uE710",shortcutName(option.key).c_str());
        menu.add(Refresh,tr(Text::Refresh),L"\uE72C",L"F5");
        menu.add(600+int(Tool::Compare),tr(Text::Compare),L"\uE8AB");
        menu.add(RemoteConnections,tr(Text::RemoteConnections),L"\uE968");
        menu.add(Settings,tr(Text::Settings),L"\uE713",L"Ctrl+,");
        return openMenu(std::move(menu),point,More);
    }
    if (pane().snapshotOnly) {
        Popup menu;
        addPanes(menu);
        menu.add(Refresh,tr(Text::Refresh),L"\uE72C",L"F5");
        menu.add(Settings,tr(Text::Settings),L"\uE713",L"Ctrl+,");
        return openMenu(std::move(menu),point,More);
    }
    if (context && GetKeyState(VK_SHIFT)<0) return shellMenu(point,true);
    Popup popup;
    auto paths=context?pane().selected():vector<Path>{};
    const auto count=context?paths.size():ListView_GetSelectedCount(pane().list);
    const bool selected=count>0;
    if (selected && context) {
        popup.add(Open,tr(Text::Open),L"\uE8E5",L"Enter");
        if (count==1 && !pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->directory()) {
            auto& apps=popup.group(tr(Text::OpenWith),L"\uE8A7");
            apps.id=OpenWith;
            apps.add(ChooseApp,tr(Text::OtherApp),L"\uE8A7");
            apps.add(OpenWith,tr(Text::BrowseApps),L"\uE8B7");
        }
        popup.add(Preview,tr(Text::QuickPreview),L"\uE8A1",L"",preview);
        popup.add(Reveal,tr(Text::Reveal),L"\uE838");
        tagChoices(popup.group(tr(Text::Tags),L"\uE8EC"),paths);
        const auto& first=*pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)];
        if (!first.directory() && count==1) {
            auto& edit=popup.group(tr(Text::EditProperties),L"\uE70F");
            edit.add(EditTitle,tr(Text::DocTitle),L"");
            edit.add(EditAuthor,tr(Text::Author),L"");
            edit.add(EditRating,tr(Text::Rating),L"");
        }
        popup.add(ShareFiles,tr(Text::ShareFiles),L"\uE72D");
        if (!first.directory() || (count>1 && !pane().selected(true).empty()))
            popup.add(FileHashes,tr(Text::FileHashes),L"\uE950");
        if (first.directory() && count==1)
            popup.add(Pin,tr(pinAt(paths.front())==pins.end()?Text::PinDrive:Text::UnpinDrive),L"\uE840");
        if (first.directory() && !tab().searching() && sizeMode!=SizeMode::Off) {
            const bool known=folderSizes.get(first.path(),hidden).measured!=0;
            popup.add(MeasureFolder,tr(known?Text::Recalculate:Text::Calculate),L"\uEB05");
        }
        popup.add(CompressZip,tr(Text::Compress),L"\uE7B8");
    }
    if (context) {
        const bool cloud=selected && (pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->attributes&
            (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_PINNED|FILE_ATTRIBUTE_UNPINNED));
        popup.add(ShellMenu,tr(cloud?Text::CloudMenu:Text::ShellMenu),L"\uE712",L"Shift+F10");
        popup.divider();
    }
    if (selected && context) {
        popup.add(Cut,tr(Text::Cut),L"\uE8C6",L"Ctrl+X");
        popup.add(Copy,tr(Text::Copy),L"\uE8C8",L"Ctrl+C");
    }
    if (context) {
        popup.add(Paste,tr(Text::Paste),L"\uE77F",L"Ctrl+V");
        const bool pathsAvailable=IsClipboardFormatAvailable(CF_HDROP);
        popup.rows.back().disabled=!pathsAvailable && !IsClipboardFormatAvailable(CF_BITMAP) &&
                                  !IsClipboardFormatAvailable(CF_UNICODETEXT) && !IsClipboardFormatAvailable(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW)) &&
                                  !IsClipboardFormatAvailable(RegisterClipboardFormatW(CFSTR_SHELLIDLIST)) && !IsClipboardFormatAvailable(remoteFormat());
        popup.add(PasteLink,tr(Text::PasteLink),L"");
        popup.rows.back().disabled=!pathsAvailable;
    }
    if (selected) {
        popup.add(CopyPath,tr(Text::CopyPath),L"\uE71B",dual?L"":L"Ctrl+Shift+C");
        if (dual && !panes[1-active].snapshotOnly) {
            popup.add(CopyAcross,tr(Text::CopyAcross),L"\uE8C8",L"Ctrl+Shift+C");
            popup.add(MoveAcross,tr(Text::MoveAcross),L"\uE8DE",L"Ctrl+Shift+M");
        }
        if (context) {
            popup.add(Rename,tr(Text::Rename),L"\uE8AC");
            popup.add(Recycle,tr(Text::Recycle),L"\uE74D",L"Delete");
        }
        popup.add(FileTimes,tr(Text::TimeAttrs),L"\uE81C");
        if (count==1) {
            auto& links=popup.group(tr(Text::LinkGroup),L"\uE71B");
            links.add(SymbolicLink,tr(Text::SymLink),L"");
            const bool folder=pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->directory();
            links.add(folder?Junction:HardLink,tr(folder?Text::JunctionFolder:Text::HardLinkFile),L"");
        }
        popup.add(Properties,tr(Text::Properties),L"\uE946");
        popup.divider();
    }
    auto& create=selected && context?popup.group(tr(Text::New),L"\uE710"):popup;
    create.add(NewFolder,tr(Text::NewFolder),L"\uE8F4");
    create.add(NewFile,tr(Text::NewFile),L"\uE7C3");
    create.add(Templates,tr(Text::Templates),L"\uE8A5");
    const bool canReplay=!historyBusy();
    if (canReplay && !undo.empty()) popup.add(Undo,tr(Text::Undo),L"\uE7A7",L"Ctrl+Z");
    if (canReplay && !redo.empty()) popup.add(Redo,tr(Text::Redo),L"\uE7A6",L"Ctrl+Y");
    if (!selected || !context) {
        auto& terminal=popup.group(tr(Text::OpenTerminal),L"\uE756");
        terminal.add(TerminalCmd,L"CMD",L"\uE756");
        terminal.add(TerminalPS,L"PowerShell",L"\uE756");
        const auto alias=knownFolder(FOLDERID_LocalAppData)/L"Microsoft\\WindowsApps\\wt.exe";
        if (PathFileExistsW(alias.c_str())) terminal.add(TerminalWT,L"Windows Terminal",L"\uE756");
    }
    popup.add(Refresh,tr(Text::Refresh),L"\uE72C",L"F5");
    auto& find=selected && context?popup.group(tr(Text::Search),L"\uE721"):popup;
    find.add(ListOnly,tr(Text::ListOnly),L"\uE71C",L"Ctrl+F");
    find.add(Search,tr(Text::FindRecursive),L"\uE8B7");
    find.add(Fast,tr(Text::QuickSearch),L"\uE721",L"",tab().fast);
    if (tab().fast) find.add(Scope,tr(Text::SearchScope),L"\uE71C");
    if (tab().canSaveSearch()) find.add(SaveSearch,tr(Text::SaveSearch),L"\uE74E");
    if (!searches.empty()) {
        auto& saved=find.group(tr(Text::SavedSearches),L"\uE721");
        for (size_t i=0;i<searches.size();++i)
            saved.add(savedSearchBase+UINT(i)*2,searches[i].first,L"\uE721");
        saved.divider();
        auto& remove=saved.group(tr(Text::RemoveSearch),L"\uE74D");
        for (size_t i=0;i<searches.size();++i)
            remove.add(savedSearchBase+UINT(i)*2+1,searches[i].first,L"\uE74D");
    }
    popup.divider();
    popup.add(NewWindow,tr(Text::NewWindow),L"\uE78B",L"Ctrl+N");
    auto& view=popup.group(tr(Text::View),L"\uE890");
    constexpr Text layouts[]{Text::DetailsView,Text::ViewSmall,Text::ViewMedium,Text::ViewLarge,
                             Text::ViewExtra,Text::ViewList,Text::ViewTiles,Text::ViewContent};
    constexpr int shortcuts[]{6,4,3,2,1,5,7,8};
    for (int i=0;i<int(std::size(layouts));++i)
        view.add(Details+i,tr(layouts[i]),i?L"\uECA5":L"\uE9D5",(L"Ctrl+Shift+"+to_wstring(shortcuts[i])).c_str(),tab().grid==i);
    view.divider();
    auto& sort=view.group(tr(Text::OrderItems),L"\uE8CB");
    constexpr Text names[]{Text::Name,Text::DateModified,Text::Type,Text::Size};
    for (int i=0;i<4;++i) sort.add(SortName+i,tr(names[i]),tab().descending?L"\uE74B":L"\uE74A",L"",tab().sort==i);
    auto& columns=view.group(tr(Text::ChooseColumns),L"\uE8FD");
    for (int i=0;i<3;++i) columns.add(ShowDate+i,tr(names[i+1]),L"",L"",bool(tab().columns&(1<<i)));
    for (int i=0;i<int(std::size(extraHeaders));++i)
        columns.add(ShowCreated+i,tr(extraHeaders[i]),L"",L"",bool(tab().columns&(8<<i)));
    if (!tab().searching()) columns.add(ShowPath,tr(Text::ParentFolder),L"",L"",bool(tab().columns&pathColumnBit));
    {
        auto& group=view.group(tr(Text::GroupBy),L"\uE8FD");
        group.add(GroupNone,tr(Text::NoGrouping),L"",L"",!pane().grouped());
        constexpr Command actions[]{GroupName,GroupDates,GroupType,GroupSize};
        for (int i=0;i<4;++i) group.add(actions[i],tr(names[i]),L"",L"",pane().grouped() && tab().group==i+1);
        if (tab().searching()) group.add(GroupParent,tr(Text::ParentFolder),L"",L"",tab().group==5);
    }
    if (!tab().searching()) {
        auto& preset=view.group(tr(Text::FolderTemplate),L"\uE8B7");
        preset.add(ViewGeneral,tr(Text::GeneralItems),L"\uE8B7");
        preset.add(ViewPictures,tr(Text::Pictures),L"\uEB9F");
        preset.add(ViewMusic,tr(Text::Music),L"\uE8D6");
        preset.add(ViewVideos,tr(Text::Videos),L"\uE8B2");
    }
    view.add(CheckItems,tr(Text::CheckItems),L"\uE73A",L"",checkItems);
    view.add(InvertSelection,tr(Text::Invert),L"\uE8B3");
    view.add(SelectNone,tr(Text::SelectNone),L"\uE711");
    view.add(InfoPane,tr(Text::InfoPane),L"\uE946",L"",preview && infoPane);
    view.divider();
    view.add(Hidden,tr(Text::ShowHidden),L"\uE7B3",L"",hidden&HiddenFiles);
    view.add(ShowProtected,tr(Text::ShowProtected),L"\uE7B3",L"",hidden&ProtectedFiles);
    view.add(FullScreen,tr(Text::FullScreen),L"\uE740",L"F11",fullscreen);
    view.add(Extensions,tr(Text::ShowExtensions),L"\uE8A5",L"",extensions);
    view.add(Compact,tr(Text::Compact),L"\uE8FD",L"",compact);
    view.add(FlatFiles,tr(Text::FlatFiles),L"\uE8B7",L"",tab().recursive && tab().query.flat);
    auto& tools=popup.group(tr(Text::Tools),L"\uE90F");
    addPanes(tools);
    tools.add(CompareOptions,tr(Text::CompareTitle),L"\uE713");
    addExport(tools,selected);
    tools.add(RemoteConnections,tr(Text::RemoteConnections),L"\uE968");
    tools.add(600+int(Tool::Computer),tr(Text::Computer),L"\uE7F4");
    tools.add(600+int(Tool::Compare),tr(Text::Compare),L"\uE8AB");
    tools.add(600+int(Tool::Space),tr(Text::Space),L"\uEB05");
    tools.add(PortableDevices,tr(Text::Portable),L"\uE8EA");
    tools.add(NetworkPage,tr(Text::BrowseNetwork),L"\uE968");
    tools.add(NetworkPlaces,tr(Text::NetworkPlaces),L"\uE840");
    tools.add(MapDrive,tr(Text::MapDrive),L"\uE8CE");
    tools.add(RecyclePage,tr(Text::Bin),L"\uE74D");
    auto& work=spaces.empty()?popup:popup.group(tr(Text::Workspaces),L"\uE8B7");
    work.add(SaveSpace,tr(Text::SaveWorkspaceMenu),L"\uE74E");
    if (!spaces.empty()) {
        auto& load=work.group(tr(Text::OpenWorkspace),L"\uE8E5");
        for (size_t i=0;i<spaces.size();++i)
            load.add(UINT(1000+i),spaces[i].name,L"\uE8B7",i<9?(L"Ctrl+Alt+"+to_wstring(i+1)).c_str():L"");
        auto& remove=work.group(tr(Text::RemoveWorkspace),L"\uE74D");
        for (size_t i=0;i<spaces.size();++i)
            remove.add(UINT(10000+i),spaces[i].name,L"\uE74D");
    }
    popup.add(Settings,tr(Text::Settings),L"\uE713",L"Ctrl+,");
    const auto customize=[&](auto& self,Popup& menu)->void {
        bool divider=true;
        for (auto row=menu.rows.begin();row!=menu.rows.end();) {
            const auto option=std::ranges::find(commands,Command(row->id),&CommandOption::action);
            const bool hiddenItem=context && option!=commands.end() && option->hidden;
            if (hiddenItem || (divider && row->title.empty())) {
                row=menu.rows.erase(row);
                continue;
            }
            if (option!=commands.end()) row->shortcut=shortcutName(option->key);
            if (row->id==Preview && row->shortcut.empty()) row->shortcut=L"Space";
            if (!row->rows.empty()) self(self,*row);
            divider=row->title.empty();
            ++row;
        }
        if (!menu.rows.empty() && menu.rows.back().title.empty()) menu.rows.pop_back();
    };
    customize(customize,popup);
    openMenu(std::move(popup),point,More,std::move(paths));
}

void Window::chooseMenu(Command source,int result,POINT point) {
    if (source==TextOptions) return previewAction(TextOptions,result);
    if (source==RemoteConnections) return connections(result);
    if (source==SyncFolders) return toolCommand(SyncFolders,result);
    if (source==QueueMenu) {
        if (result==speedBase-1) {
            notifyTransfers=!notifyTransfers;
            return saveSettings(L"notifyTransfers");
        }
        if (result>=speedBase) {
            transferLimit=speedOptions[result-speedBase]*1024*1024;
            runNext();
            return;
        }
        if (result==1) {
            ListView_DeleteAllItems(log);
            history.clear();
        }
        if (result==2) command(CancelPending);
        if (result>=3 && jobs.size()>1) {
            const bool running=result>=runningBase;
            if (running) result-=runningBase;
            const auto it=std::find_if(jobs.begin()+1,jobs.end(),[&](const Job& job) {
                return job.number==unsigned(result/3);
            });
            if (it==jobs.end() || running!=it->started) return;
            if (it->started) {
                auto& task=*it->progress;
                if (result%3==2) task.cancelled=true;
                task.paused=!task.cancelled && !task.paused;
                task.paused.notify_all();
                InvalidateRect(hwnd,nullptr,FALSE);
                return;
            }
            if (result%3==0) std::rotate(jobs.begin()+1,it,it+1);
            if (result%3==1) std::rotate(it,it+1,jobs.end());
            if (result%3==2) jobs.erase(it);
            runNext();
        }
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    if (source==History) {
        if (result==200) return saveSettings(L"addresses");
        if (result>200) return addressInput(addresses[result-201].native());
        return command(result>100?Forward:Back,result%100);
    }
    if (source==NetworkPlaces) {
        if (result==50001) return connections();
        if (result==50000) {
            const auto control=knownFolder(FOLDERID_System)/L"control.exe";
            if (INT_PTR(ShellExecuteW(hwnd,L"open",control.c_str(),L"/name Microsoft.CredentialManager",nullptr,SW_SHOWNORMAL))<=32)
                showError(hwnd,errorText(GetLastError()));
            return;
        }
        if (result==1) {
            const auto value=prompt(hwnd,tr(Text::ServerPath),L"\\\\");
            if (value.empty()) return;
            const auto path=absolutePath(value,{});
            if (!PathIsUNCW(path.c_str()) || path.root_name().native().size()<=2 ||
                path.native().find_first_of(L":*?\"<>|")!=wstring::npos)
                return showError(hwnd,tr(Text::ServerPath));
            if (pinAt(path)!=pins.end()) return;
            pins.push_back(path);
            return saveSettings(L"pins",path.native());
        }
        const auto& path=crumbChoices[result/2-1];
        if (result%2==0) return navigate(path);
        std::erase(pins,path);
        return saveSettings(L"pins",path.native());
    }
    if (source==QuickMenu) {
        if (result==Pin) return togglePin(quickTarget);
        if (result!=EditQuickAccess && pinUnavailable(quickTarget)) return showError(hwnd,tr(Text::OfflineVolume));
        if (result==NewTab) return openTab(quickTarget);
        if (result==NewWindow) {launch(quickTarget);return;}
        if (result==Open) return openLocation(quickTarget);
        if (result==ShellMenu) return sidebarMenu(quickTarget,point,false);
        return editQuickAccess();
    }
    if (source==TabActions) return tabAction(result);
    if (source==ColumnFilter) return setFilter(result);
    if (source==DriveMenu) return driveCommand(Command(result));
    if (source==Templates) {
        createItem(Templates,result-1);
        templates.clear();
        return;
    }
    if (source==DropMenu) return queue({Command(result),std::move(dropSources),dropPath});
    if (result==Templates && source==More) return templateMenu(point);
    if (source==CrumbMenu) return navigate(crumbChoices[result-1]);
    if (source==TabMenu) return selectTab(result-1);
    if (source==Scope) {
        if (result==200) return command(Reindex);
        if (result==201) return command(SearchHelp);
        if (result==202) return navigate(tab().path);
        return command(Fast,result-1);
    }
    if (result>=int(tagMenuBase) && result<=int(tagMenuBase)+allTags)
        return changeTags(result-tagMenuBase);
    if (result==ShellMenu) return shellMenu(point,false);
    if (result>=savedSearchBase) return workspace(result%2?RemoveSearch:LoadSearch,(result-savedSearchBase)/2);
    if (result>=10000) return workspace(RemoveSpace,result-10000);
    if (result>=1000) return workspace(LoadSpace,result-1000);
    if (result>=601 && result<=600+int(Tool::Computer)) return showTool(Tool(result-600));
    if (result==Fast) return command(Fast,-1);
    command(Command(result));
}

void Window::scopeMenu() {
    Popup popup;
    popup.add(1,tr(Text::CurrentTree),L"\uE8B7",L"",tab().scope==0);
    popup.add(2,tr(Text::LocalDrives),L"\uE7F4",L"Ctrl+Shift+K",tab().scope==1);
    for (const auto& drive:drives) {
        if (drive.volume->ready && drive.volume->locked) continue;
        const auto type=drive.kind();
        if (type!=DRIVE_FIXED && type!=DRIVE_REMOVABLE) continue;
        const auto id=drive.path.native().front();
        popup.add(id+1,drive.title(),L"\uEDA2",L"",tab().scope==id);
    }
    popup.divider();
    popup.add(200,tr(Text::Rebuild),L"\uE72C",L"F5");
    popup.add(201,tr(Text::Syntax),L"\uE897");
    popup.add(202,tr(Text::ExitSearch),L"\uE711",L"Esc");
    POINT point{pane().area.left+px(10),pane().filterBox.bottom};
    ClientToScreen(hwnd,&point);
    openMenu(std::move(popup),point,Scope);
}

void Window::paste(const Path& destination,bool link) {
    const auto format=!link && IsClipboardFormatAvailable(remoteFormat())?remoteFormat():CF_HDROP;
    if (!link && !IsClipboardFormatAvailable(format)) return virtualPaste(destination);
    if (!OpenClipboard(hwnd)) return showError(hwnd,tr(Text::ClipboardBusy));
    auto files=static_cast<HDROP>(GetClipboardData(format));
    const bool move=clipboardMove();
    const auto sources=files?droppedPaths(files):vector<Path>{};
    const auto sequence=GetClipboardSequenceNumber();
    CloseClipboard();
    if (sources.empty() && !link) return virtualPaste(destination);
    if (sources.empty()) return showError(hwnd,tr(Text::NothingToPaste));
    if (link) return queue({Shortcut,sources,destination});
    if (move && std::ranges::all_of(sources,[&](const Path& path) {
        return !_wcsicmp(path.parent_path().c_str(),destination.c_str());
    })) {
        pendingClipboard=sequence;
        remainingCut.clear();
        return updateCutClipboard();
    }
    if (move && std::ranges::any_of(jobs,[&](const Job& job){return job.clipboardSequence==sequence;})) return;
    queue({move?Cut:Copy,sources,destination,move?sequence:0});
}

void Window::command(Command action,int index) {
    if (action>=FitImage && action<=NumberPreview) return previewAction(action,index);
    if (action==CompareOptions) return compareOptions();
    if (action==RemoteConnections) return connections();
    if (tool==Tool::Browse && pane().snapshotOnly && (action==Paste || action==PasteLink ||
        action==NewMenu || action==NewFolder || action==NewFile || action==Templates || action==ShellMenu)) return;
    if (tool==Tool::Browse && dual && panes[1-active].snapshotOnly && (action==CopyAcross || action==MoveAcross)) return;
    if (tool==Tool::Browse && isRemote(tab().path) && remoteCommand(action)) return;
    if (action==Back || action==Forward || action==CloseTab || action==LoadSpace) networkRequest.reset();
    if (action==ListOnly) {
        if (tab().searching()) navigate(tab().path);
        SetFocus(pane().filter);
        SendMessageW(pane().filter,EM_SETSEL,0,-1);
        return;
    }
    if (action==NetworkPlaces) return networkPlaces();
    if (action==RetryTask) return retryTask();
    if (action==QueueMenu) {
        Popup menu;
        auto& speed=menu.group(tr(Text::RateLimit),L"\uE945");
        for (int i=0;i<int(std::size(speedOptions));++i) {
            const auto value=speedOptions[i];
            const wstring title=value?to_wstring(value)+L" MiB/s":tr(Text::NoLimit);
            speed.add(speedBase+i,title,L"",L"",transferLimit==value*1024*1024);
        }
        menu.add(speedBase-1,tr(Text::NotifyDone),L"\uEA8F",L"",notifyTransfers);
        menu.divider();
        for (size_t i=1;i<jobs.size();++i) {
            const auto& job=jobs[i];
            const auto label=job.sources.front().filename().native()+
                (job.sources.size()>1?L"  +"+to_wstring(job.sources.size()-1):L"")+
                (job.target.empty()?L"":L"  →  "+job.target.native());
            const bool paused=job.progress->paused;
            auto& row=menu.group(label.c_str(),!job.started?L"\uE8FD":paused?L"\uE769":L"\uE768");
            if (job.started) {
                row.add(runningBase+job.number*3,tr(paused?Text::ResumeJob:Text::PauseJob),paused?L"\uE768":L"\uE769");
                row.add(runningBase+job.number*3+2,tr(Text::Cancel),L"\uE711");
                continue;
            }
            const auto waiting=[](const Job& other){return !other.started;};
            if (std::any_of(jobs.begin()+1,jobs.begin()+i,waiting)) row.add(job.number*3,tr(Text::RunNext),L"");
            if (std::any_of(jobs.begin()+i+1,jobs.end(),waiting)) row.add(job.number*3+1,tr(Text::RunLater),L"");
            row.add(job.number*3+2,tr(Text::Cancel),L"");
        }
        if (jobs.size()>1 && std::any_of(jobs.begin()+1,jobs.end(),[](const Job& job){return !job.started;})) {
            menu.divider();
            menu.add(2,tr(Text::CancelQueue),L"");
        }
        menu.add(1,tr(Text::ClearTasks),L"");
        menu.rows.back().disabled=history.empty();
        POINT point;
        GetCursorPos(&point);
        return openMenu(std::move(menu),point,QueueMenu);
    }
    if (action>=ViewGeneral && action<=ViewVideos) return changeView(action);
    if (action==History) {
        Popup popup;
        if (!addresses.empty()) {
            auto& paths=popup.group(tr(Text::AddressHistory),L"\uE81C");
            for (int i=0;i<int(addresses.size());++i) paths.add(201+i,addresses[i].native(),L"\uE8B7");
            paths.divider();
            paths.add(200,tr(Text::ClearAddresses),L"\uE74D");
            popup.divider();
        }
        const auto add=[&](UINT id,const Location& loc,LPCWSTR icon) {
            auto title=loc.path.native();
            if (loc.searching()) {
                const auto& query=loc.query.name.empty()?loc.query.content:loc.query.name;
                title=(loc.fast?loc.expression:query)+L"  ·  "+title;
            }
            popup.add(id,title,icon,L"",id==0);
            popup.rows.back().disabled=!id || bool(loc.offline);
        };
        add(0,tab(),L"\uE8B7");
        for (size_t i=0;i<std::max(tab().previous.size(),tab().next.size());++i) {
            if (i<tab().previous.size()) add(UINT(i+1),tab().previous.rbegin()[i],L"\uE72B");
            if (i<tab().next.size()) add(UINT(i+101),tab().next.rbegin()[i],L"\uE72A");
        }
        POINT pt{pane().area.left+px(32),pane().addressBox.bottom};
        ClientToScreen(hwnd,&pt);
        return openMenu(std::move(popup),pt,History);
    }
    if (action==MapDrive) {
        const auto code=WNetConnectionDialog(hwnd,RESOURCETYPE_DISK);
        if (code==NO_ERROR) refreshDrives();
        if (code!=NO_ERROR && code!=DWORD(-1) && code!=ERROR_CANCELLED) showError(hwnd,errorText(code));
        return;
    }
    if (action>=TerminalCmd && action<=TerminalWT) return terminal(action);
    if (action==FullScreen) {
        constexpr UINT flags=SWP_FRAMECHANGED|SWP_NOZORDER|SWP_NOACTIVATE;
        if (fullscreen) {
            fullscreen=false;
            SetWindowLongPtrW(hwnd,GWL_STYLE,GetWindowLongPtrW(hwnd,GWL_STYLE)|WS_OVERLAPPEDWINDOW);
            SetWindowPlacement(hwnd,&placement);
            SetWindowPos(hwnd,nullptr,0,0,0,0,flags|SWP_NOMOVE|SWP_NOSIZE);
            clipFrame(hwnd,hwnd);
            return;
        }
        MONITORINFO screen{sizeof(screen)};
        GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&screen);
        GetWindowPlacement(hwnd,&placement);
        if (IsZoomed(hwnd)) ShowWindow(hwnd,SW_RESTORE);
        fullscreen=true;
        SetWindowLongPtrW(hwnd,GWL_STYLE,GetWindowLongPtrW(hwnd,GWL_STYLE)&~LONG_PTR(WS_OVERLAPPEDWINDOW));
        SetWindowRgn(hwnd,nullptr,TRUE);
        const auto area=screen.rcMonitor;
        SetWindowPos(hwnd,nullptr,area.left,area.top,area.right-area.left,area.bottom-area.top,flags);
        return;
    }
    if (action==NewMenu) {
        POINT point;
        GetCursorPos(&point);
        Popup popup;
        for (const auto& option:commands) {
            if (option.action==NewFolder || option.action==NewFile)
                popup.add(option.action,tr(option.label),option.action==NewFolder?L"\uE8B7":L"\uE7C3",shortcutName(option.key).c_str());
        }
        if (!isRemote(tab().path)) popup.add(Templates,tr(Text::Templates),L"\uE8A5");
        return openMenu(std::move(popup),point,More);
    }
    if (action==PortableDevices || action==NetworkPage) return openShell({},action);
    if (action==UsePane) return shellCommand(action);
    if (action==RecyclePage) return openShell();
    if (action>=ShellBack && action<=ShellRefresh) return shellCommand(action);
    if (action==TreeOpen) return navigate(tree[index].path);
    const bool knownFolder=action==Place && index>0 && size_t(index)<places.size();
    if (tool==Tool::Computer && (action==DriveOpen || knownFolder)) {
        if (!computerExpanded || (foldIndex==-1 && !opening)) toggleBranch(-1);
    }
    if (action==DriveOpen) {
        const auto& drive=drives[index];
        if (drive.volume->ready && drive.volume->locked) {
            driveTarget=drive.path;
            return driveCommand(UnlockDrive);
        }
        return navigate(drive.path);
    }
    if (action==Place) {
        const size_t id=index;
        const auto path=id<places.size()?places[id].path:pins[id-places.size()];
        if (id>=places.size() && pinUnavailable(path)) return showError(hwnd,tr(Text::OfflineVolume));
        return navigate(path);
    }
    if (action==TreeToggle) return toggleBranch(index);
    if (action==ToggleTags) {
        tagsExpanded=!tagsExpanded;
        hits.clear();
        previousHover=hover=-1;
        InvalidateRect(hwnd,&sidebar,FALSE);
        return;
    }
    if (action==RefreshDrives) return refreshDrives(true);
    if (action==EditQuickAccess) return editQuickAccess();
    if (action==MoreResults) {
        auto& searchPane=pane();
        if (searchPane.loading || !searchPane.limited) return;
        auto& current=searchPane.current();
        current.resultLimit+=searchPage;
        if (current.fast) searchPane.scan->requestedLimit=current.resultLimit;
        InvalidateRect(hwnd,nullptr,FALSE);
        if (!searchPane.nextPage.empty()) return searchPane.appendPage();
        if (!searchPane.remainder && (!current.fast || searchPane.scan->textQuery)) return refresh(active);
        searchPane.loading=true;
        if (!searchPane.remainder)
            return searchPane.engine->submit(&searchPane,hwnd,active,
                {searchPane.scan,current.expression,current.sort,current.descending,hidden},false);
        std::thread([window=hwnd,side=active,scan=searchPane.scan,rest=searchPane.remainder,
                     column=current.sort,descending=current.descending] {
            rest->order.reserve(rest->items.size());
            for (const auto& item:rest->items) rest->order.push_back(&item);
            if (!sortRows(rest->order,column,descending,scan->cancelled,false,&rest->media)) return;
            Batch ready;
            ready.remainder=rest;
            scan->send(window,side,std::move(ready));
        }).detach();
        return;
    }
    if (action==Settings) return settings();
    if (action==Hidden || action==ShowProtected) {
        hidden^=action==Hidden?HiddenFiles:ProtectedFiles;
        resetTree();
        saveSettings(action==Hidden?L"hidden":L"showProtected");
        if (tool==Tool::Browse)
            for (int i=0;i<=int(dual);++i) refresh(i);
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    if (action==Extensions) {
        extensions=!extensions;
        saveSettings(L"extensions");
        for (auto& side:panes) InvalidateRect(side.list,nullptr,TRUE);
        return;
    }
    if ((action>=Details && action<=GroupDates) || (action>=SortName && action<=ShowSize)) return changeView(action);
    if (action==Compact) {
        compact=!compact;
        setFonts();
        layout();
        saveSettings(L"compact");
        return;
    }
    if (action==GroupParent || (action>=GroupNone && action<=ShowPath)) return changeView(action);
    if (action==CheckItems) {
        checkItems=!checkItems;
        saveSettings(L"checkItems");
        for (auto& side:panes) InvalidateRect(side.list,nullptr,TRUE);
        return;
    }
    if (action==SelectNone || action==InvertSelection) {
        auto& side=pane();
        if (side.snapshotOnly) return;
        side.rebuilding=true;
        SendMessageW(side.list,WM_SETREDRAW,FALSE,0);
        if (action==SelectNone) ListView_SetItemState(side.list,-1,0,LVIS_SELECTED);
        if (action==InvertSelection) {
            for (int i=0;i<int(side.visible.size());++i) {
                if (!side.visible[i]->folder) continue;
                const auto state=ListView_GetItemState(side.list,i,LVIS_SELECTED);
                ListView_SetItemState(side.list,i,state^LVIS_SELECTED,LVIS_SELECTED);
            }
        }
        side.rebuilding=false;
        side.countSelection(true);
        SendMessageW(side.list,WM_SETREDRAW,TRUE,0);
        schedulePreview();
        RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        return;
    }
    if (action==InfoPane) {
        if (preview && infoPane) return command(Preview);
        infoPane=true;
        if (!preview) return command(Preview);
        schedulePreview();
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    if (action==PasteLink) return paste(tab().path,true);
    if ((action>=ShowTool && action<=ToggleTags) || action==SyncFolders) return toolCommand(action,index);
    if (action==PermanentDelete && tool==Tool::Browse) {
        auto paths=pane().selected();
        if (paths.empty() || transfer) return;
        const auto message=tr(Text::DeleteForeverPrompt)+to_wstring(paths.size())+L"\n\n"+paths.front().native();
        if (MessageBoxW(hwnd,message.c_str(),tr(Text::DeleteForever),
                        MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)==IDYES)
            queue({PermanentDelete,std::move(paths),{}});
        return;
    }
    if ((action==CopyPath || action==Recycle) && (tool==Tool::Space || tool==Tool::Browse)) {
        const auto paths=tool==Tool::Space?toolSelection():pane().selected();
        if (paths.empty()) return;
        if (action==CopyPath) {
            clipboard(hwnd,action,paths);
            return;
        }
        if (tool==Tool::Space) {
            const auto question=tr(Text::RecyclePrompt)+to_wstring(paths.size())+tr(Text::RecycleSuffix);
            if (MessageBoxW(hwnd,question.c_str(),tr(Text::Recycle),MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) return;
            showTool(Tool::Browse);
        }
        queue({Recycle,paths,{}});
        return;
    }
    if (tool!=Tool::Browse) showTool(Tool::Browse);
    auto& p=pane();
    auto& t=tab();
    switch (action) {
    case ExportRows: case ExportPicked: return exportRows(action==ExportPicked);
    case FileTimes: return fileTimes();
    case HardLink: case SymbolicLink: case Junction: return createLink(action);
    case NewWindow: launch(t.path); return;
    case NewTab:
        if (newTabPath==L"computer:") {
            openTab(places.front().path);
            return showTool(Tool::Computer);
        }
        return openTab(newTabPath.empty()?t.path:newTabPath);
    case SwapViews: return swapPanes();
    case PairNav:
        paired=!paired;
        for (int i=0;i<2;++i) {
            pairRoot[i]=panes[i].current().path;
            following[i].clear();
        }
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    case FlatFiles:
        if (t.recursive && t.query.flat) return navigate(t.path);
        p.checkpoint();
        t.fast=false;
        t.recursive=true;
        t.query={};
        t.query.flat=true;
        t.expression.clear();
        t.filter.clear();
        t.filters.clear();
        t.selection.clear();
        t.top.clear();
        t.resultLimit=searchPage;
        t.group=0;
        p.width=0;
        return start(active);
    case TabMenu: {
        Popup popup;
        for (size_t i=0;i<p.tabs.size();++i)
            popup.add(UINT(i+1),p.tabs[i].path.native(),L"\uE8B7",L"",i==size_t(p.index));
        POINT pt;
        GetCursorPos(&pt);
        openMenu(std::move(popup),pt,TabMenu);
        return;
    }
    case CloseTab:
        paired=false;
        if (index>=int(p.tabs.size()) || p.tabs[index].pinned) return;
        if (p.tabs.size()==1) {
            if (!dual) {SendMessageW(hwnd,WM_CLOSE,0,0);return;}
            if (active==0) {
                panes[1].remember();
                panes[0].stop();
                panes[0].tabs=panes[1].tabs;
                panes[0].index=panes[1].index;
                start(0);
            }
            toggleDual();
            auto& right=panes[1];
            right.tabs.clear();
            right.tabs.emplace_back(places.front().path);
            right.index=0;
            right.width=0;
            return;
        }
        if (index==p.index) p.remember();
        closingName=p.tabs[index].path.filename().wstring();
        closingTab=true;
        tabChange=index;
        tabSide=active;
        tabMotion={};
        play(tabSizeMotion,185);
        p.closed.push_back(std::move(p.tabs[index]));
        if (p.closed.size()>12) p.closed.erase(p.closed.begin());
        p.tabs.erase(p.tabs.begin()+index);
        if (index<p.index) {
            --p.index;
            break;
        }
        if (index==p.index) {
            p.entering=true;
            p.returning=index>=int(p.tabs.size());
            p.index=std::min(p.index,int(p.tabs.size())-1);
            p.width=0;
            start(active);
        }
        break;
    case SwitchTab: if (index<int(p.tabs.size())) selectTab(index); return;
    case Pin: return togglePin(t.path);
    case ClearCriterion: {
        if (index>=10) {
            filterColumn=index-10;
            return setFilter(1);
        }
        p.checkpoint();
        auto& query=t.query;
        if (index==1) query.name.clear();
        if (index==2) query.extensions.clear();
        if (index==3) query.minimum=0;
        if (index==4) query.maximum=0;
        if (index==5) query.days=0;
        if (index==6) query.content.clear();
        if (query.name.empty() && query.extensions.empty() && !query.minimum && !query.maximum &&
            !query.days && query.content.empty()) t.recursive=false;
        t.top.clear();
        t.selection.clear();
        t.resultLimit=searchPage;
        return start(active);
    }
    case EditColumnFilter: {
        POINT point;
        GetCursorPos(&point);
        return filterMenu(active,index,point);
    }
    case SaveSearch:
    case SaveSpace:
    case LoadSpace: workspace(action,index);return;
    case Back:
    case Forward: {
        auto& steps=action==Back?t.previous:t.next;
        if (steps.empty()) {
            if (action==Back && t.searching()) navigate(t.path);
            return;
        }
        size_t count=std::max(1,index);
        while (count<=steps.size() && steps[steps.size()-count].offline) ++count;
        if (count>steps.size()) return showError(hwnd,tr(Text::OfflineVolume));
        p.remember();
        t.suspended.reset();
        auto& reverse=action==Back?t.next:t.previous;
        for (size_t i=0;i<count;++i) {
            reverse.push_back(std::move(static_cast<Location&>(t)));
            static_cast<Location&>(t)=std::move(steps.back());
            steps.pop_back();
        }
        p.width=0;
        p.entering=true;
        p.returning=action==Back;
        if (paired) followPane();
        pathSide=active;
        play(pathMotion,235);
        start(active);
        focus(active);
        return;
    }
    case Up:
        if (PathIsUNCServerShareW(t.path.c_str())) return openLocation(t.path.root_name());
        if (!t.path.has_relative_path()) return showTool(Tool::Computer);
        return navigate(t.path.parent_path(),false,t.path);
    case Fast: {
        t.suspended.reset();
        if (t.fast && index==-1) return navigate(t.path);
        if (!t.fast) {
            p.checkpoint();
            t.filters.clear();
            if (!t.recursive) {
                t.group=0;
                t.collapsed.clear();
            }
            if (t.sort>=5) t.sort=0;
            t.expression=t.filter;
        }
        t.filter.clear();
        t.fast=true;
        t.resultLimit=searchPage;
        t.recursive=false;
        t.scope=std::max(0,index);
        t.selection.clear();
        t.top.clear();
        p.stop();
        start(active);
        SetFocus(p.filter);
        SendMessageW(p.filter,EM_SETSEL,0,-1);
        return;
    }
    case Scope: scopeMenu();return;
    case SearchHelp:
        MessageBoxW(hwnd,tr(Text::SyntaxHelp),tr(Text::QuickSearch),MB_OK);
        return;
    case Reindex:
        p.remember();
        start(active,true);
        SetFocus(p.filter);
        return;
    case MeasureFolder: measureSizes(active,SizeWork::Manual); return;
    case Refresh:
        scheduleTags();
        invalidateIcons();
        if (t.fast) return command(Reindex);
        refresh(active);
        return;
    case Dual: toggleDual();return;
    case Preview:
        if (preview) infoPane=false;
        previewFrom=previewPart;
        preview=!preview;
        play(previewMotion,290);
        layout();
        schedulePreview();
        return;
    case Tasks:
        revealTransfer=false;
        taskFrom=taskPart;
        tasks=!tasks;
        play(taskMotion,265);
        layout();
        return;
    case PauseJob:
    case CancelJob:
        if (!transfer) return;
        if (action==PauseJob && !jobs.front().started) return;
        if (action==PauseJob && jobs.front().action!=Copy && jobs.front().action!=Cut &&
            jobs.front().action!=PermanentDelete && jobs.front().action!=Recycle) return;
        if (action==CancelJob) transfer->cancelled=true;
        transfer->paused=!transfer->cancelled && !transfer->paused;
        transfer->paused.notify_all();
        if (!jobs.front().started) runNext();
        sampleTime=GetTickCount64();
        transferProgress();
        sampledBytes=transfer->bytes;
        rate=0;
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    case CancelPending:
        if (!jobs.empty()) jobs.erase(std::remove_if(jobs.begin()+1,jobs.end(),[](const Job& job){return !job.started;}),jobs.end());
        break;
    case More: {
        POINT pt;
        GetCursorPos(&pt);
        menu(pt,false);
        return;
    }
    case ClearFilter:
        if (t.fast && !t.expression.empty()) {
            SetWindowTextW(p.filter,L"");
            SetFocus(p.filter);
            return;
        }
        if (!t.filter.empty()) {SetWindowTextW(p.filter,L"");return;}
        navigate(t.path);
        return;
    case Search: {
        Query query=t.query;
        if (!t.filter.empty()) query.name=t.filter;
        if (!editQuery(query)) return;
        t.suspended.reset();
        p.checkpoint();
        t.filters.clear();
        if (!t.searching()) {
            t.group=0;
            t.collapsed.clear();
        }
        t.query=std::move(query);
        t.filter.clear();
        t.selection.clear();
        t.top.clear();
        t.fast=false;
        t.expression.clear();
        t.resultLimit=searchPage;
        t.recursive=true;
        start(active);
        focus(active);
        return;
    }
    case Stop:
        if (IsClipboardFormatAvailable(CF_HDROP) && OpenClipboard(hwnd)) {
            const bool cutting=clipboardMove();
            if (cutting) EmptyClipboard();
            CloseClipboard();
            if (cutting) {
                syncCutPaths();
                return;
            }
        }
        if (!t.filters.empty()) return setFilter(2);
        if (t.fast) return navigate(t.path);
        if (t.recursive && p.loading) {p.scan->stopSearch=true;return;}
        if (!t.filter.empty() || t.recursive) return command(ClearFilter);
        if (preview) command(Preview);
        return;
    case NewFile:
    case NewFolder: return createItem(action,0);
    case Paste: return paste(t.path,false);
    case Undo:
    case Redo:
        return replay(action);
    default: {
        if (action==Open && ListView_GetSelectedCount(p.list)>1) {
            vector<Path> folders,files;
            for (int row=ListView_GetNextItem(p.list,-1,LVNI_SELECTED);row>=0;row=ListView_GetNextItem(p.list,row,LVNI_SELECTED)) {
                const auto& entry=*p.visible[row];
                if (entry.folder) (entry.directory()?folders:files).push_back(entry.path());
            }
            if (folders.size()+files.size()>15 && MessageBoxW(hwnd,tr(Text::OpenMany),L"Wclar",
                MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
            if (!files.empty()) std::thread([files=std::move(files)] {
                const auto status=OleInitialize(nullptr);
                for (const auto& path:files) {
                    SHELLEXECUTEINFOW open{sizeof(open)};
                    open.fMask=SEE_MASK_NOASYNC;
                    open.lpFile=path.c_str();
                    open.nShow=SW_SHOWNORMAL;
                    if (!ShellExecuteExW(&open)) break;
                }
                if (SUCCEEDED(status)) OleUninitialize();
            }).detach();
            for (auto& path:folders) p.tabs.emplace_back(std::move(path));
            if (!folders.empty()) selectTab(int(p.tabs.size())-int(folders.size()),true);
            return;
        }
        auto paths=p.selected(action==FileHashes);
        if (paths.empty()) return;
        if (action==FileHashes) return fileHashes(std::move(paths));
        const auto& first=paths.front();
        if (action==ShareFiles) return shareFiles(paths);
        if (action>=EditTitle && action<=EditRating) return editProperty(first,action);
        if (action==Properties && paths.size()>1) return multiProperties(paths);
        if (action==Open && p.visible[ListView_GetNextItem(p.list,-1,LVNI_SELECTED)]->directory()) return navigate(first);
        if (action==Open && (PathMatchSpecW(first.c_str(),L"*.lnk") || browsableArchive(first))) return openLocation(first);
        if (action==Open || action==Properties) {
            SHELLEXECUTEINFOW info{sizeof(info)};
            info.fMask=SEE_MASK_INVOKEIDLIST|SEE_MASK_FLAG_NO_UI|SEE_MASK_FLAG_DDEWAIT|SEE_MASK_NOASYNC;
            info.hwnd=hwnd;
            info.lpFile=first.c_str();
            info.lpVerb=action==Open?nullptr:L"properties";
            info.nShow=SW_SHOWNORMAL;
            if (!ShellExecuteExW(&info)) showError(hwnd,errorText(GetLastError()));
            return;
        }
        if (action==Reveal) return navigate(first.parent_path(),false,first);
        if (action==CompressZip) {
            if (systemTar().empty()) {
                const auto hr=sendToCompressedFolder(paths);
                if (FAILED(hr) && hr!=HRESULT_FROM_WIN32(ERROR_CANCELLED)) showError(hwnd,errorText(hr));
                return;
            }
            const bool folder=p.visible[ListView_GetNextItem(p.list,-1,LVNI_SELECTED)]->directory();
            const auto name=folder?first.filename():first.stem();
            const auto target=first.parent_path()/(paths.size()==1?name.native()+L".zip":tr(Text::ZipName));
            return queue({CompressZip,paths,target});
        }
        if (action==Copy || action==Cut) {
            clipboard(hwnd,action,paths);
            return;
        }
        if (action==Rename) {
            if (paths.size()==1) {
                focus(active);
                ListView_EditLabel(p.list,ListView_GetNextItem(p.list,-1,LVNI_SELECTED));
                return;
            }
            return renameSelection(paths);
        }
        if (dual && (action==CopyAcross || action==MoveAcross)) {
            const auto target=panes[1-active].current().path;
            const auto question=to_wstring(paths.size())+tr(Text::AcrossCount)+(action==CopyAcross?tr(Text::Copy):tr(Text::Move))+tr(Text::ToFolder)+target.wstring();
            if (MessageBoxW(hwnd,question.c_str(),tr(Text::ConfirmDestination),MB_OKCANCEL)==IDOK)
                queue({action==CopyAcross?Copy:Cut,paths,target});
        }
        return;
    }
    }
    InvalidateRect(hwnd,nullptr,FALSE);
}


bool Window::key(MSG& msg) {
    if (popupMenu) return menuKey(msg.wParam);
    if (msg.hwnd==previewText && !infoPane && (msg.wParam==VK_F3 || (msg.wParam=='F' && GetKeyState(VK_CONTROL)<0))) {
        previewAction(FindPreview,msg.wParam==VK_F3);
        return true;
    }
    if (editing) {
        auto& p=pane();
        if (msg.hwnd!=ListView_GetEditControl(p.list)) return false;
        if (msg.wParam!=VK_RETURN && msg.wParam!=VK_ESCAPE && msg.wParam!=VK_TAB) return false;
        const auto value=controlText(msg.hwnd);
        int next=-1;
        if (msg.wParam==VK_TAB) {
            const int step=GetKeyState(VK_SHIFT)<0?-1:1;
            next=ListView_GetNextItem(p.list,-1,LVNI_FOCUSED)+step;
            while (next>=0 && next<int(p.visible.size()) && !p.visible[next]->folder) next+=step;
        }
        ListView_CancelEditLabel(p.list);
        if (msg.wParam==VK_ESCAPE) return true;
        finishRename(active,value.c_str(),next);
        return true;
    }
    const bool ctrl=GetKeyState(VK_CONTROL)<0, shift=GetKeyState(VK_SHIFT)<0, alt=GetKeyState(VK_MENU)<0;
    const auto key=msg.wParam;
    if (tool==Tool::Browse && msg.hwnd==pane().list && !sidebarFocus) {
        const auto chord=MAKEWORD(key,(ctrl?HOTKEYF_CONTROL:0)|(shift?HOTKEYF_SHIFT:0)|(alt?HOTKEYF_ALT:0));
        const auto option=std::ranges::find(commands,chord,&CommandOption::key);
        if (option!=commands.end()) {
            const auto action=option->action;
            if (action==SaveSearch && !tab().canSaveSearch()) return true;
            if (action==Fast && tab().fast) {
                SetFocus(pane().filter);
                SendMessageW(pane().filter,EM_SETSEL,0,-1);
                return true;
            }
            command(action);
            return true;
        }
        if (std::ranges::find(defaultCommands,chord,&CommandOption::key)!=defaultCommands.end()) return true;
    }
    if (key==VK_ESCAPE && networkRequest) {
        networkRequest.reset();
        InvalidateRect(hwnd,nullptr,FALSE);
        return true;
    }
    if (key==VK_F11 || (fullscreen && key==VK_ESCAPE)) {
        command(FullScreen);
        return true;
    }
    if (ctrl && !shift && !alt && key=='N') {
        launch(tool==Tool::Browse?tab().path:Path{});
        return true;
    }
    if (ctrl && !shift && !alt && key==VK_OEM_COMMA) {
        settings();
        return true;
    }
    if (alt && key==VK_F4) return false;
    const bool reload=(!ctrl && key==VK_F5) || (ctrl && key=='R');
    auto& p=pane();
    const bool home=tool==Tool::Computer;
    if (home || tool==Tool::Browse) {
        if (ctrl && alt && !shift && key>='1' && key<='9' && key-'1'<spaces.size()) {
            command(LoadSpace,int(key-'1'));
            return true;
        }
        if (ctrl && !alt && (key=='W' || key=='T' || key==VK_TAB || (!shift && key>='1' && key<='9'))) {
            if (key=='W' && p.current().pinned) return true;
            if (key=='W' && !shift && !dual && p.tabs.size()==1) {
                PostMessageW(hwnd,WM_CLOSE,0,0);
                return true;
            }
            if (shift && key=='W') return false;
            if (home) showTool(Tool::Browse);
            if (key=='W') command(CloseTab,p.index);
            if (key==VK_TAB) selectTab(int((p.index+(shift?p.tabs.size()-1:1))%p.tabs.size()));
            if (key=='T' && !shift) command(NewTab);
            if (key=='T' && shift && !p.closed.empty()) {
                const auto available=std::find_if(p.closed.rbegin(),p.closed.rend(),[](const Tab& item) {
                    return !item.offline && !item.suspended;
                });
                if (available==p.closed.rend()) {
                    showError(hwnd,tr(Text::OfflineVolume));
                    return true;
                }
                p.tabs.push_back(std::move(*available));
                p.closed.erase(std::prev(available.base()));
                selectTab(int(p.tabs.size())-1,true);
            }
            if (key>='1' && key<='9' && key-'1'<p.tabs.size()) selectTab(int(key-'1'));
            return true;
        }
        if (ctrl && shift && !alt && key=='E' && sidebar.right) {
            if (foldIndex!=-2) finishFold();
            computerExpanded=true;
            expandChildren.clear();
            revealTree=home?Path{}:tab().path;
            sidebarFocus=true;
            sideCursor=0;
            SetFocus(hwnd);
            revealBranch();
            return true;
        }
        if (!ctrl && !alt && navigationKey(UINT(key),shift)) return true;
        if (sidebarFocus && !alt && (key==VK_DELETE || key==VK_SPACE || key==VK_F2 || key==VK_INSERT ||
            (ctrl && (key=='D' || key=='X' || key=='C' || key=='V' || key=='A' || key=='Z' || key=='Y')))) return true;
        if (home && ((ctrl && !alt && (key=='K' || (!shift && (key=='L' || key=='E' || key=='F')))) ||
                     (!ctrl && !shift && ((alt && key=='D') || (!alt && (key==VK_F3 || key==VK_F4))))))
            showTool(Tool::Browse);
    }
    if (!home && tool!=Tool::Browse && tool!=Tool::Shell && !ctrl && !alt &&
        (sidebarFocus || key==VK_F6) && navigationKey(UINT(key),shift)) return true;
    if (sidebarFocus && tool!=Tool::Browse && !home && (key==VK_DELETE || key==VK_F2 || key==VK_SPACE)) return true;
    if (tool==Tool::Shell) {
        if (key==VK_ESCAPE && shellPage!=RecyclePage) {showTool(shellReturn);return true;}
        if (alt && key==VK_RIGHT && shellPage!=RecyclePage) {
            browser->BrowseToIDList(nullptr,SBSP_NAVIGATEFORWARD);
            return true;
        }
        if (key==VK_ESCAPE || (alt && key==VK_LEFT)) {shellCommand(ShellBack);return true;}
        if (reload && !alt && !shift) {shellCommand(ShellRefresh);return true;}
        Microsoft::WRL::ComPtr<IShellView> view;
        return SUCCEEDED(browser->GetCurrentView(IID_PPV_ARGS(&view))) && view->TranslateAccelerator(&msg)==S_OK;
    }
    if (tool==Tool::Computer) {
        if (reload && !alt && !shift) {refreshDrives(true);return true;}
        if (key==VK_ESCAPE || key==VK_BACK || (alt && key==VK_LEFT)) {
            showTool(Tool::Browse);
            return true;
        }
        return false;
    }
    if (tool!=Tool::Browse) {
        if (tool==Tool::Space && (key==VK_BACK || (alt && key==VK_LEFT))) {command(SpaceUp);return true;}
        if (tool==Tool::Space && fileRanking() && key==VK_SPACE) {command(SpacePreview);return true;}
        if (key==VK_ESCAPE) {showTool(Tool::Browse);return true;}
        if (reload && !alt && !shift) {command(ScanAgain);return true;}
        if (tool==Tool::TextDiff && (key==VK_F3 || key==VK_RETURN)) {
            if (report->root.empty() || report->right.empty()) {
                command(report->root.empty()?PickRoot:PickRight);
                return true;
            }
            if (key==VK_RETURN) return false;
            command(shift?LocateItem:LocateRight);
            return true;
        }
        if (key==VK_RETURN) {command(tool==Tool::Tags?OpenTagged:tool==Tool::Space?SpaceDrill:LocateItem);return true;}
        if (key==VK_DELETE && tool==Tool::Tags) {command(RemoveTag);return true;}
        if (key==VK_F2 && tool==Tool::Tags) {command(RenameTagged);return true;}
        if (ctrl && key=='A') {
            ListView_SetItemState(results,-1,LVIS_SELECTED,LVIS_SELECTED);
            return true;
        }
        return false;
    }
    if (alt && !ctrl && shift && key=='P') {command(InfoPane);return true;}
    if (ctrl && !alt && !shift && key=='S' && tab().canSaveSearch()) {
        command(SaveSearch);
        return true;
    }
    if (msg.hwnd==p.list && (key==VK_APPS || (shift && key==VK_F10))) {
        const int index=ListView_GetNextItem(p.list,-1,LVNI_SELECTED);
        POINT point{px(32),px(36)};
        if (index>=0) {
            ListView_EnsureVisible(p.list,index,FALSE);
            RECT item;
            ListView_GetItemRect(p.list,index,&item,LVIR_BOUNDS);
            point.y=item.bottom;
        }
        ClientToScreen(p.list,&point);
        shellMenu(point,false);
        return true;
    }
    const auto focusEdit=[&](HWND control) {
        SetFocus(control);
        SendMessageW(control,EM_SETSEL,0,-1);
    };
    if (!shift && ((ctrl && !alt && key=='L') || (alt && !ctrl && key=='D') || (!alt && !ctrl && key==VK_F4))) {focusEdit(p.address);return true;}
    if (alt && key=='P') {command(Preview);return true;}
    if (ctrl && !alt && shift && key>='1' && key<='9') {
        constexpr Command layouts[]{ExtraIcons,LargeIcons,MediumIcons,SmallIcons,ListMode,Details,TilesMode,ContentMode,Details};
        command(layouts[key-'1']);
        if ((key=='9' && !compact) || (key=='6' && compact)) command(Compact);
        return true;
    }
    if (ctrl && !alt && key=='K') {
        if (tab().fast && !shift) {focusEdit(p.filter);return true;}
        command(Fast,shift?1:0);
        return true;
    }
    if (alt && !ctrl && !shift && key==VK_DOWN) {command(History);return true;}
    if (tab().fast && msg.hwnd==p.filter) {
        if (key==VK_ESCAPE) {command(Stop);return true;}
        if (key==VK_DOWN && !p.visible.empty()) {
            focus(active);
            ListView_SetItemState(p.list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            return true;
        }
    }
    if ((ctrl && !shift && (key=='F' || key=='E')) || key==VK_F3) {
        if (msg.hwnd==p.filter && !tab().searching()) {
            command(Search);
            return true;
        }
        focusEdit(p.filter);
        return true;
    }
    if (reload && !alt && !shift) {command(Refresh);return true;}
    if (msg.hwnd==p.address || msg.hwnd==p.filter || msg.hwnd==previewText) {
        if (ctrl && key=='A') {focusEdit(msg.hwnd);return true;}
        if (key==VK_ESCAPE) {
            if (msg.hwnd==p.address) SetWindowTextW(p.address,tab().path.c_str());
            if (msg.hwnd==p.filter) SetWindowTextW(p.filter,L"");
            focus(active);
            return true;
        }
        if (key==VK_RETURN && msg.hwnd==p.address) {
            addressInput(controlText(p.address));
            return true;
        }
        if (key==VK_RETURN && msg.hwnd==p.filter) {
            if (p.snapshotOnly) return true;
            focus(active);
            const auto first=std::ranges::find_if(p.visible,[](const Entry* entry){return bool(entry->folder);});
            if (first!=p.visible.end()) ListView_SetItemState(p.list,int(first-p.visible.begin()),LVIS_FOCUSED|LVIS_SELECTED,LVIS_FOCUSED|LVIS_SELECTED);
            return true;
        }
        if (key==VK_TAB) {focus(active);return true;}
        if (!ctrl || !shift || key!='F') return false;
    }
    if (alt) {
        switch (key) {
        case VK_UP: command(Up);return true;
        case VK_LEFT: command(Back);return true;
        case VK_RIGHT: command(Forward);return true;
        case VK_RETURN: command(Properties);return true;
        }
        return false;
    }
    if (ctrl) {
        if (p.snapshotOnly && (key=='A' || key==VK_SPACE)) return true;
        if (shift && key!='N' && key!='C' && key!='M' && key!='Z' && key!='F' && key!='V') return false;
        switch (key) {
        case VK_SPACE: {
            const int row=ListView_GetNextItem(p.list,-1,LVNI_FOCUSED);
            if (row>=0 && p.visible[row]->folder) {
                const auto state=ListView_GetItemState(p.list,row,LVIS_SELECTED);
                ListView_SetItemState(p.list,row,state^LVIS_SELECTED,LVIS_SELECTED);
            }
            return true;
        }
        case 'I': command(InvertSelection);return true;
        case 'A': ListView_SetItemState(p.list,-1,LVIS_SELECTED,LVIS_SELECTED);return true;
        case 'N': command(NewFolder);return true;
        case VK_INSERT: command(Copy);return true;
        case VK_ADD:
            if (tab().grid) return false;
            SendMessageW(p.list,WM_SETREDRAW,FALSE,0);
            for (int i=0;i<int(p.columns.size());++i) {
                if (!p.columns[i]) continue;
                ListView_SetColumnWidth(p.list,i,LVSCW_AUTOSIZE_USEHEADER);
                const int width=ListView_GetColumnWidth(p.list,i);
                tab().widths[i]=MulDiv(width,96,dpi);
            }
            SendMessageW(p.list,WM_SETREDRAW,TRUE,0);
            saveView();
            return true;
        case 'C':
            if (!shift) {command(Copy);return true;}
            command(dual?CopyAcross:CopyPath);
            return true;
        case 'X': command(Cut);return true;
        case 'V': command(shift?PasteLink:Paste);return true;
        case 'M': if (shift) command(MoveAcross);return true;
        case 'Z': command(shift?Redo:Undo);return true;
        case 'Y': command(Redo);return true;
        case 'D': command(Recycle);return true;
        case 'F': command(Search);return true;
        }
        return false;
    }
    switch (key) {
    case VK_F2: command(Rename);return true;
    case VK_INSERT: if (!shift) return false;command(Paste);return true;
    case VK_ESCAPE: command(Stop);return true;
    case VK_SPACE: command(Preview);return true;
    case VK_RETURN: command(Open);return true;
    case VK_BACK: command(Back);return true;
    case VK_DELETE: command(shift?PermanentDelete:Recycle);return true;
    case VK_TAB:
        if (dual) {focus(1-active);return true;}
        focusEdit(p.address);
        return true;
    }
    return false;
}
