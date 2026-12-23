#include "glass.h"
#include <cstring>
#include "menu.h"

vector<Path> droppedPaths(HDROP drop) {
    vector<Path> items;
    const auto count=DragQueryFileW(drop,0xffffffff,nullptr,0);
    for (UINT i=0;i<count;++i) {
        wstring path(DragQueryFileW(drop,i,nullptr,0)+1,0);
        DragQueryFileW(drop,i,path.data(),UINT(path.size()));
        path.pop_back();
        items.emplace_back(path);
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

bool clipboard(HWND owner,Command action,const vector<Path>& sources,DWORD expected) {
    if (expected && GetClipboardSequenceNumber()!=expected) return true;
    if (expected && sources.empty()) {
        if (!OpenClipboard(owner)) return false;
        if (GetClipboardSequenceNumber()==expected) EmptyClipboard();
        CloseClipboard();
        return true;
    }
    const bool text=action==CopyPath;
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
        showError(owner,tr(Text::ClipboardMemory));
        return false;
    }
    if (!text) {
        auto header=reinterpret_cast<DROPFILES*>(block);
        header->pFiles=sizeof(DROPFILES);
        header->fWide=TRUE;
    }
    memcpy(block+offset,paths.c_str(),size);
    GlobalUnlock(memory);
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
    if (!SetClipboardData(text?CF_UNICODETEXT:CF_HDROP,memory)) {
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

unsigned Window::tagMask(const Path& path) const {
    const auto item=tags.find(path);
    return item==tags.end()?0:item->second;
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
    for (const auto& path:paths) {
        const auto mask=tagMask(path);
        const auto next=color==allTags?0u:clear?mask&~bit:mask|bit;
        if (next) tags[path]=next;
        if (!next) tags.erase(path);
    }
    saveSettings(L"tags");
    if (tool==Tool::Tags) return beginReport(tab().path);
    if (tool==Tool::Space) {
        InvalidateRect(results,nullptr,FALSE);
        return;
    }
    for (auto& p:panes) InvalidateRect(p.list,nullptr,FALSE);
}

void Window::menu(POINT point,bool context) {
    if (context && GetKeyState(VK_SHIFT)<0) return shellMenu(point,true);
    Popup popup;
    const auto count=ListView_GetSelectedCount(pane().list);
    const bool selected=count>0;
    if (selected && context) {
        popup.add(Open,tr(Text::Open),L"\uE8E5",L"Enter");
        if (count==1 && !pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->directory()) {
            auto& apps=popup.group(tr(Text::OpenWith),L"\uE8A7");
            apps.id=OpenWith;
            apps.add(ChooseApp,tr(Text::OtherApp),L"\uE8A7");
            apps.add(OpenWith,tr(Text::BrowseApps),L"\uE8B7");
        }
        popup.add(Preview,tr(Text::QuickPreview),L"\uE8A1",L"Space",preview);
        popup.add(Reveal,tr(Text::Reveal),L"\uE838");
        tagChoices(popup.group(tr(Text::Tags),L"\uE8EC"),pane().selected());
        const auto& first=*pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)];
        if (first.directory() && !tab().searching() && sizeMode!=SizeMode::Off) {
            const bool known=folderSizes.get(first.path(),hidden).measured!=0;
            popup.add(MeasureFolder,tr(known?Text::Recalculate:Text::Calculate),L"\uEB05");
        }
        popup.add(CompressZip,tr(Text::Compress),L"\uE7B8");
    }
    if (context) {
        popup.add(ShellMenu,tr(Text::ShellMenu),L"\uE712",L"Shift+F10");
        popup.divider();
    }
    if (selected && context) {
        popup.add(Cut,tr(Text::Cut),L"\uE8C6",L"Ctrl+X");
        popup.add(Copy,tr(Text::Copy),L"\uE8C8",L"Ctrl+C");
    }
    if (context) {
        popup.add(Paste,tr(Text::Paste),L"\uE77F",L"Ctrl+V");
        popup.rows.back().disabled=!IsClipboardFormatAvailable(CF_HDROP);
    }
    if (selected) {
        popup.add(CopyPath,tr(Text::CopyPath),L"\uE71B");
        if (dual) {
            popup.add(CopyAcross,tr(Text::CopyAcross),L"\uE8C8",L"Ctrl+Shift+C");
            popup.add(MoveAcross,tr(Text::MoveAcross),L"\uE8DE",L"Ctrl+Shift+M");
        }
        if (context) {
            popup.add(Rename,tr(Text::Rename),L"\uE8AC",L"F2");
            popup.add(Recycle,tr(Text::Recycle),L"\uE74D",L"Delete");
        }
        popup.add(Properties,tr(Text::Properties),L"\uE946",L"Alt+Enter");
        popup.divider();
    }
    auto& create=selected && context?popup.group(tr(Text::New),L"\uE710"):popup;
    create.add(NewFolder,tr(Text::NewFolder),L"\uE8F4",L"Ctrl+Shift+N");
    create.add(NewFile,tr(Text::NewFile),L"\uE7C3");
    if (!transfer && !undo.empty()) popup.add(Undo,tr(Text::Undo),L"\uE7A7",L"Ctrl+Z");
    if (!transfer && !redo.empty()) popup.add(Redo,tr(Text::Redo),L"\uE7A6",L"Ctrl+Y");
    popup.add(Refresh,tr(Text::Refresh),L"\uE72C",L"F5");
    auto& find=selected && context?popup.group(tr(Text::Search),L"\uE721"):popup;
    find.add(Search,tr(Text::FindRecursive),L"\uE8B7",L"Ctrl+Shift+F");
    find.add(Fast,tr(Text::QuickSearch),L"\uE721",L"Ctrl+K",tab().fast);
    if (tab().fast) find.add(Scope,tr(Text::SearchScope),L"\uE71C");
    popup.divider();
    popup.add(NewWindow,tr(Text::NewWindow),L"\uE78B",L"Ctrl+N");
    auto& view=popup.group(tr(Text::View),L"\uE890");
    constexpr Text layouts[]{Text::DetailsView,Text::ViewSmall,Text::ViewMedium,Text::ViewLarge};
    for (int i=0;i<4;++i) view.add(Details+i,tr(layouts[i]),i?L"\uECA5":L"\uE9D5",L"",tab().grid==i);
    view.divider();
    auto& sort=view.group(tr(Text::OrderItems),L"\uE8CB");
    constexpr Text names[]{Text::Name,Text::DateModified,Text::Type,Text::Size};
    for (int i=0;i<4;++i) sort.add(SortName+i,tr(names[i]),tab().descending?L"\uE74B":L"\uE74A",L"",tab().sort==i);
    auto& columns=view.group(tr(Text::ChooseColumns),L"\uE8FD");
    for (int i=0;i<3;++i) columns.add(ShowDate+i,tr(names[i+1]),L"",L"",bool(tab().columns&(1<<i)));
    if (tab().downloads && !tab().searching()) view.add(GroupDates,tr(Text::DateGroups),L"\uE787",L"",pane().grouped());
    view.divider();
    view.add(Hidden,tr(Text::ShowHidden),L"\uE7B3",L"",hidden);
    view.add(Extensions,tr(Text::ShowExtensions),L"\uE8A5",L"",extensions);
    view.add(Compact,tr(Text::Compact),L"\uE8FD",L"",compact);
    auto& tools=popup.group(tr(Text::Tools),L"\uE90F");
    tools.add(600+int(Tool::Computer),tr(Text::Computer),L"\uE7F4");
    tools.add(600+int(Tool::Compare),tr(Text::Compare),L"\uE8AB");
    tools.add(600+int(Tool::Space),tr(Text::Space),L"\uEB05");
    auto& work=spaces.empty()?popup:popup.group(tr(Text::Workspaces),L"\uE8B7");
    work.add(SaveSpace,tr(Text::SaveWorkspaceMenu),L"\uE74E");
    if (!spaces.empty()) {
        auto& load=work.group(tr(Text::OpenWorkspace),L"\uE8E5");
        for (size_t i=0;i<spaces.size();++i)
            load.add(UINT(1000+i),spaces[i].name,L"\uE8B7");
        auto& remove=work.group(tr(Text::RemoveWorkspace),L"\uE74D");
        for (size_t i=0;i<spaces.size();++i)
            remove.add(UINT(10000+i),spaces[i].name,L"\uE74D");
    }
    popup.add(Settings,tr(Text::Settings),L"\uE713",L"Ctrl+,");
    openMenu(std::move(popup),point,More);
}

void Window::chooseMenu(Command source,int result,POINT point) {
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
        const auto type=GetDriveTypeW(drive.path.c_str());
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

void Window::command(Command action,int index) {
    if (action==TreeOpen) return navigate(tree[index].path);
    const bool knownFolder=action==Place && index>0 && size_t(index)<places.size();
    if (tool==Tool::Computer && (action==DriveOpen || knownFolder)) {
        if (!computerExpanded || (foldIndex==-1 && !opening)) toggleBranch(-1);
    }
    if (action==DriveOpen) return navigate(drives[index].path);
    if (action==Place) {
        const size_t id=index;
        return navigate(id<places.size()?places[id].path:pins[id-places.size()]);
    }
    if (action==TreeToggle) return toggleBranch(index);
    if (action==ToggleTags) {
        tagsExpanded=!tagsExpanded;
        hits.clear();
        previousHover=hover=-1;
        InvalidateRect(hwnd,&sidebar,FALSE);
        return;
    }
    if (action==RefreshDrives) return refreshDrives();
    if (action==Settings) return settings();
    if (action==Hidden) {
        hidden=!hidden;
        resetTree();
        saveSettings(L"hidden");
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
    if (action>=ShowTool) return toolCommand(action,index);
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
        const auto question=tr(Text::RecyclePrompt)+to_wstring(paths.size())+tr(Text::RecycleSuffix);
        if (MessageBoxW(hwnd,question.c_str(),tr(Text::Recycle),MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) return;
        if (tool==Tool::Space) showTool(Tool::Browse);
        queue({Recycle,paths,{}});
        return;
    }
    if (tool!=Tool::Browse) showTool(Tool::Browse);
    auto& p=pane();
    auto& t=tab();
    switch (action) {
    case NewWindow: launch(t.path); return;
    case NewTab: {
        const auto path=t.path;
        p.tabs.emplace_back(path);
        selectTab(int(p.tabs.size())-1);
        return;
    }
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
        if (index>=int(p.tabs.size())) return;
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
            return;
        }
        if (index==p.index) p.remember();
        p.closed.push_back(std::move(p.tabs[index]));
        if (p.closed.size()>12) p.closed.erase(p.closed.begin());
        p.tabs.erase(p.tabs.begin()+index);
        if (index<p.index) {
            --p.index;
            break;
        }
        if (index==p.index) {
            p.stop();
            p.index=std::min(p.index,int(p.tabs.size())-1);
            p.width=0;
            start(active);
        }
        break;
    case SwitchTab: if (index<int(p.tabs.size())) selectTab(index); return;
    case Pin: {
        const auto pos=std::find(pins.begin(),pins.end(),t.path);
        if (pos==pins.end()) {
            pins.push_back(t.path);
            saveSettings(L"pins",t.path.native());
            break;
        }
        pins.erase(pos);
        saveSettings(L"pins",t.path.native());
        break;
    }
    case SaveSpace:
    case LoadSpace: workspace(action,index);return;
    case Back:
    case Forward: {
        auto& steps=action==Back?t.previous:t.next;
        if (steps.empty()) {
            if (action==Back && t.searching()) navigate(t.path);
            return;
        }
        p.remember();
        auto& reverse=action==Back?t.next:t.previous;
        reverse.push_back(std::move(static_cast<Location&>(t)));
        static_cast<Location&>(t)=std::move(steps.back());
        steps.pop_back();
        p.width=0;
        p.entering=true;
        p.returning=action==Back;
        pathSide=active;
        play(pathMotion,290);
        start(active);
        focus(active);
        return;
    }
    case Up:
        if (!t.path.has_relative_path()) return showTool(Tool::Computer);
        return navigate(t.path.parent_path(),false,t.path);
    case Fast: {
        if (t.fast && index==-1) return navigate(t.path);
        if (!t.fast) {
            p.checkpoint();
            t.expression=t.filter;
        }
        t.filter.clear();
        t.fast=true;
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
    case MeasureFolder: measureSizes(active,true); return;
    case Refresh:
        invalidateIcons();
        if (t.fast) return command(Reindex);
        refresh(active);
        return;
    case Dual: toggleDual();return;
    case Preview:
        previewFrom=previewPart;
        preview=!preview;
        play(previewMotion,390);
        layout();
        schedulePreview();
        return;
    case Tasks:
        revealTransfer=false;
        taskFrom=taskPart;
        tasks=!tasks;
        play(taskMotion,370);
        layout();
        return;
    case PauseJob:
    case CancelJob:
        if (!transfer || (jobs.front().action!=Copy && jobs.front().action!=Cut)) return;
        if (action==CancelJob) transfer->cancelled=true;
        transfer->paused=!transfer->cancelled && !transfer->paused;
        transfer->paused.notify_all();
        sampleTime=GetTickCount64();
        sampledBytes=transfer->bytes;
        rate=0;
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    case CancelPending:
        if (!jobs.empty()) jobs.erase(jobs.begin()+1,jobs.end());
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
        p.checkpoint();
        t.query=std::move(query);
        t.filter.clear();
        t.selection.clear();
        t.top.clear();
        t.fast=false;
        t.expression.clear();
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
        if (t.fast) return navigate(t.path);
        if (t.recursive && p.loading) {p.scan->stopSearch=true;return;}
        if (!t.filter.empty() || t.recursive) return command(ClearFilter);
        if (preview) command(Preview);
        return;
    case NewFile:
    case NewFolder: {
        const bool folder=action==NewFolder;
        const auto name=prompt(hwnd,folder?tr(Text::NewFolder):tr(Text::NewFile),folder?tr(Text::NewFolder):tr(Text::NewText));
        if (name.empty()) return;
        if (!validName(name)) return showError(hwnd,tr(Text::BadFile));
        const auto path=t.path/name;
        if (folder && !CreateDirectoryW(path.c_str(),nullptr)) return showError(hwnd,errorText(GetLastError()));
        if (!folder) {
            const auto file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (file==INVALID_HANDLE_VALUE) return showError(hwnd,errorText(GetLastError()));
            CloseHandle(file);
        }
        recordCreated(path);
        navigate(t.path,false,path);
        return;
    }
    case Paste: {
        if (!OpenClipboard(hwnd)) return showError(hwnd,tr(Text::ClipboardBusy));
        auto files=static_cast<HDROP>(GetClipboardData(CF_HDROP));
        const bool move=clipboardMove();
        const auto sources=files?droppedPaths(files):vector<Path>{};
        const auto sequence=GetClipboardSequenceNumber();
        CloseClipboard();
        if (sources.empty()) return showError(hwnd,tr(Text::NothingToPaste));
        if (move && std::ranges::all_of(sources,[&](const Path& path) {
            return !_wcsicmp(path.parent_path().c_str(),t.path.c_str());
        })) {
            pendingClipboard=sequence;
            remainingCut.clear();
            return updateCutClipboard();
        }
        if (move && std::ranges::any_of(jobs,[&](const Job& job){return job.clipboardSequence==sequence;})) return;
        queue({move?Cut:Copy,sources,t.path,move?sequence:0});
        return;
    }
    case Undo:
    case Redo:
        return replay(action);
    default: {
        const auto paths=p.selected();
        if (paths.empty()) return;
        const auto& first=paths.front();
        if (action==Properties && paths.size()>1) return multiProperties(paths);
        if (action==Open && paths.size()>1) {
            if (paths.size()>15 && MessageBoxW(hwnd,tr(Text::OpenMany),L"PaneScout",
                MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
            vector<Path> folders;
            for (const auto& path:paths) {
                const auto attributes=GetFileAttributesW(path.c_str());
                if (attributes!=INVALID_FILE_ATTRIBUTES && (attributes&FILE_ATTRIBUTE_DIRECTORY)) {
                    folders.push_back(path);
                    continue;
                }
                SHELLEXECUTEINFOW open{sizeof(open)};
                open.hwnd=hwnd;
                open.lpFile=path.c_str();
                open.nShow=SW_SHOWNORMAL;
                if (!ShellExecuteExW(&open)) break;
            }
            for (auto& path:folders) p.tabs.emplace_back(std::move(path));
            if (!folders.empty()) selectTab(int(p.tabs.size())-int(folders.size()));
            return;
        }
        if (action==Open && p.visible[ListView_GetNextItem(p.list,-1,LVNI_SELECTED)]->directory()) return navigate(first);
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
            Changes changes;
            editing=true;
            const bool accepted=editNames(hwnd,paths,changes);
            editing=false;
            if (!accepted || !applyNames(hwnd,changes,false)) return;
            t.selection.clear();
            t.top.clear();
            for (const auto& row:changes) t.selection.insert(row.after.native());
            updateTagPaths(changes,false);
            recordEdit({Rename,std::move(changes)});
            start(active);
            return;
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
    if (editing) {
        if (msg.hwnd==ListView_GetEditControl(pane().list) && (msg.wParam==VK_RETURN || msg.wParam==VK_ESCAPE)) {
            const auto value=controlText(msg.hwnd);
            ListView_CancelEditLabel(pane().list);
            if (msg.wParam==VK_RETURN) finishRename(active,value.c_str());
            return true;
        }
        return false;
    }
    const bool ctrl=GetKeyState(VK_CONTROL)<0, shift=GetKeyState(VK_SHIFT)<0, alt=GetKeyState(VK_MENU)<0;
    const auto key=msg.wParam;
    if (ctrl && !shift && !alt && key==VK_OEM_COMMA) {
        settings();
        return true;
    }
    if (tool==Tool::Computer) {
        if (key==VK_F5) {refreshDrives();return true;}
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
        if (key==VK_F5) {command(ScanAgain);return true;}
        if (key==VK_RETURN) {command(tool==Tool::Tags?OpenTagged:tool==Tool::Space?SpaceDrill:LocateItem);return true;}
        if (key==VK_DELETE && tool==Tool::Tags) {command(RemoveTag);return true;}
        if (key==VK_F2 && tool==Tool::Tags) {command(RenameTagged);return true;}
        if (ctrl && key=='A') {
            ListView_SetItemState(results,-1,LVIS_SELECTED,LVIS_SELECTED);
            return true;
        }
        return false;
    }
    auto& p=pane();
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
    if ((ctrl && key=='L') || (alt && key=='D') || key==VK_F4) {focusEdit(p.address);return true;}
    if (alt && key=='P') {command(Preview);return true;}
    if (ctrl && shift && key>='1' && key<='6') {
        constexpr Command layouts[]{LargeIcons,LargeIcons,MediumIcons,SmallIcons,Details,Details};
        command(layouts[key-'1']);
        return true;
    }
    if (ctrl && !shift && key>='1' && key<='9') {
        const int index=int(key-'1');
        if (index<int(p.tabs.size())) selectTab(index);
        return true;
    }
    if (ctrl && key=='K') {
        if (tab().fast && !shift) {focusEdit(p.filter);return true;}
        command(Fast,shift?1:0);
        return true;
    }
    if (tab().fast && msg.hwnd==p.filter) {
        if (key==VK_ESCAPE) {command(Stop);return true;}
        if (key==VK_F5) {command(Reindex);return true;}
        if (key==VK_DOWN && !p.visible.empty()) {
            focus(active);
            ListView_SetItemState(p.list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            return true;
        }
    }
    if ((ctrl && !shift && (key=='F' || key=='E')) || key==VK_F3) {
        if (tab().fast) navigate(tab().path);
        focusEdit(p.filter);
        return true;
    }
    if (key==VK_F6) {
        if (msg.hwnd==p.address) {focusEdit(p.filter);return true;}
        if (msg.hwnd==p.filter) {focus(active);return true;}
        focusEdit(p.address);
        return true;
    }
    if (msg.hwnd==p.address || msg.hwnd==p.filter || msg.hwnd==previewText) {
        if (ctrl && key=='A') {focusEdit(msg.hwnd);return true;}
        if (key==VK_ESCAPE) {
            if (msg.hwnd==p.address) SetWindowTextW(p.address,tab().path.c_str());
            if (msg.hwnd==p.filter) SetWindowTextW(p.filter,L"");
            focus(active);
            return true;
        }
        if (key==VK_RETURN && msg.hwnd==p.address) {
            navigate(absolutePath(controlText(p.address),tab().path));
            return true;
        }
        if (key==VK_RETURN && msg.hwnd==p.filter) {
            focus(active);
            if (!p.visible.empty()) ListView_SetItemState(p.list,p.groupRows.empty()?0:1,LVIS_FOCUSED|LVIS_SELECTED,LVIS_FOCUSED|LVIS_SELECTED);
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
        switch (key) {
        case 'A': ListView_SetItemState(p.list,-1,LVIS_SELECTED,LVIS_SELECTED);return true;
        case 'T':
            if (!shift) {command(NewTab);return true;}
            if (p.closed.empty()) return true;
            p.tabs.push_back(std::move(p.closed.back()));
            p.closed.pop_back();
            selectTab(int(p.tabs.size())-1);
            return true;
        case 'N': command(shift?NewFolder:NewWindow);return true;
        case 'W': command(CloseTab,p.index);return true;
        case VK_TAB: selectTab(int((p.index+(shift?p.tabs.size()-1:1))%p.tabs.size()));return true;
        case 'C': command(shift?CopyAcross:Copy);return true;
        case 'X': command(Cut);return true;
        case 'V': command(Paste);return true;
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
    case VK_F5: command(Refresh);return true;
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
