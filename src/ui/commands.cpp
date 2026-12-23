#include "glass.h"
#include <cstring>
#include "menu.h"

static vector<Path> droppedPaths(HDROP drop) {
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

void Window::drop(HDROP files) {
    POINT pt;
    DragQueryPoint(files,&pt);
    auto items=droppedPaths(files);
    DragFinish(files);
    if (tool==Tool::Basket) return addBasket(items);
    if (tool!=Tool::Browse) return;
    if (dual) focus(pt.x>=panes[1].area.left);
    const auto target=tab().path;
    const bool move=GetKeyState(VK_SHIFT)<0 || (GetKeyState(VK_CONTROL)>=0 &&
        std::all_of(items.begin(),items.end(),[&](const auto& path){return path.root_name()==target.root_name();}));
    queue({move?Cut:Copy,std::move(items),target});
}

static void clipboard(HWND owner,Command action,const vector<Path>& sources) {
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
        showError(owner,L"无法分配剪贴板内存。");
        return;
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
        showError(owner,L"剪贴板正被占用。");
        return;
    }
    EmptyClipboard();
    if (!SetClipboardData(text?CF_UNICODETEXT:CF_HDROP,memory)) {
        GlobalFree(memory);
        showError(owner,L"写入剪贴板失败。");
    }
    if (!text) {
        auto effect=GlobalAlloc(GHND,sizeof(DWORD));
        auto value=static_cast<DWORD*>(GlobalLock(effect));
        if (value) {
            *value=action==Cut?DROPEFFECT_MOVE:DROPEFFECT_COPY;
            GlobalUnlock(effect);
            if (!SetClipboardData(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT),effect)) GlobalFree(effect);
        }
    }
    CloseClipboard();
}

void Window::menu(POINT point,bool context) {
    if (context && GetKeyState(VK_SHIFT)<0) return shellMenu(point,true);
    Popup popup;
    const auto count=ListView_GetSelectedCount(pane().list);
    const bool selected=count>0;
    if (selected && context) {
        popup.add(Open,L"打开",L"\uE8E5",L"Enter");
        if (count==1 && !pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->directory()) {
            auto& apps=popup.group(L"打开方式",L"\uE8A7");
            apps.id=OpenWith;
            apps.add(ChooseApp,L"选择其他应用",L"\uE8A7");
            apps.add(OpenWith,L"浏览本机程序…",L"\uE8B7");
        }
        popup.add(Preview,L"快速预览",L"\uE8A1",L"Space",preview);
        popup.add(Reveal,L"打开所在位置",L"\uE838");
        popup.add(CompressZip,L"压缩为 ZIP",L"\uE7B8");
    }
    if (context) {
        popup.add(ShellMenu,L"Windows 右键菜单…",L"\uE712",L"Shift+F10");
        popup.divider();
    }
    if (selected && context) {
        popup.add(Cut,L"剪切",L"\uE8C6",L"Ctrl+X");
        popup.add(Copy,L"复制",L"\uE8C8",L"Ctrl+C");
    }
    if (context) {
        popup.add(Paste,L"粘贴",L"\uE77F",L"Ctrl+V");
        popup.rows.back().disabled=!IsClipboardFormatAvailable(CF_HDROP);
    }
    if (selected) {
        popup.add(CopyPath,L"复制完整路径",L"\uE71B");
        popup.add(AddBasket,L"加入暂存篮",L"\uE7BF",L"Ctrl+Shift+B");
        if (dual) {
            popup.add(CopyAcross,L"复制到对侧…",L"\uE8C8",L"Ctrl+Shift+C");
            popup.add(MoveAcross,L"移动到对侧…",L"\uE8DE",L"Ctrl+Shift+M");
        }
        if (context) {
            popup.add(Rename,L"重命名",L"\uE8AC",L"F2");
            popup.add(Recycle,L"移入回收站",L"\uE74D",L"Delete");
        }
        popup.add(Properties,L"属性",L"\uE946",L"Alt+Enter");
        popup.divider();
    }
    auto& create=selected && context?popup.group(L"新建",L"\uE710"):popup;
    create.add(NewFolder,L"新建文件夹",L"\uE8F4",L"Ctrl+Shift+N");
    create.add(NewFile,L"新建文件",L"\uE7C3");
    if (!undo.empty()) popup.add(Undo,L"撤销改名或移动",L"\uE7A7",L"Ctrl+Z");
    popup.add(Refresh,L"刷新",L"\uE72C",L"F5");
    auto& find=selected && context?popup.group(L"搜索",L"\uE721"):popup;
    find.add(Search,L"搜索子目录…",L"\uE8B7",L"Ctrl+Shift+F");
    find.add(Fast,L"极速搜索",L"\uE721",L"Ctrl+K",tab().fast);
    if (tab().fast) find.add(Scope,L"搜索范围与索引…",L"\uE71C");
    popup.divider();
    popup.add(NewWindow,L"新窗口",L"\uE78B",L"Ctrl+N");
    auto& view=popup.group(L"视图",L"\uE890");
    view.add(Hidden,L"显示隐藏项目",L"\uE7B3",L"",hidden);
    view.add(Extensions,L"显示扩展名",L"\uE8A5",L"",extensions);
    view.add(Compact,L"紧凑列表",L"\uE8FD",L"",compact);
    auto& tools=popup.group(L"整理工具",L"\uE90F");
    tools.add(600+int(Tool::Computer),L"此电脑",L"\uE7F4");
    tools.add(600+int(Tool::Basket),L"暂存篮",L"\uE7BF",L"Ctrl+B");
    tools.add(600+int(Tool::Compare),L"目录对比",L"\uE8AB");
    tools.add(600+int(Tool::Space),L"空间分析",L"\uEB05");
    auto& work=spaces.empty()?popup:popup.group(L"工作区",L"\uE8B7");
    work.add(SaveSpace,L"保存工作区…",L"\uE74E");
    if (!spaces.empty()) {
        auto& load=work.group(L"打开工作区",L"\uE8E5");
        for (size_t i=0;i<spaces.size();++i)
            load.add(UINT(1000+i),spaces[i].name,L"\uE8B7");
        auto& remove=work.group(L"移除工作区",L"\uE74D");
        for (size_t i=0;i<spaces.size();++i)
            remove.add(UINT(10000+i),spaces[i].name,L"\uE74D");
    }
    openMenu(std::move(popup),point,More);
}

