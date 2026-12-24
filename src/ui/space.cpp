#include "glass.h"
#include "menu.h"
#include <objidl.h>
#include <gdiplus.h>
#include <numeric>

namespace {
constexpr Text tabs[]{Text::SpaceFolders,Text::SpaceLargest,Text::SpaceTypes,Text::SpaceReview};
constexpr Text groups[]{
    Text::Videos,Text::Pictures,Text::Music,Text::SpaceArchives,Text::SpaceInstallers,
    Text::Documents,Text::SpaceCode,Text::SpaceApps,Text::Other,Text::SpaceOldInstaller,
    Text::SpaceArchive,Text::SpaceDormant,Text::SpaceTemp,Text::SpaceLogs,Text::SpaceDownloads,Text::SpaceDev
};
static_assert(std::size(groups)==size_t(SpaceKind::Count));
constexpr size_t reviewStart=size_t(SpaceKind::OldInstaller);
constexpr COLORREF typeColors[]{
    RGB(126,112,164),RGB(73,147,131),RGB(188,108,129),RGB(186,137,72),RGB(95,127,173),
    RGB(87,148,163),RGB(94,123,111),RGB(123,121,145),RGB(133,135,140)
};
static_assert(std::size(typeColors)==reviewStart);
constexpr int limits[]{0,100,500,1024,5120};
constexpr LPCWSTR filters[]{L"",L"> 100 MB",L"> 500 MB",L"> 1 GB",L"> 5 GB"};

wstring percent(Bytes part,Bytes total) {
    if (!part || !total) return L"0%";
    const int tenth=int(1000.*part/total+.5);
    if (!tenth) return L"<0.1%";
    return to_wstring(tenth/10)+L"."+to_wstring(tenth%10)+L"%";
}

LPCWSTR criteria(size_t group) {
    switch (SpaceKind(group)) {
    case SpaceKind::OldInstaller:
    case SpaceKind::OldDownload: return tr(Text::SpaceDownloadsRule);
    case SpaceKind::LargeArchive: return filters[2];
    case SpaceKind::OldLarge: return tr(Text::SpaceOldRule);
    case SpaceKind::Temporary: return tr(Text::SpaceTempRule);
    case SpaceKind::Logs: return L".log / .dmp  ≥ 10 MB";
    case SpaceKind::Dependencies: return L"node_modules / __pycache__";
    default: return L"";
    }
}

void usageBar(HDC dc,RECT rect,double part,COLORREF color) {
    using namespace Gdiplus;
    Graphics graphics(dc);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    const float thickness=float(rect.bottom-rect.top);
    const float start=rect.left+thickness/2, y=rect.top+thickness/2;
    const float length=rect.right-rect.left-thickness;
    if (length<=0) return;
    Pen track(Color(0xffe3e4e6),thickness);
    Color tint;
    tint.SetFromCOLORREF(color);
    Pen fillBar(tint,thickness);
    for (auto pen:{&track,&fillBar}) pen->SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    graphics.DrawLine(&track,start,y,start+length,y);
    if (part>0) graphics.DrawLine(&fillBar,start,y,start+length*float(part),y);
}
}

