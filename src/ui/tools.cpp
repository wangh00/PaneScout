#include "glass.h"
#include <wrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <unordered_map>

namespace {
constexpr Text titles[]{Text::App,Text::Basket,Text::Compare,Text::Space,Text::Computer,Text::Tags};
constexpr Text differences[]{Text::Equal,Text::LeftOnly,Text::RightOnly,Text::ContentDiff,Text::TypeDiff,Text::Unreadable};
constexpr Text columns[][4]{
    {},{Text::Name,Text::Type,Text::Size,Text::ParentFolder},
    {Text::RelativePath,Text::Comparison,Text::LeftSize,Text::RightSize},
    {Text::Name,Text::Files,Text::LogicalSize,Text::Share}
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
    case Cut: tip=tr(Text::CutTip); break;
    case Copy: tip=tr(Text::CopyTip); break;
    case Paste: tip=tr(Text::PasteTip); break;
    case Rename: tip=tr(Text::RenameTip); break;
    case Recycle: tip=tr(Text::RecycleTip); break;
    case Settings: tip=wstring(tr(Text::Settings))+L"  Ctrl+,"; break;
    case More: tip=tr(Text::More); break;
    case AddBasket: tip=tr(Text::BasketTip); break;
    case NewFolder: tip=tr(Text::NewFolderTip); break;
    case Preview: tip=tr(Text::Preview); break;
    case Dual: tip=tr(Text::Split); break;
    case Tasks: tip=tr(Text::FileTasks); break;
    case Fast: tip=tr(Text::FastTip); break;
    case Search: tip=tr(Text::SearchTip); break;
    case Pin: tip=tr(Text::PinTip); break;
    case PickRoot: tip=report->root.native(); break;
    case PickRight: tip=report->right.native(); break;
    case ClearBasket: tip=tr(Text::RemoveTip); break;
    default: tip.clear();
    }
}