void Window::chooseMenu(Command source,int result,POINT point) {
    if (source==TabMenu) return selectTab(result-1);
    if (source==Scope) {
        if (result==200) return command(Reindex);
        if (result==201) return command(SearchHelp);
        if (result==202) return navigate(tab().path);
        return command(Fast,result-1);
    }
    if (result==ShellMenu) return shellMenu(point,false);
    if (result>=10000) return workspace(RemoveSpace,result-10000);
    if (result>=1000) return workspace(LoadSpace,result-1000);
    if (result>=601 && result<=600+int(Tool::Computer)) return showTool(Tool(result-600));
    if (result==Fast) return command(Fast,-1);
    command(Command(result));
}

void Window::scopeMenu() {
    Popup popup;
    popup.add(1,L"当前目录及子目录",L"\uE8B7",L"",tab().scope==0);
    popup.add(2,L"全部本地磁盘",L"\uE7F4",L"Ctrl+Shift+K",tab().scope==1);
    for (const auto& drive:drives) {
        const auto type=GetDriveTypeW(drive.path.c_str());
        if (type!=DRIVE_FIXED && type!=DRIVE_REMOVABLE) continue;
        const auto id=drive.path.native().front();
        popup.add(id+1,drive.title(),L"\uEDA2",L"",tab().scope==id);
    }
    popup.divider();
    popup.add(200,L"重建当前范围索引",L"\uE72C",L"F5");
    popup.add(201,L"搜索语法",L"\uE897");
    popup.add(202,L"退出极速搜索",L"\uE711",L"Esc");
    POINT point{pane().area.left+px(10),pane().filterBox.bottom};
    ClientToScreen(hwnd,&point);
    openMenu(std::move(popup),point,Scope);
}