void Window::updateSpace() {
    auto& job=*report;
    const bool finished=job.ready || job.cancelled;
    if (!finished) {
        for (auto peer:spaceWindows) {
            if (peer==this) break;
            if (peer->report==report) return;
        }
    }
    SpaceBatch batch;
    {
        std::lock_guard guard(job.batchLock);
        std::swap(batch,job.pending);
    }
    if (batch.capacity) {
        job.capacity=batch.capacity;
        job.free=batch.free;
        play(graphMotion,370);
    }
    job.stats.merge(batch.stats);
    job.details.append(batch.details);
    job.total=job.stats.all.bytes;
    job.skipped+=batch.skipped;
    job.links+=batch.skipped;
    for (auto& row:batch.added) {
        if (row.directory()) ++totalFolders;
        job.rows.push_back(std::move(row));
    }
    for (const auto& change:batch.changes) {
        auto& row=job.rows[change.index];
        job.skipped+=change.skipped-row.skipped;
        job.links+=change.links-row.links;
        row.size=change.bytes;
        row.state=change.state;
        row.skipped=unsigned(change.skipped);
        row.links=unsigned(change.links);
        if (change.state==SizeState::Counting) continue;
        if (sizeMode!=SizeMode::Off && !job.cancelled)
            folderSizes.remember(row.path,{row.size,GetTickCount64(),job.hidden,row.state==SizeState::Partial});
        ++countedFolders;
    }
    if (finished) {
        if (!job.cancelled && !job.issue.empty()) ++job.skipped;
        if (!job.cancelled && job.issue.empty()) {
            const auto now=GetTickCount64();
            const auto keep=[&](const auto& snapshot) {
                if (snapshot->rows.size()>8192) return;
                std::erase_if(spaceHistory,[&](const auto& old){return old->root==snapshot->root;});
                snapshot->measured=now;
                spaceHistory.push_front(snapshot);
            };
            for (auto& child:job.children) keep(child);
            job.children.clear();
            keep(report);
            size_t rows=0;
            for (auto it=spaceHistory.begin();it!=spaceHistory.end();++it) {
                rows+=(*it)->rows.size();
                if (rows<=8192 && it-spaceHistory.begin()<7) continue;
                spaceHistory.erase(it,spaceHistory.end());
                break;
            }
        }
    }
    for (auto peer:spaceWindows) {
        if (peer->report!=report) continue;
        peer->countedFolders=countedFolders;
        peer->totalFolders=totalFolders;
        if (finished) {
            peer->scanning=false;
            KillTimer(peer->hwnd,30);
        }
        if (finished || !batch.changes.empty() || !batch.added.empty()) peer->displaySpace(false);
        InvalidateRect(peer->hwnd,nullptr,FALSE);
    }
}

void Window::separateSpaceResult() {
    if (std::ranges::none_of(spaceWindows,[&](Window* peer){return peer!=this && peer->report==report;})) return;
    // Only copy the displayed rows when stopping or retrying in one of several views.
    auto copy=std::make_shared<Analysis>();
    copy->tool=Tool::Space;
    copy->root=report->root;
    copy->hidden=report->hidden;
    copy->rows=report->rows;
    copy->stats=report->stats;
    copy->details=report->details;
    copy->total=report->total;
    copy->skipped=report->skipped;
    copy->links=report->links;
    copy->capacity=report->capacity;
    copy->free=report->free;
    copy->measured=report->measured;
    copy->ready=!scanning;
    if (!scanning) std::replace(spaceHistory.begin(),spaceHistory.end(),report,copy);
    report=std::move(copy);
}

