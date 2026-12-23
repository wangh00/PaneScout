#include "glass.h"
#include <wrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <unordered_map>

namespace {
constexpr LPCWSTR titles[]{L"PaneScout",L"暂存篮",L"目录对比",L"空间分析",L"此电脑"};
constexpr LPCWSTR differences[]{L"相同",L"仅左侧",L"仅右侧",L"内容不同",L"类型不同",L"无法读取"};
constexpr LPCWSTR columns[][4]{
    {},{L"名称",L"类型",L"大小",L"所在目录"},
    {L"相对路径",L"对比结果",L"左侧大小",L"右侧大小"},
    {L"名称",L"文件数",L"逻辑大小",L"目录占比"}
};

}

Path chooseFolder(HWND owner,LPCWSTR title,const Path& initial) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> dialog;
    auto hr=CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(hr)) {
        dialog->SetTitle(title);
        hr=dialog->SetOptions(FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT);
    }
    if (SUCCEEDED(hr) && !initial.empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(),nullptr,IID_PPV_ARGS(&folder))))
            dialog->SetFolder(folder.Get());
    }
    if (SUCCEEDED(hr)) hr=dialog->Show(owner);
    if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    ComPtr<IShellItem> item;
    if (SUCCEEDED(hr)) hr=dialog->GetResult(&item);
    PWSTR path{};
    if (SUCCEEDED(hr)) hr=item->GetDisplayName(SIGDN_FILESYSPATH,&path);
    if (FAILED(hr)) {
        showError(owner,errorText(hr));
        return {};
    }
    Path result=path;
    CoTaskMemFree(path);
    return result;
}

namespace {
wstring percent(Bytes part,Bytes total) {
    if (!part || !total) return L"0%";
    const int tenth=int(1000.*part/total+.5);
    if (!tenth) return L"<0.1%";
    return to_wstring(tenth/10)+L"."+to_wstring(tenth%10)+L"%";
}
}

void Window::hint(Command action) {
    SendMessageW(tooltips,TTM_POP,0,0);
    switch (action) {
    case TreeOpen: tip=tree[hits[hover].index].path.native(); break;
    case DriveOpen: tip=drives[hits[hover].index].path.native(); break;
    case Cut: tip=L"剪切  Ctrl+X"; break;
    case Copy: tip=L"复制  Ctrl+C"; break;
    case Paste: tip=L"粘贴  Ctrl+V"; break;
    case Rename: tip=L"重命名  F2"; break;
    case Recycle: tip=L"移入回收站  Delete"; break;
    case More: tip=L"更多操作"; break;
    case AddBasket: tip=L"加入暂存篮  Ctrl+Shift+B"; break;
    case NewFolder: tip=L"新建文件夹  Ctrl+Shift+N"; break;
    case Preview: tip=L"预览"; break;
    case Dual: tip=L"双栏"; break;
    case Tasks: tip=L"文件任务"; break;
    case Fast: tip=L"极速搜索  Ctrl+K"; break;
    case Search: tip=L"搜索子目录  Ctrl+Shift+F"; break;
    case Pin: tip=L"固定或取消固定"; break;
    case PickRoot: tip=report->root.native(); break;
    case PickRight: tip=report->right.native(); break;
    case ClearBasket: tip=L"只移除暂存记录，保留原文件"; break;
    default: tip.clear();
    }
}

void Window::showTool(Tool next) {
    if (tool==next) return;
    Path right;
    if (next==Tool::Compare) {
        right=dual?panes[1].current().path:chooseFolder(hwnd,L"选择右侧对比目录");
        if (right.empty()) return;
    }
    if (tool==Tool::Browse) {
        for (int i=0;i<=int(dual);++i) {
            panes[i].remember();
            panes[i].stop();
            KillTimer(hwnd,10+i);
        }
        KillTimer(hwnd,20);
        detail.reset();
    }
    previousHover=-1;
    hover=-1;
    hits.clear();
    hint(ShowTool);
    tool=next;
    reportFilter=0;
    filterFrom=0;
    if (tool==Tool::Browse || tool==Tool::Computer) {
        KillTimer(hwnd,30);
        scanning=false;
        if (report) report->cancelled=true;
        ListView_SetItemCount(results,0);
        rowIndex.clear();
        report.reset();
        if (tool==Tool::Computer) {
            SetWindowTextW(hwnd,L"此电脑  —  PaneScout");
            computerScroll=0;
            refreshDrives();
            layout();
            SetFocus(hwnd);
            return;
        }
        layout();
        for (int i=0;i<=int(dual);++i) {
            panes[i].entering=true;
            start(i);
        }
        focus(active);
        return;
    }
    SetWindowTextW(hwnd,(wstring(titles[int(tool)])+L"  —  PaneScout").c_str());
    const auto& root=tool==Tool::Compare?panes[0].current().path:tab().path;
    beginReport(root,right);
    layout();
    SetFocus(results);
}