void Window::command(Command action,int index) {
    if (action==TreeOpen) return navigate(tree[index].path);
    if (action==DriveOpen) return navigate(drives[index].path);
    if (action==Place) {
        const size_t id=index;
        return navigate(id<places.size()?places[id].path:pins[id-places.size()]);
    }
    if (action==TreeToggle) return toggleBranch(index);
    if (action==RefreshDrives) return refreshDrives();
    if (action>=ShowTool) return toolCommand(action,index);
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
            start(active);
        }
        break;
    case SwitchTab: if (index<int(p.tabs.size())) selectTab(index); return;
    case Pin: {
        const auto pos=std::find(pins.begin(),pins.end(),t.path);
        if (pos==pins.end()) {
            pins.push_back(t.path);
            saveSettings();
            break;
        }
        pins.erase(pos);
        saveSettings();
        break;
    }
    case SaveSpace:
    case LoadSpace: workspace(action,index);return;
    case Back:
    case Forward: {
        if (action==Back && t.searching()) return navigate(t.path);
        auto& steps=action==Back?t.previous:t.next;
        if (steps.empty()) return;
        auto path=steps.back();
        steps.pop_back();
        (action==Back?t.next:t.previous).push_back(t.path);
        navigate(path,true);
        return;
    }
    case Up:
        if (!t.path.has_relative_path()) return showTool(Tool::Computer);
        return navigate(t.path.parent_path(),false,t.path);
    case Fast: {
        if (t.fast && index==-1) return navigate(t.path);
        if (!t.fast) t.expression=t.filter;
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
        MessageBoxW(hwnd,L"输入后实时匹配文件名。范围可在输入框左侧切换。\n\n"
            L"项目 合同 !备份     同时包含两个词并排除备份\n"
            L"\"项目 报告\"          保留词中的空格\n"
            L"xmht                     按常用汉字拼音首字母匹配项目合同\n"
            L"ext:pdf;zip             仅搜索指定扩展名\n"
            L"size:>100mb          文件大小，可用 <、<=、=、>=、>\n"
            L"dm:today               今天修改的项目\n"
            L"folder:项目             仅文件夹，file: 仅文件\n"
            L"D: 合同                  在已选范围内限定盘符\n"
            L"regex:^报告\\d+        正则表达式\n\n"
            L"按 Esc 返回普通浏览，F5 重建索引。",L"极速搜索",MB_OK);
        return;
    case Reindex:
        p.remember();
        start(active,true);
        SetFocus(p.filter);
        return;
    case Refresh:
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
        taskFrom=taskPart;
        tasks=!tasks;
        play(taskMotion,370);
        layout();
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
    case Hidden:
        hidden=!hidden;
        resetTree();
        saveSettings();
        for (int i=0;i<=int(dual);++i) refresh(i);
        return;
    case Extensions:
        extensions=!extensions;
        saveSettings();
        for (auto& side:panes) InvalidateRect(side.list,nullptr,TRUE);
        return;
    case Compact:
        compact=!compact;
        setFonts();
        layout();
        saveSettings();
        return;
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
        if (t.fast) return navigate(t.path);
        if (t.recursive && p.loading) {p.scan->stopSearch=true;return;}
        if (!t.filter.empty() || t.recursive) return command(ClearFilter);
        if (preview) command(Preview);
        return;
    case NewFile:
    case NewFolder: {
        const bool folder=action==NewFolder;
        const auto name=prompt(hwnd,folder?L"新建文件夹":L"新建文件",folder?L"新建文件夹":L"新建文本文档.txt");
        if (name.empty()) return;
        if (!validName(name)) return showError(hwnd,L"文件名无效。");
        const auto path=t.path/name;
        if (folder && !CreateDirectoryW(path.c_str(),nullptr)) return showError(hwnd,errorText(GetLastError()));
        if (!folder) {
            const auto file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (file==INVALID_HANDLE_VALUE) return showError(hwnd,errorText(GetLastError()));
            CloseHandle(file);
        }
        navigate(t.path,false,path);
        return;
    }
    case Paste: {
        if (!OpenClipboard(hwnd)) return showError(hwnd,L"剪贴板正被占用。");
        auto files=static_cast<HDROP>(GetClipboardData(CF_HDROP));
        const auto effect=GetClipboardData(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
        const auto value=static_cast<const DWORD*>(GlobalLock(effect));
        const bool move=value && (*value&DROPEFFECT_MOVE);
        if (value) GlobalUnlock(effect);
        const auto sources=files?droppedPaths(files):vector<Path>{};
        const auto sequence=GetClipboardSequenceNumber();
        CloseClipboard();
        if (sources.empty()) return showError(hwnd,L"剪贴板中没有可粘贴的文件。");
        queue({move?Cut:Copy,sources,t.path,move?sequence:0});
        return;
    }
    case Undo:
        if (undo.empty() || !applyNames(hwnd,undo.back(),true)) return;
        updateBasket(undo.back(),true);
        undo.pop_back();
        for (int i=0;i<=int(dual);++i) refresh(i);
        return;
    default: {
        const auto paths=p.selected();
        if (paths.empty()) return;
        const auto& first=paths.front();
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
            const bool folder=p.visible[ListView_GetNextItem(p.list,-1,LVNI_SELECTED)]->directory();
            const auto name=folder?first.filename():first.stem();
            const auto target=first.parent_path()/(paths.size()==1?name.native()+L".zip":L"压缩文件.zip");
            return queue({CompressZip,paths,target});
        }
        if (action==Copy || action==Cut || action==CopyPath) return clipboard(hwnd,action,paths);
        if (action==Rename) {
            Changes changes;
            editing=true;
            const bool accepted=editNames(hwnd,paths,changes);
            editing=false;
            if (!accepted || !applyNames(hwnd,changes,false)) return;
            t.selection.clear();
            t.top.clear();
            for (const auto& row:changes) t.selection.insert(row.after.native());
            updateBasket(changes,false);
            undo.push_back(std::move(changes));
            start(active);
            return;
        }
        if (action==Recycle) {
            const auto question=L"将选中的 "+to_wstring(paths.size())+L" 项移入回收站？";
            if (MessageBoxW(hwnd,question.c_str(),L"移入回收站",MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)==IDYES)
                queue({Recycle,paths,{}});
            return;
        }
        if (dual && (action==CopyAcross || action==MoveAcross)) {
            const auto target=panes[1-active].current().path;
            const auto question=to_wstring(paths.size())+L" 项将"+(action==CopyAcross?L"复制":L"移动")+L"到\n"+target.wstring();
            if (MessageBoxW(hwnd,question.c_str(),L"确认目标目录",MB_OKCANCEL)==IDOK)
                queue({action==CopyAcross?Copy:Cut,paths,target});
        }
        return;
    }
    }
    InvalidateRect(hwnd,nullptr,FALSE);
}