void Window::showTool(Tool next) {
    if (tool==next) return;
    Path right;
    if (next==Tool::Compare) {
        right=dual?panes[1].current().path:chooseFolder(hwnd,tr(Text::RightPrompt));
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
    if (tool==Tool::Tags) {
        for (const auto& [path,mask]:tags)
            if (tagFilter==allTags || (mask&(1u<<tagFilter))) report->rows.push_back({path});
    }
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
        if (sizeMode!=SizeMode::Off && !job.cancelled)
            folderSizes.remember(row.path,{row.size,GetTickCount64(),job.hidden,row.state==SizeState::Partial});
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
    const auto title=wstring(tr(titles[int(tool)]))+L"  —  PaneScout";
    if (controlText(hwnd)!=title) SetWindowTextW(hwnd,title.c_str());
    if (tool==Tool::Computer) {
        ShowWindow(results,SW_HIDE);
        return;
    }
    reportY=px(tool==Tool::Space?304:tool==Tool::Basket?152:198);
    if (tool==Tool::Tags) reportY=px(132);
    const int width=content.right-content.left-px(32);
    MoveWindow(results,content.left+px(16),reportY,width,content.bottom-reportY,TRUE);
    const int available=width-px(20);
    const bool stats=tool==Tool::Compare || tool==Tool::Space;
    const int last=stats?px(110):std::max(px(132),available*40/100);
    const int sizes[]{available-last-px(202),px(98),px(104),last};
    for (int i=0;i<4;++i) {
        LVCOLUMNW col{LVCF_TEXT|LVCF_WIDTH};
        col.pszText=const_cast<LPWSTR>(tr(columns[int(tool==Tool::Tags?Tool::Basket:tool)][i]));
        col.cx=sizes[i];
        ListView_SetColumn(results,i,&col);
    }
    ShowWindow(results,SW_SHOWNA);
}


void Window::drawTool(HDC dc) {
    const int left=content.left+px(16), right=content.right-px(16);
    const int width=right-left;
    glass(dc,{left,px(10),left+px(116),px(48)},Material::Glass);
    button(dc,{left,px(10),left+px(116),px(48)},ShowTool,active,0,L"\uE72B",tr(Text::BackToFiles));
    const int edge=content.right-px(142);
    const bool tagged=tool==Tool::Tags;
    const bool collection=tagged || tool==Tool::Basket;
    const bool colored=tagged && tagFilter!=allTags;
    if (colored) tagDot(dc,left+px(140),px(29),px(18),tagFilter);
    label(dc,{left+px(colored?158:130),0,edge-px(116),px(58)},tr(tagged?tagNames[tagFilter]:titles[int(tool)]),titleFont,ink);
    if (tool==Tool::Computer) {
        button(dc,{edge-px(108),px(10),edge,px(48)},RefreshDrives,active,0,L"\uE72C",tr(Text::Refresh));
        return drawComputer(dc);
    }
    const auto& job=*report;
    const auto selected=ListView_GetSelectedCount(results);
    const auto scanLabel=collection?tr(Text::Refresh):tr(Text::Rescan);
    button(dc,{edge-px(108),px(10),edge,px(48)},scanning?CancelScan:ScanAgain,active,0,
           scanning?L"\uE711":L"\uE72C",scanning?tr(Text::Stop):scanLabel);
    int y=px(66);
    if (!collection) {
        const bool compare=tool==Tool::Compare;
        const int mid=left+width/2;
        const int pathEnd=compare?mid-px(4):right;
        button(dc,{left,y,pathEnd,y+px(38)},PickRoot,active,0,L"\uE8B7",
            (compare?tr(Text::Left):L"")+job.root.wstring());
        if (compare) button(dc,{mid+px(4),y,right,y+px(38)},PickRight,active,0,L"\uE8B7",tr(Text::Right)+job.right.wstring());
        y=px(122);
    }
    int x=left;
    const auto action=[&](Command cmd,LPCWSTR name,int size,bool enabled) {
        button(dc,{x,y,x+px(size),y+px(34)},cmd,active,0,L"",name,false,enabled);
        x+=px(size+8);
    };
    const bool ready=!scanning && !job.cancelled && job.issue.empty();
    if (tagged) {
        action(OpenTagged,tr(Text::Open),82,selected==1);
        action(LocateItem,tr(Text::Reveal),148,selected==1);
        action(EditTags,tr(Text::EditTags),110,selected);
        action(RemoveTag,tr(colored?Text::RemoveTag:Text::ClearTags),118,selected);
    }
    if (tool==Tool::Basket) {
        action(BasketCopy,tr(Text::CopyTo),94,selected);
        action(BasketMove,tr(Text::MoveTo),94,selected);
        action(BasketRename,tr(Text::Rename),80,selected);
        action(LocateItem,tr(Text::Locate),68,selected==1);
        action(RemoveBasket,tr(Text::Remove),84,selected);
        action(ClearBasket,tr(Text::Clear),60,!basket.empty());
    }
    if (tool==Tool::Compare) {
        const bool wide=width>=px(640);
        const int slot=px(wide?86:67);
        glass(dc,{x,y,x+slot*5,y+px(34)},Material::Input);
        const int position=x+int(slot*(filterFrom+(reportFilter-filterFrom)*filterMotion.value));
        glass(dc,{position,y,position+slot,y+px(34)},Material::Active);
        int i=0;
        for (auto name:{tr(Text::All),tr(Text::Changed),tr(Text::LeftOnly),tr(Text::RightOnly),tr(Text::Equal)}) {
            button(dc,{x,y,x+slot,y+px(34)},FilterReport,active,i,L"",name,i==reportFilter,ready);
            x+=slot;
            ++i;
        }
        x+=px(10);
        const auto row=selected==1?&job.rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]]:nullptr;
        action(LocateItem,tr(Text::LocateLeft),wide?84:75,row && !row->path.empty());
        action(LocateRight,tr(Text::LocateRight),wide?84:75,row && !row->other.empty());
    }
    if (tool==Tool::Space) {
        action(SpaceUp,tr(Text::Up),82,job.root.has_relative_path());
        action(SpaceDrill,tr(Text::Enter),90,selected==1 && job.rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]].directory());
        action(LocateItem,tr(Text::Locate),64,selected==1);
    }
    wstring status;
    if (scanning) {
        status=job.cancelled?tr(Text::Stopping):tr(Text::Scanned)+to_wstring(job.scanned.load())+tr(Text::Items);
        if (job.checked) status+=tr(Text::Verifying)+to_wstring(job.checked.load())+tr(Text::FileCount);
    }
    if (!scanning && job.cancelled) status=tr(Text::ScanStopped);
    if (!scanning && !job.cancelled && !job.issue.empty()) status=job.issue;
    if (ready) {
        if (tagged && rowIndex.empty()) status=tr(Text::TagsEmpty);
        if (tool==Tool::Basket) status=basket.empty()?tr(Text::BasketEmpty):
            tr(Text::Total)+to_wstring(basket.size())+tr(Text::BasketSummary);
        if (tool==Tool::Compare) status=to_wstring(job.differences)+tr(Text::DiffCount)+
            to_wstring(job.rows.size()-job.differences)+tr(Text::SameCount);
        if (job.skipped) status+=tr(Text::SkippedCount)+to_wstring(job.skipped)+tr(Text::Items);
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
                i==n?tr(Text::Other):job.rows[largest[i]].path.filename().wstring(),font,ink);
            label(dc,{colX+step-px(66),rowY,colX+step-px(12),rowY+px(32)},percent(bytes,job.total),captionFont,muted,DT_RIGHT);
        }
        if (job.total) label(dc,{left,top,left+size,top+size},formatSize(job.total),captionFont,ink,DT_CENTER);
        if (!job.total) {
            const auto message=scanning?tr(Text::Measuring):job.cancelled?tr(Text::ScanStopped):tr(Text::NoUsage);
            label(dc,{left,top,right,top+size},message,font,muted,DT_CENTER);
        }
        if (scanning || job.cancelled) {
            const auto state=scanning?tr(Text::Scanning):tr(Text::StoppedTotal);
            status=state+formatSize(job.total)+L"    "+to_wstring(job.files)+tr(Text::FilesSpace)+
                to_wstring(countedFolders)+L" / "+to_wstring(totalFolders)+tr(Text::FoldersDone);
            if (scanning) status+=L"    "+to_wstring((GetTickCount64()-scanStarted)/1000)+tr(Text::Seconds);
            wstring current;
            for (const auto i:activeFolders) {
                if (!current.empty()) current+=L"、";
                current+=job.rows[i].path.filename().wstring();
            }
            const auto note=job.cancelled?tr(Text::PartialInfo):
                tr(Text::Scanned)+to_wstring(job.scanned.load())+tr(Text::CountingItems)+(current.empty()?job.root.wstring():current);
            label(dc,{left,top+size,right,reportY},note,captionFont,muted);
        }
        if (ready) status=tr(Text::FolderTotal)+formatSize(job.total)+L"    "+to_wstring(job.files)+tr(Text::FileCount)+status;
        if (ready && job.capacity) label(dc,{x,y,right,y+px(34)},tr(Text::Free)+formatSize(job.free)+L" / "+formatSize(job.capacity),captionFont,muted,DT_RIGHT);
    }
    if (!spaceChart)
        label(dc,{left,y+px(36),right,reportY},status,font,muted);
    fill(dc,{content.left,content.bottom,content.right,content.bottom+1},line);
    const auto footer=spaceChart?status:to_wstring(rowIndex.size())+tr(Text::ItemsSelected)+to_wstring(selected)+tr(Text::Items);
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
    if (tool==Tool::Tags && header->code==NM_RCLICK) {
        auto point=reinterpret_cast<NMITEMACTIVATE*>(header)->ptAction;
        ClientToScreen(results,&point);
        tagMenu(point);
        return 0;
    }
    if (header->code==NM_DBLCLK && reinterpret_cast<NMITEMACTIVATE*>(header)->iItem>=0)
        toolCommand(tool==Tool::Tags?OpenTagged:tool==Tool::Space?SpaceDrill:LocateItem,0);
    if (header->code!=LVN_GETDISPINFOW) return 0;
    auto& item=reinterpret_cast<NMLVDISPINFOW*>(header)->item;
    const auto& row=report->rows[rowIndex[item.iItem]];
    const auto& path=row.path.empty()?row.other:row.path;
    if (item.mask&LVIF_IMAGE) item.iImage=row.directory()?0:fileImage(PathFindExtensionW(path.c_str()));
    if (!(item.mask&LVIF_TEXT)) return 0;
    wstring value;
    const bool waiting=row.state==SizeState::Pending;
    const bool measuring=row.state==SizeState::Counting;
    const bool collection=tool==Tool::Basket || tool==Tool::Tags;
    switch (item.iSubItem) {
    case 0:
        value=tool==Tool::Compare?path.lexically_relative(row.path.empty()?report->right:report->root).wstring():
            path.has_filename()?path.filename().wstring():path.native();
        break;
    case 1:
        if (tool==Tool::Compare) value=tr(differences[int(row.difference)]);
        if (collection) value=row.difference==Difference::Unreadable?tr(Text::Unavailable):row.directory()?tr(Text::Folder):tr(Text::File);
        if (tool==Tool::Space) {
            value=to_wstring(row.count);
            if (waiting) value=tr(Text::Pending);
            if (measuring) value=scanning?tr(Text::Counting):tr(Text::Stopped);
            if (row.state==SizeState::Partial) value+=tr(Text::Partial);
        }
        break;
    case 2:
        if (row.path.empty() || (collection && row.difference==Difference::Unreadable)) break;
        if (tool==Tool::Tags && row.directory()) break;
        if (tool==Tool::Space && row.state!=SizeState::Complete) break;
        value=row.directory() && tool!=Tool::Space?tr(Text::Folder):formatSize(row.size);
        break;
    case 3:
        if (tool==Tool::Space) value=waiting || (measuring && !row.size)?L"—":percent(row.size,report->total);
        if (collection) value=path.parent_path().wstring();
        if (tool==Tool::Compare && !row.other.empty()) {
            const bool dir=row.difference==Difference::Type?!row.directory():row.directory();
            value=dir?tr(Text::Folder):formatSize(row.second);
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
    if (changes.empty() || (basket.empty() && tags.empty())) return;
    std::unordered_map<wstring,Path> moved;
    for (const auto& change:changes) {
        const auto& from=reverse?change.after:change.before;
        moved.emplace(lower(from.native()),reverse?change.before:change.after);
    }
    const auto relocate=[&](Path& path) {
        Path parent=path;
        while (parent.has_relative_path()) {
            const auto found=moved.find(lower(parent.native()));
            if (found!=moved.end()) {
                if (found->second.empty()) {
                    path.clear();
                    return true;
                }
                path=parent==path?found->second:found->second/path.lexically_relative(parent);
                return true;
            }
            parent=parent.parent_path();
        }
        return false;
    };
    if (!tags.empty()) {
        TagMap updated;
        bool changed=false;
        for (const auto& [path,mask]:tags) {
            auto next=path;
            changed|=relocate(next);
            if (!next.empty()) updated[std::move(next)]|=mask;
        }
        if (changed) {
            tags=std::move(updated);
            saveSettings(L"tags");
            if (tool==Tool::Tags) beginReport(tab().path);
        }
    }
    if (changes.front().after.empty()) return;
    for (auto& path:basket) relocate(path);
    std::unordered_set<wstring> seen;
    std::erase_if(basket,[&](const Path& path){return !seen.insert(lower(path.native())).second;});
    if (tool==Tool::Basket) beginReport(tab().path);
}

void Window::toolCommand(Command action,int index) {
    if (action==ShowTag) {
        tagFilter=index;
        if (tool==Tool::Tags) return beginReport(tab().path);
        return showTool(Tool::Tags);
    }
    if (action==RemoveTag) return changeTags(tagFilter,true);
    if (action==EditTags) {
        POINT point;
        GetCursorPos(&point);
        return tagMenu(point);
    }
    if (action==ShowTool) return showTool(Tool(index));
    if (action==AddBasket) return addBasket(pane().selected());
    if (action==PickRoot || action==PickRight) {
        const auto path=chooseFolder(hwnd,action==PickRight?tr(Text::ChooseRight):tr(Text::ChooseScan));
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
    if (action==OpenTagged) {
        const auto& path=paths.front();
        const auto flags=GetFileAttributesW(path.c_str());
        if (flags==INVALID_FILE_ATTRIBUTES) return showError(hwnd,errorText(GetLastError()));
        if (flags&FILE_ATTRIBUTE_DIRECTORY) {
            showTool(Tool::Browse);
            return navigate(path);
        }
        SHELLEXECUTEINFOW info{sizeof(info)};
        info.hwnd=hwnd;
        info.lpFile=path.c_str();
        info.nShow=SW_SHOWNORMAL;
        info.fMask=SEE_MASK_FLAG_NO_UI;
        if (!ShellExecuteExW(&info)) showError(hwnd,errorText(GetLastError()));
        return;
    }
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
        const auto target=chooseFolder(hwnd,action==BasketMove?tr(Text::MoveSelected):tr(Text::CopySelected));
        if (target.empty()) return;
        if (action==BasketMove && MessageBoxW(hwnd,(tr(Text::MovePrefix)+to_wstring(paths.size())+tr(Text::MoveSuffix)+
            target.wstring()+tr(Text::Question)).c_str(),tr(Text::MoveFiles),MB_OKCANCEL|MB_ICONQUESTION)!=IDOK) return;
        tasks=true;
        showTool(Tool::Browse);
        queue({action==BasketMove?Cut:Copy,std::move(paths),target});
    }
}