void Window::applySpaceRetry(const Analysis& retry,const vector<size_t>& indices) {
    separateSpaceResult();
    auto& job=*report;
    const auto& batch=retry.pending;
    auto& items=job.details.items;
    std::map<Path,size_t,PathOrder> affected;
    for (const auto& change:batch.changes) {
        const auto relative=items[indices[change.index]]->path.lexically_relative(job.root);
        const auto top=job.root / *relative.begin();
        auto [it,inserted]=affected.try_emplace(top);
        if (inserted) {
            const auto row=std::ranges::find(job.rows,top,&ToolRow::path);
            it->second=size_t(row-job.rows.begin());
        }
        auto& row=job.rows[it->second];
        row.size+=change.bytes;
        row.skipped=row.skipped-1+unsigned(change.skipped);
        row.links+=unsigned(change.links);
        if (row.state!=SizeState::Counting) row.state=row.skipped?SizeState::Partial:SizeState::Complete;
        job.skipped=job.skipped-1+change.skipped;
        job.links+=change.links;
    }
    for (const auto& [path,index]:affected) {
        const auto& row=job.rows[index];
        if (sizeMode!=SizeMode::Off && row.state!=SizeState::Counting)
            folderSizes.remember(path,{row.size,GetTickCount64(),job.hidden,row.skipped!=0});
    }
    for (const auto i:indices) items[i].reset();
    std::erase(items,nullptr);
    job.details.append(batch.details);
    job.stats.merge(batch.stats);
    job.total=job.stats.all.bytes;
    std::erase_if(spaceHistory,[&](const auto& snapshot) {
        if (snapshot==report) return false;
        if (PathIsPrefixW(snapshot->root.c_str(),job.root.c_str())) return true;
        const auto relative=snapshot->root.lexically_relative(job.root);
        return !relative.empty() && affected.contains(job.root / *relative.begin());
    });
    displaySpace(false);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::displaySpace(bool reset) {
    const auto& job=*report;
    const auto& stats=job.stats;
    if (reset) {
        ListView_SetItemCount(results,0);
        rowIndex.clear();
        spaceFiles.clear();
        layoutTool();
        InvalidateRect(hwnd,nullptr,FALSE);
    }
    if (reportFilter==0 && scanning) {
        while (rowIndex.size()<job.rows.size()) rowIndex.push_back(rowIndex.size());
        ListView_SetItemCountEx(results,int(rowIndex.size()),LVSICF_NOSCROLL);
        InvalidateRect(results,nullptr,FALSE);
        return;
    }

    // Preserve selections by file or group while incoming batches change the ranking.
    std::unordered_set<size_t> selected;
    std::unordered_set<const SpaceFile*> picked;
    const int focus=ListView_GetNextItem(results,-1,LVNI_FOCUSED);
    const auto focusedFile=fileRanking() && focus>=0?spaceFiles[focus].get():nullptr;
    const auto focusedRow=!fileRanking() && focus>=0?rowIndex[focus]:SIZE_MAX;
    for (int i=ListView_GetNextItem(results,-1,LVNI_SELECTED);i>=0;i=ListView_GetNextItem(results,i,LVNI_SELECTED)) {
        if (fileRanking()) picked.insert(spaceFiles[i].get());
        if (!fileRanking()) selected.insert(rowIndex[i]);
    }
    ListView_SetItemState(results,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
    if (fileRanking()) {
        const auto& rank=spaceGroup<0?stats.all:stats.groups[spaceGroup];
        spaceFiles=rank.ranked;
        if (reportFilter==1) std::erase_if(spaceFiles,[&](const auto& file) {
            return file->size<=Bytes(limits[threshold])*1024*1024;
        });
        std::sort(spaceFiles.begin(),spaceFiles.end(),[](const auto& a,const auto& b) {
            if (a->size!=b->size) return a->size>b->size;
            return a->path<b->path;
        });
    }
    if (reportFilter==0) {
        rowIndex.resize(job.rows.size());
        std::iota(rowIndex.begin(),rowIndex.end(),size_t{0});
        std::sort(rowIndex.begin(),rowIndex.end(),[&](size_t a,size_t b) {
            if (job.rows[a].size!=job.rows[b].size) return job.rows[a].size>job.rows[b].size;
            return job.rows[a].path<job.rows[b].path;
        });
    }
    if (reportFilter>=2 && spaceGroup<0) {
        rowIndex.clear();
        const size_t end=reportFilter==2?reviewStart:stats.groups.size();
        for (size_t i=reportFilter==2?0:reviewStart;i<end;++i)
            if (stats.groups[i].bytes) rowIndex.push_back(i);
        std::stable_sort(rowIndex.begin(),rowIndex.end(),[&](size_t a,size_t b) {
            return stats.groups[a].bytes>stats.groups[b].bytes;
        });
    }
    const int count=int(fileRanking()?spaceFiles.size():rowIndex.size());
    ListView_SetItemCountEx(results,count,LVSICF_NOSCROLL);
    if (focus>=0 || !selected.empty() || !picked.empty()) {
        for (int i=0;i<count;++i) {
            const bool chosen=fileRanking()?picked.contains(spaceFiles[i].get()):selected.contains(rowIndex[i]);
            const bool focused=fileRanking()?spaceFiles[i].get()==focusedFile:rowIndex[i]==focusedRow;
            const UINT state=(chosen?LVIS_SELECTED:0)|(focused?LVIS_FOCUSED:0);
            if (state) ListView_SetItemState(results,i,state,state);
        }
    }
    if (reset && count) {
        ListView_EnsureVisible(results,0,FALSE);
        enterList(results);
    }
    InvalidateRect(results,nullptr,FALSE);
}

void Window::drawSpace(HDC dc) {
    const auto& job=*report;
    const int left=content.left+px(16), right=content.right-px(16);
    const int width=right-left;
    if (job.capacity) {
        const auto used=job.capacity-std::min(job.free,job.capacity);
        const auto usage=tr(Text::DiskUsed)+formatSize(used)+L" / "+formatSize(job.capacity)+L"   ·   "+percent(used,job.capacity);
        label(dc,{left,px(107),right-px(152),px(142)},usage,strong,ink);
        const auto free=tr(Text::Free)+formatSize(job.free);
        label(dc,{left+width/2,px(107),right,px(142)},free,captionFont,muted,DT_RIGHT);
        usageBar(dc,{left,px(145),right,px(153)},double(used)/job.capacity*graphMotion.value,ink);
    }
    if (!job.capacity) label(dc,{left,px(107),right,px(157)},tr(scanning?Text::Reading:Text::NoCapacity),font,muted);
    const int slot=std::min(width/4,px(135));
    glass(dc,{left,px(170),left+slot*4,px(208)},Material::Input);
    const int x=left+int(slot*(filterFrom+(reportFilter-filterFrom)*filterMotion.value));
    glass(dc,{x,px(170),x+slot,px(208)},Material::Active);
    for (int i=0;i<4;++i) {
        const int start=left+slot*i;
        button(dc,{start,px(170),start+slot,px(208)},FilterReport,active,i,L"",tr(tabs[i]),i==reportFilter);
    }

    const auto selected=ListView_GetSelectedCount(results);
    const int picked=ListView_GetNextItem(results,-1,LVNI_SELECTED);
    const bool overview=reportFilter==0;
    const bool groupList=reportFilter>=2 && spaceGroup<0;
    const bool canEnter=selected==1 && (groupList || (overview && job.rows[rowIndex[picked]].directory()));
    const int top=px(218), bottom=px(252);
    if (overview || spaceGroup>=0) {
        button(dc,{left,top,left+px(83),bottom},SpaceUp,active,0,L"",tr(overview?Text::Up:Text::SpaceBack),
               false,!overview || job.root.has_relative_path());
    }
    if (overview) button(dc,{left+px(91),top,left+px(189),bottom},SpaceDrill,active,0,L"",tr(Text::Enter),false,canEnter);
    if (spaceGroup>=0) {
        label(dc,{left+px(99),top,right-px(84),bottom},tr(groups[spaceGroup]),strong,ink);
        if (width>px(650) && job.stats.groups[spaceGroup].count>SpaceStats::groupLimit)
            label(dc,{left+px(295),top,right-px(95),bottom},tr(Text::SpaceGroupTop),captionFont,muted,DT_RIGHT);
    }
    if (reportFilter==1) {
        const int step=std::min(px(90),(width-px(82))/5);
        for (int i=0;i<5;++i) {
            const int start=left+i*step;
            button(dc,{start,top,start+step-px(3),bottom},SpaceThreshold,active,i,L"",i?filters[i]:tr(Text::All),threshold==i);
        }
        if (width>px(748) && spaceFiles.size()==SpaceStats::topLimit)
            label(dc,{left+step*5,top,right-px(90),bottom},tr(Text::SpaceTop),captionFont,muted,DT_RIGHT);
    }
    if (groupList) {
        label(dc,{left,top,right-px(118),bottom},tr(reportFilter==2?Text::SpaceTypeTip:Text::SpaceReviewTip),captionFont,muted);
        button(dc,{right-px(106),top,right,bottom},SpaceDrill,active,0,L"",tr(Text::SpaceDetails),false,canEnter);
    }
    if (!groupList) button(dc,{right-px(76),top,right,bottom},LocateItem,active,0,L"",tr(Text::Locate),false,selected==1);

    wstring status=tr(scanning?Text::Scanning:job.cancelled?Text::StoppedTotal:Text::SpaceLogical)+formatSize(job.total);
    if (scanning) {
        status+=L"    "+to_wstring(countedFolders)+L" / "+to_wstring(totalFolders)+tr(Text::FoldersDone);
        status+=L"    "+to_wstring((GetTickCount64()-scanStarted)/1000)+tr(Text::Seconds);
    }
    if (cachedSpace) status+=wstring(L"    ")+tr(Text::SpaceRecent);
    if (!scanning && !cachedSpace && !job.hidden) status+=wstring(L"    ")+tr(Text::SpaceHidden);
    if (!scanning && !job.cancelled && !job.issue.empty()) status=job.issue;
    const int footer=content.bottom;
    fill(dc,{content.left,footer,content.right,footer+1},line);
    int end=right;
    if (job.skipped) {
        end-=px(156);
        button(dc,{end,footer+px(2),right,footer+px(30)},SpaceSkipped,active,0,L"",
               wstring(tr(Text::Skipped))+L" "+to_wstring(job.skipped)+tr(job.skipped==1?Text::Item:Text::Items)+L"  ›");
    }
    label(dc,{left,footer,end,footer+px(32)},status,captionFont,muted);
}

LRESULT Window::spaceNotify(NMHDR* header) {
    const auto& job=*report;
    if (header->code==NM_CUSTOMDRAW) {
        auto& draw=*reinterpret_cast<NMLVCUSTOMDRAW*>(header);
        const auto result=styleRows(draw);
        const auto& paint=draw.nmcd;
        if (paint.dwDrawStage==CDDS_PREPAINT) return result|CDRF_NOTIFYPOSTPAINT;
        if (paint.dwDrawStage!=CDDS_POSTPAINT) return result;
        const int count=ListView_GetItemCount(results);
        if (!count) {
            RECT box;
            GetClientRect(results,&box);
            const auto message=scanning?Text::Measuring:reportFilter==0?Text::NoUsage:Text::SpaceEmpty;
            label(paint.hdc,box,tr(message),font,muted,DT_CENTER);
            return result;
        }
        if (fileRanking() || !job.total) return result;
        const int first=ListView_GetTopIndex(results);
        const int end=std::min(count,first+ListView_GetCountPerPage(results)+2);
        for (int i=first;i<end;++i) {
            RECT box;
            if (reportFilter>=2) {
                const auto id=rowIndex[i];
                const auto color=reportFilter==2?typeColors[id]:RGB(95,102,114);
                ListView_GetItemRect(results,i,&box,LVIR_ICON);
                const int x=(box.left+box.right)/2, y=(box.top+box.bottom)/2;
                if (reportFilter==2) {
                    Gdiplus::Graphics g(paint.hdc);
                    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                    Gdiplus::Color tint;
                    tint.SetFromCOLORREF(color);
                    Gdiplus::SolidBrush dot(tint);
                    g.FillEllipse(&dot,x-px(6),y-px(6),px(12),px(12));
                }
                if (reportFilter==3) label(paint.hdc,box,L"\uE9D9",icons,color,DT_CENTER);
                ListView_GetSubItemRect(results,i,2,LVIR_BOUNDS,&box);
                if (box.right-box.left>px(124))
                    usageBar(paint.hdc,{box.left+px(64),y-px(3),box.right-px(18),y+px(3)},
                        double(job.stats.groups[id].bytes)/job.total,color);
                continue;
            }
            if (!ListView_GetSubItemRect(results,i,3,LVIR_BOUNDS,&box)) continue;
            const auto& row=job.rows[rowIndex[i]];
            if (!row.size) continue;
            const auto y=(box.top+box.bottom)/2;
            usageBar(paint.hdc,{box.left+px(6),y-px(3),box.right-px(14),y+px(3)},double(row.size)/job.total,RGB(68,71,77));
        }
        return result;
    }
    if (header->code==LVN_ITEMCHANGED || header->code==LVN_ODSTATECHANGED) InvalidateRect(hwnd,nullptr,FALSE);
    if (header->code==NM_DBLCLK && reinterpret_cast<NMITEMACTIVATE*>(header)->iItem>=0) {
        toolCommand(SpaceDrill,0);
        return 0;
    }
    if (header->code==NM_RCLICK && fileRanking()) {
        const auto paths=toolSelection();
        if (paths.empty()) return 0;
        auto point=reinterpret_cast<NMITEMACTIVATE*>(header)->ptAction;
        ClientToScreen(results,&point);
        Popup popup;
        if (paths.size()==1) {
            popup.add(LocateItem,tr(Text::Reveal),L"\uE838",L"Enter");
            popup.add(SpacePreview,tr(Text::QuickPreview),L"\uE8A1",L"Space");
        }
        popup.add(CopyPath,tr(Text::CopyPath),L"\uE71B");
        tagChoices(popup.group(tr(Text::Tags),L"\uE8EC"),paths);
        popup.divider();
        popup.add(Recycle,tr(Text::Recycle),L"\uE74D");
        openMenu(std::move(popup),point,EditTags);
        return 0;
    }
    if (header->code==LVN_GETINFOTIPW) {
        auto& info=*reinterpret_cast<NMLVGETINFOTIPW*>(header);
        wstring hint;
        if (fileRanking()) hint=spaceFiles[info.iItem]->path.native();
        if (reportFilter==0) {
            const auto& row=job.rows[rowIndex[info.iItem]];
            hint=row.path.native();
            if (row.skipped) {
                hint+=wstring(L"\n")+tr(Text::SpaceLinks)+to_wstring(row.links);
                hint+=wstring(L"\n")+tr(Text::SpaceErrors)+to_wstring(row.skipped-row.links);
            }
        }
        if (reportFilter>=2 && spaceGroup<0) {
            const auto id=rowIndex[info.iItem];
            hint=reportFilter==3?criteria(id):tr(groups[id]);
            hint+=wstring(L"\n")+tr(Text::SpaceGroupTop);
        }
        lstrcpynW(info.pszText,hint.c_str(),info.cchTextMax);
        return 0;
    }
    if (header->code!=LVN_GETDISPINFOW) return 0;
    auto& item=reinterpret_cast<NMLVDISPINFOW*>(header)->item;
    const int i=item.iItem;
    wstring value;
    if (fileRanking()) {
        const auto& file=*spaceFiles[i];
        if (item.mask&LVIF_IMAGE) item.iImage=rowImage(file.path,FILE_ATTRIBUTE_NORMAL);
        switch (item.iSubItem) {
        case 0: value=file.path.filename().native(); break;
        case 1: value=formatSize(file.size); break;
        case 2: value=formatTime(file.modified); break;
        case 3: {
            const auto parent=file.path.parent_path();
            value=parent==job.root?tr(Text::SpaceRoot):parent.lexically_relative(job.root).native();
            break;
        }
        }
    }
    if (reportFilter==0) {
        const auto& row=job.rows[rowIndex[i]];
        if (item.mask&LVIF_IMAGE) item.iImage=rowImage(row.path,row.attributes);
        const bool waiting=row.state==SizeState::Pending;
        const bool running=row.state==SizeState::Counting;
        switch (item.iSubItem) {
        case 0:
            value=row.path.filename().native();
            if (row.skipped) value+=L"  ⓘ";
            break;
        case 1:
            value=formatSize(row.size);
            if (waiting) value=tr(scanning?Text::Pending:Text::Stopped);
            if (running) value=tr(scanning?Text::Counting:Text::Stopped);
            if (running && row.size) value=L"≈ "+formatSize(row.size);
            if (row.state==SizeState::Partial && !row.size) value=tr(Text::Unavailable);
            break;
        case 2:
            if (row.size || row.state==SizeState::Complete) value=percent(row.size,job.total);
            break;
        }
    }
    if (reportFilter>=2 && spaceGroup<0) {
        const auto id=rowIndex[i];
        const auto& group=job.stats.groups[id];
        if (item.mask&LVIF_IMAGE) item.iImage=I_IMAGENONE;
        switch (item.iSubItem) {
        case 0: value=tr(groups[id]); break;
        case 1: value=formatSize(group.bytes); break;
        case 2: value=percent(group.bytes,job.total); break;
        case 3:
            if (reportFilter==3) value=criteria(id);
            if (reportFilter==2) {
                const auto largest=std::max_element(group.ranked.begin(),group.ranked.end(),
                    [](const auto& a,const auto& b){return a->size<b->size;});
                value=(*largest)->path.filename().native();
            }
            break;
        }
    }
    if (item.mask&LVIF_TEXT) lstrcpynW(item.pszText,value.c_str(),item.cchTextMax);
    return 0;
}