bool Window::key(MSG& msg) {
    if (popupMenu) return menuKey(msg.wParam);
    const bool ctrl=GetKeyState(VK_CONTROL)<0, shift=GetKeyState(VK_SHIFT)<0, alt=GetKeyState(VK_MENU)<0;
    const auto key=msg.wParam;
    if (ctrl && key=='B') {
        if (!shift) showTool(Tool::Basket);
        if (shift && tool==Tool::Browse) command(AddBasket);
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
        if (key==VK_ESCAPE) {showTool(Tool::Browse);return true;}
        if (key==VK_F5) {command(ScanAgain);return true;}
        if (key==VK_RETURN) {command(tool==Tool::Space?SpaceDrill:LocateItem);return true;}
        if (key==VK_DELETE && tool==Tool::Basket) {command(RemoveBasket);return true;}
        if (key==VK_F2 && tool==Tool::Basket) {command(BasketRename);return true;}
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
    if (ctrl && key=='L') {focusEdit(p.address);return true;}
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
    if (ctrl && key=='F' && !shift) {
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
            if (!p.visible.empty()) ListView_SetItemState(p.list,0,LVIS_FOCUSED|LVIS_SELECTED,LVIS_FOCUSED|LVIS_SELECTED);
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
        case 'Z': command(Undo);return true;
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
    case VK_BACK: command(Up);return true;
    case VK_DELETE: command(Recycle);return true;
    case VK_TAB:
        if (dual) {focus(1-active);return true;}
        focusEdit(p.address);
        return true;
    }
    return false;
}