void Window::beginReport(Path root,Path right) {
    if (report) report->cancelled=true;
    ListView_SetItemCount(results,0);
    rowIndex.clear();
    report=std::make_shared<Analysis>();
    report->tool=tool;
    report->root=std::move(root);
    report->right=std::move(right);
    report->hidden=hidden;
    if (tool==Tool::Basket) {
        report->rows.reserve(basket.size());
        for (const auto& path:basket) report->rows.push_back({path});
    }
    scanning=true;
    largest.clear();
    activeFolders.clear();
    countedFolders=totalFolders=0;
    scanStarted=GetTickCount64();
    std::thread(&Analysis::run,report).detach();
    SetTimer(hwnd,30,100,nullptr);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::displayRows() {
    ListView_SetItemCount(results,0);
    rowIndex.clear();
    for (size_t i=0;i<report->rows.size();++i) {
        const auto diff=report->rows[i].difference;
        if (reportFilter==1 && diff==Difference::Equal) continue;
        if (reportFilter==2 && diff!=Difference::Left) continue;
        if (reportFilter==3 && diff!=Difference::Right) continue;
        if (reportFilter==4 && diff!=Difference::Equal) continue;
        rowIndex.push_back(i);
    }
    if (!rowIndex.empty()) enterList(results);
    ListView_SetItemCount(results,int(rowIndex.size()));
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::updateSpace() {
    auto& job=*report;
    const bool finished=job.ready || job.cancelled;
    SpaceBatch batch;
    {
        std::lock_guard guard(job.batchLock);
        std::swap(batch,job.pending);
    }
    const bool first=rowIndex.empty();
    const bool startGraph=job.total==0;
    job.skipped+=batch.skipped;
    for (auto& row:batch.added) {
        if (row.directory()) ++totalFolders;
        job.files+=row.count;
        job.total+=row.size;
        rowIndex.push_back(job.rows.size());
        job.rows.push_back(std::move(row));
    }
    for (const auto& change:batch.changes) {
        auto& row=job.rows[change.index];
        job.total+=change.bytes-row.size;
        job.files+=change.files-row.count;
        if (row.state==SizeState::Pending) activeFolders.push_back(change.index);
        row.size=change.bytes;
        row.count=change.files;
        row.state=change.state;
        if (change.state==SizeState::Counting) continue;
        std::erase(activeFolders,change.index);
        ++countedFolders;
        job.skipped+=change.skipped;
    }
    const auto bigger=[&](size_t a,size_t b) {
        if (job.rows[a].size!=job.rows[b].size) return job.rows[a].size>job.rows[b].size;
        return job.rows[a].path<job.rows[b].path;
    };
    if (finished) {
        KillTimer(hwnd,30);
        scanning=false;
        // 扫描过程中行位置保持稳定，排序后按原始行号恢复选择。
        std::unordered_set<size_t> selected;
        for (int i=ListView_GetNextItem(results,-1,LVNI_SELECTED);i>=0;i=ListView_GetNextItem(results,i,LVNI_SELECTED))
            selected.insert(rowIndex[i]);
        const int focus=ListView_GetNextItem(results,-1,LVNI_FOCUSED);
        const size_t focused=focus<0?SIZE_MAX:rowIndex[focus];
        ListView_SetItemState(results,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
        std::sort(rowIndex.begin(),rowIndex.end(),bigger);
        ListView_SetItemCountEx(results,int(rowIndex.size()),LVSICF_NOSCROLL);
        if (!selected.empty() || focus>=0) {
            for (int i=0;i<int(rowIndex.size());++i) {
                const UINT state=(selected.contains(rowIndex[i])?LVIS_SELECTED:0) |
                                 (rowIndex[i]==focused?LVIS_FOCUSED:0);
                if (state) ListView_SetItemState(results,i,state,state);
                if (state&LVIS_FOCUSED) ListView_EnsureVisible(results,i,FALSE);
            }
        }
    }
    if (!finished && !batch.added.empty())
        ListView_SetItemCountEx(results,int(rowIndex.size()),LVSICF_NOSCROLL);
    if (finished || !batch.changes.empty() || !batch.added.empty()) {
        largest.resize(std::min<size_t>(5,rowIndex.size()));
        if (finished) std::copy_n(rowIndex.begin(),largest.size(),largest.begin());
        if (!finished) std::partial_sort_copy(rowIndex.begin(),rowIndex.end(),largest.begin(),largest.end(),bigger);
        InvalidateRect(results,nullptr,FALSE);
    }
    if (first && !rowIndex.empty() && finished) enterList(results);
    if (startGraph && job.total) play(graphMotion,370);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::layoutTool() {
    if (tool==Tool::Computer) {
        ShowWindow(results,SW_HIDE);
        return;
    }
    reportY=px(tool==Tool::Space?304:tool==Tool::Basket?152:198);
    const int width=content.right-content.left-px(32);
    MoveWindow(results,content.left+px(16),reportY,width,content.bottom-reportY,TRUE);
    const int available=width-px(20);
    const bool stats=tool==Tool::Compare || tool==Tool::Space;
    const int last=stats?px(110):std::max(px(132),available*40/100);
    const int sizes[]{available-last-px(202),px(98),px(104),last};
    for (int i=0;i<4;++i) {
        LVCOLUMNW col{LVCF_TEXT|LVCF_WIDTH};
        col.pszText=const_cast<LPWSTR>(columns[int(tool)][i]);
        col.cx=sizes[i];
        ListView_SetColumn(results,i,&col);
    }
    ShowWindow(results,SW_SHOWNA);
}


void Window::drawTool(HDC dc) {
    const int left=content.left+px(16), right=content.right-px(16);
    const int width=right-left;
    glass(dc,{left,px(10),left+px(116),px(48)},Material::Glass);
    button(dc,{left,px(10),left+px(116),px(48)},ShowTool,active,0,L"\uE72B",L"返回文件");
    const int edge=content.right-px(142);
    label(dc,{left+px(130),0,edge-px(116),px(58)},titles[int(tool)],titleFont,ink);
    if (tool==Tool::Computer) {
        button(dc,{edge-px(108),px(10),edge,px(48)},RefreshDrives,active,0,L"\uE72C",L"刷新");
        return drawComputer(dc);
    }
    const auto& job=*report;
    const auto selected=ListView_GetSelectedCount(results);
    const auto scanLabel=tool==Tool::Basket?L"刷新":L"重新扫描";
    button(dc,{edge-px(108),px(10),edge,px(48)},scanning?CancelScan:ScanAgain,active,0,
           scanning?L"\uE711":L"\uE72C",scanning?L"停止":scanLabel);
    int y=px(66);
    if (tool!=Tool::Basket) {
        const bool compare=tool==Tool::Compare;
        const int mid=left+width/2;
        const int pathEnd=compare?mid-px(4):right;
        button(dc,{left,y,pathEnd,y+px(38)},PickRoot,active,0,L"\uE8B7",
            (compare?L"左    ":L"")+job.root.wstring());
        if (compare) button(dc,{mid+px(4),y,right,y+px(38)},PickRight,active,0,L"\uE8B7",L"右    "+job.right.wstring());
        y=px(122);
    }
    int x=left;
    const auto action=[&](Command cmd,LPCWSTR name,int size,bool enabled) {
        button(dc,{x,y,x+px(size),y+px(34)},cmd,active,0,L"",name,false,enabled);
        x+=px(size+8);
    };
    const bool ready=!scanning && !job.cancelled && job.issue.empty();
    if (tool==Tool::Basket) {
        action(BasketCopy,L"复制到…",78,selected);
        action(BasketMove,L"移动到…",78,selected);
        action(BasketRename,L"重命名",70,selected);
        action(LocateItem,L"定位",58,selected==1);
        action(RemoveBasket,L"移出",58,selected);
        action(ClearBasket,L"清空",58,!basket.empty());
    }
    if (tool==Tool::Compare) {
        const bool wide=width>=px(640);
        const int slot=px(wide?72:58);
        glass(dc,{x,y,x+slot*5,y+px(34)},Material::Input);
        const int position=x+int(slot*(filterFrom+(reportFilter-filterFrom)*filterMotion.value));
        glass(dc,{position,y,position+slot,y+px(34)},Material::Active);
        int i=0;
        for (auto name:{L"全部",L"差异",L"仅左侧",L"仅右侧",L"相同"}) {
            button(dc,{x,y,x+slot,y+px(34)},FilterReport,active,i,L"",name,i==reportFilter,ready);
            x+=slot;
            ++i;
        }
        x+=px(10);
        const auto row=selected==1?&job.rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]]:nullptr;
        action(LocateItem,L"定位左侧",84,row && !row->path.empty());
        action(LocateRight,L"定位右侧",84,row && !row->other.empty());
    }
    if (tool==Tool::Space) {
        action(SpaceUp,L"上一级",82,job.root.has_relative_path());
        action(SpaceDrill,L"进入目录",90,selected==1 && job.rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]].directory());
        action(LocateItem,L"定位",64,selected==1);
    }
    wstring status;
    if (scanning) {
        status=job.cancelled?L"正在停止…":L"已扫描 "+to_wstring(job.scanned.load())+L" 项";
        if (job.checked) status+=L"    校验 "+to_wstring(job.checked.load())+L" 个文件";
    }
    if (!scanning && job.cancelled) status=L"扫描已停止";
    if (!scanning && !job.cancelled && !job.issue.empty()) status=job.issue;
    if (ready) {
        if (tool==Tool::Basket) status=basket.empty()?L"从文件列表按 Ctrl+Shift+B 加入，或将文件拖到这里":
            L"共 "+to_wstring(basket.size())+L" 项    选中后操作，Ctrl+A 全选";
        if (tool==Tool::Compare) status=to_wstring(job.differences)+L" 项差异    "+
            to_wstring(job.rows.size()-job.differences)+L" 个相同文件";
        if (job.skipped) status+=L"    跳过或不可读 "+to_wstring(job.skipped)+L" 项";
    }
    const bool spaceChart=tool==Tool::Space && (scanning || job.cancelled || job.issue.empty());
    if (spaceChart) {
        const DWORD colors[]{0xff171717,0xff474747,0xff717171,0xff949494,0xffb4b4b4,0xffd6d6d6};
        const int top=px(172), size=px(96);
        const int n=int(largest.size());
        const int graphX=left+px(118);
        const int step=(right-graphX)/2;
        float angle=-90.f;
        Bytes remaining=job.total;
        for (int i=0;i<=n;++i) {
            const auto bytes=i==n?remaining:job.rows[largest[i]].size;
            if (!bytes) break;
            const auto sweep=float(360.*bytes/job.total);
            const int colX=graphX+i%2*step, rowY=top+i/2*px(32);
            const Gdiplus::Color color(colors[i]);
            {
                Gdiplus::Graphics g(dc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                Gdiplus::Pen pen(color,float(px(15)));
                const float visible=std::clamp(360.f*graphMotion.value-90.f-angle,0.f,sweep);
                g.DrawArc(&pen,left+px(8),top+px(8),size-px(16),size-px(16),angle,visible);
                Gdiplus::SolidBrush dot(color);
                g.FillEllipse(&dot,colX,rowY+px(11),px(10),px(10));
            }
            angle+=sweep;
            remaining-=bytes;
            label(dc,{colX+px(18),rowY,colX+step-px(66),rowY+px(32)},
                i==n?L"其他":job.rows[largest[i]].path.filename().wstring(),font,ink);
            label(dc,{colX+step-px(66),rowY,colX+step-px(12),rowY+px(32)},percent(bytes,job.total),captionFont,muted,DT_RIGHT);
        }
        if (job.total) label(dc,{left,top,left+size,top+size},formatSize(job.total),captionFont,ink,DT_CENTER);
        if (!job.total) {
            const auto message=scanning?L"正在统计文件夹大小…":job.cancelled?L"扫描已停止":L"未统计到占用空间的文件";
            label(dc,{left,top,right,top+size},message,font,muted,DT_CENTER);
        }
        if (scanning || job.cancelled) {
            const auto state=scanning?L"扫描中 · 暂计 ":L"已停止 · 暂计 ";
            status=state+formatSize(job.total)+L"    "+to_wstring(job.files)+L" 个文件    "+
                to_wstring(countedFolders)+L" / "+to_wstring(totalFolders)+L" 个一级目录已统计";
            if (scanning) status+=L"    "+to_wstring((GetTickCount64()-scanStarted)/1000)+L" 秒";
            wstring current;
            for (const auto i:activeFolders) {
                if (!current.empty()) current+=L"、";
                current+=job.rows[i].path.filename().wstring();
            }
            const auto note=job.cancelled?L"仅显示已统计的部分，重新扫描可更新结果":
                L"已扫描 "+to_wstring(job.scanned.load())+L" 项    正在统计  "+(current.empty()?job.root.wstring():current);
            label(dc,{left,top+size,right,reportY},note,captionFont,muted);
        }
        if (ready) status=L"目录合计 "+formatSize(job.total)+L"    "+to_wstring(job.files)+L" 个文件"+status;
        if (ready && job.capacity) label(dc,{x,y,right,y+px(34)},L"磁盘可用 "+formatSize(job.free)+L" / "+formatSize(job.capacity),captionFont,muted,DT_RIGHT);
    }
    if (!spaceChart)
        label(dc,{left,y+px(36),right,reportY},status,font,muted);
    fill(dc,{content.left,content.bottom,content.right,content.bottom+1},line);
    const auto footer=spaceChart?status:to_wstring(rowIndex.size())+L" 项    已选 "+to_wstring(selected)+L" 项";
    label(dc,{left,content.bottom,right,content.bottom+px(32)},footer,captionFont,muted);
}

LRESULT Window::toolNotify(NMHDR* header) {
    if (header->code==NM_CUSTOMDRAW) {
        auto& draw=*reinterpret_cast<NMLVCUSTOMDRAW*>(header);
        const auto result=styleRows(draw);
        if (draw.nmcd.dwDrawStage==(CDDS_SUBITEM|CDDS_ITEMPREPAINT) && draw.iSubItem==1) {
            const auto& row=report->rows[rowIndex[draw.nmcd.dwItemSpec]];
            if (row.difference!=Difference::Equal) draw.clrText=ink;
        }
        return result;
    }
    if (header->code==LVN_ITEMCHANGED || header->code==LVN_ODSTATECHANGED) InvalidateRect(hwnd,nullptr,FALSE);
    if (header->code==NM_DBLCLK && reinterpret_cast<NMITEMACTIVATE*>(header)->iItem>=0)
        toolCommand(tool==Tool::Space?SpaceDrill:LocateItem,0);
    if (header->code!=LVN_GETDISPINFOW) return 0;
    auto& item=reinterpret_cast<NMLVDISPINFOW*>(header)->item;
    const auto& row=report->rows[rowIndex[item.iItem]];
    const auto& path=row.path.empty()?row.other:row.path;
    if (item.mask&LVIF_IMAGE) item.iImage=row.directory()?0:fileImage(PathFindExtensionW(path.c_str()));
    if (!(item.mask&LVIF_TEXT)) return 0;
    wstring value;
    const bool waiting=row.state==SizeState::Pending;
    const bool measuring=row.state==SizeState::Counting;
    switch (item.iSubItem) {
    case 0:
        value=tool==Tool::Compare?path.lexically_relative(row.path.empty()?report->right:report->root).wstring():
            path.has_filename()?path.filename().wstring():path.native();
        break;
    case 1:
        if (tool==Tool::Compare) value=differences[int(row.difference)];
        if (tool==Tool::Basket) value=row.difference==Difference::Unreadable?L"不可用":row.directory()?L"文件夹":L"文件";
        if (tool==Tool::Space) {
            value=to_wstring(row.count);
            if (waiting) value=L"待统计";
            if (measuring) value=scanning?L"统计中":L"已停止";
            if (row.state==SizeState::Partial) value+=L"（部分）";
        }
        break;
    case 2:
        if (row.path.empty() || (tool==Tool::Basket && row.difference==Difference::Unreadable)) break;
        value=row.directory() && tool!=Tool::Space?L"文件夹":formatSize(row.size);
        if (measuring) value=row.size?L"≥ "+value:L"—";
        if (waiting) value=L"—";
        break;
    case 3:
        if (tool==Tool::Space) value=waiting || (measuring && !row.size)?L"—":percent(row.size,report->total);
        if (tool==Tool::Basket) value=path.parent_path().wstring();
        if (tool==Tool::Compare && !row.other.empty()) {
            const bool dir=row.difference==Difference::Type?!row.directory():row.directory();
            value=dir?L"文件夹":formatSize(row.second);
        }
        break;
    }
    lstrcpynW(item.pszText,value.c_str(),item.cchTextMax);
    return 0;
}


vector<Path> Window::toolSelection(bool right) const {
    vector<Path> paths;
    for (int i=ListView_GetNextItem(results,-1,LVNI_SELECTED);i>=0;i=ListView_GetNextItem(results,i,LVNI_SELECTED)) {
        const auto& row=report->rows[rowIndex[i]];
        paths.push_back(right || row.path.empty()?row.other:row.path);
    }
    return paths;
}

void Window::addBasket(const vector<Path>& paths) {
    std::unordered_set<wstring> seen;
    for (const auto& path:basket) seen.insert(lower(path.native()));
    for (const auto& path:paths)
        if (seen.insert(lower(path.native())).second) basket.push_back(path);
    if (tool==Tool::Basket) beginReport(tab().path);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::updateBasket(const Changes& changes,bool reverse) {
    if (basket.empty()) return;
    std::unordered_map<wstring,Path> moved;
    for (const auto& change:changes) {
        const auto& from=reverse?change.after:change.before;
        moved.emplace(lower(from.native()),reverse?change.before:change.after);
    }
    for (auto& path:basket) {
        Path parent=path;
        while (parent.has_relative_path()) {
            const auto found=moved.find(lower(parent.native()));
            if (found!=moved.end()) {
                path=parent==path?found->second:found->second/path.lexically_relative(parent);
                break;
            }
            parent=parent.parent_path();
        }
    }
    std::unordered_set<wstring> seen;
    std::erase_if(basket,[&](const Path& path){return !seen.insert(lower(path.native())).second;});
    if (tool==Tool::Basket) beginReport(tab().path);
}

void Window::toolCommand(Command action,int index) {
    if (action==ShowTool) return showTool(Tool(index));
    if (action==AddBasket) return addBasket(pane().selected());
    if (action==PickRoot || action==PickRight) {
        const auto path=chooseFolder(hwnd,action==PickRight?L"选择右侧目录":L"选择扫描目录");
        if (path.empty()) return;
        return beginReport(action==PickRoot?path:report->root,action==PickRight?path:report->right);
    }
    if (action==ScanAgain) return beginReport(report->root,report->right);
    if (action==CancelScan) {
        if (!scanning) return;
        if (tool==Tool::Space && report->ready) return updateSpace();
        report->cancelled=true;
        if (tool==Tool::Space) updateSpace();
        return;
    }
    if (action==SpaceUp) return beginReport(report->root.parent_path());
    if (action==FilterReport) {
        if (scanning) return;
        filterFrom+=(reportFilter-filterFrom)*filterMotion.value;
        reportFilter=index;
        play(filterMotion,400);
        return displayRows();
    }
    if (action==ClearBasket) {
        basket.clear();
        return beginReport(tab().path);
    }
    auto paths=toolSelection(action==LocateRight);
    if (paths.empty()) return;
    if (action==SpaceDrill && report->rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]].directory())
        return beginReport(paths.front());
    if (action==LocateItem || action==LocateRight || action==SpaceDrill) {
        const bool compare=tool==Tool::Compare && dual;
        const auto& path=paths.front();
        const bool right=compare && path==report->rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]].other;
        showTool(Tool::Browse);
        if (compare) focus(int(right));
        return navigate(path.parent_path(),false,path);
    }
    if (action==RemoveBasket) {
        const std::unordered_set<Path> selected(paths.begin(),paths.end());
        std::erase_if(basket,[&](const Path& path){return selected.contains(path);});
        return beginReport(tab().path);
    }
    if (action==BasketRename) {
        Changes changes;
        editing=true;
        const bool accepted=editNames(hwnd,paths,changes);
        editing=false;
        if (!accepted || !applyNames(hwnd,changes,false)) return;
        updateBasket(changes,false);
        undo.push_back(std::move(changes));
        return;
    }
    if (action==BasketCopy || action==BasketMove) {
        const auto target=chooseFolder(hwnd,action==BasketMove?L"移动所选项目到":L"复制所选项目到");
        if (target.empty()) return;
        if (action==BasketMove && MessageBoxW(hwnd,(L"将 "+to_wstring(paths.size())+L" 项移动到\n"+
            target.wstring()+L"？").c_str(),L"移动文件",MB_OKCANCEL|MB_ICONQUESTION)!=IDOK) return;
        tasks=true;
        showTool(Tool::Browse);
        queue({action==BasketMove?Cut:Copy,std::move(paths),target});
    }
}
