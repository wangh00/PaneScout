#include "glass.h"
#include "ids.h"
#include "menu.h"
#include "filesystem/watch.h"
#include "filesystem/remote.h"
#include <wrl.h>
#include <commdlg.h>
#include <unordered_map>

namespace {
constexpr Text titles[]{Text::App,Text::Compare,Text::Space,Text::Computer,Text::Tags,Text::Bin,Text::TextDiff};
constexpr Text differences[]{Text::Equal,Text::LeftOnly,Text::RightOnly,Text::ContentDiff,Text::TypeDiff,Text::Unreadable};
constexpr Text columns[][4]{
    {},
    {Text::RelativePath,Text::Comparison,Text::LeftSize,Text::RightSize},
    {Text::Name,Text::SpaceMeasured,Text::SpaceShare,Text::SpaceChart},
    {},
    {Text::Name,Text::Type,Text::Size,Text::ParentFolder},
    {},
    {Text::LineNums,Text::DiffLeft,Text::LineNums,Text::DiffRight}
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

void Window::hint(Command action) {
    SendMessageW(tooltips,TTM_POP,0,0);
    switch (action) {
    case TreeOpen: tip=tree[hits[hover].index].path.native(); break;
    case DriveOpen: tip=drives[hits[hover].index].path.native(); break;
    case Cut: tip=tr(Text::CutTip); break;
    case Copy: tip=tr(Text::CopyTip); break;
    case Paste: tip=tr(Text::PasteTip); break;
    case Rename:
    case Fast:
    case Search: {
        const auto& option=*std::ranges::find(commands,action,&CommandOption::action);
        tip=tr(option.label);
        if (option.key) tip+=L"  "+shortcutName(option.key);
        break;
    }
    case Recycle: tip=tr(Text::RecycleTip); break;
    case EditQuickAccess: tip=tr(Text::EditQuickAccess); break;
    case Settings: tip=wstring(tr(Text::Settings))+L"  Ctrl+,"; break;
    case More: tip=tr(Text::More); break;
    case NewMenu: tip=tr(Text::New); break;
    case Preview: tip=tr(Text::Preview); break;
    case OriginalImage: tip=tr(Text::OriginalSize); break;
    case RotateImage: tip=tr(Text::TurnImage); break;
    case TextOptions: tip=tr(Text::PreviewMenu); break;
    case CompareOptions: tip=tr(Text::CompareTitle); break;
    case Dual: tip=tr(Text::Split); break;
    case Tasks: tip=tr(Text::FileTasks); break;
    case QueueMenu: tip=tr(Text::QueueMenu); break;
    case Pin: tip=tr(Text::PinTip); break;
    case History: tip=wstring(tr(Text::AddressHistory))+L"  Alt+↓"; break;
    case PickRoot: tip=report->root.native(); break;
    case PickRight: tip=report->right.native(); break;
    default: tip.clear();
    }
}

void Window::showTool(Tool next,Path left,Path right) {
    if (tool==next && !left.empty()) return beginReport(left,right);
    if (tool==next) return;
    networkRequest.reset();
    if (next==Tool::Compare && left.empty()) {
        right=dual?panes[1].current().path:chooseFolder(hwnd,tr(Text::RightPrompt));
        if (right.empty()) return;
        if (isRemote(panes[0].current().path) && isRemote(right)) return showError(hwnd,tr(Text::RemoteLocal));
        quickCompare=false;
        exclusions.clear();
    }
    if (next==Tool::TextDiff && tool==Tool::Browse && left.empty() && right.empty()) {
        for (int i=0;i<=int(dual);++i) {
            auto& p=panes[i];
            if (isRemote(p.current().path) || ListView_GetSelectedCount(p.list)>2) continue;
            const auto files=p.selected(true);
            if (files.size()==2 && i==active) {
                left=files[0];
                right=files[1];
                break;
            }
            if (files.size()==1) (i?right:left)=files.front();
        }
    }
    if (next==Tool::Space && isRemote(tab().path)) return showError(hwnd,tr(Text::RemoteUnsupported));
    if (tool==Tool::Shell) closeShell();
    if (tool==Tool::Browse) {
        paired=false;
        for (int i=0;i<=int(dual);++i) {
            panes[i].remember();
            panes[i].stop();
            KillTimer(hwnd,10+i);
        }
        KillTimer(hwnd,20);
        stopMedia();
        detail.reset();
    }
    previousHover=-1;
    hover=-1;
    hits.clear();
    hint(ShowTool);
    if (tool==Tool::Space) {
        ListView_SetItemCount(results,0);
        spaceFiles.clear();
        spaceGroup=-1;
        threshold=0;
    }
    sidebarFocus=false;
    cardCursor=-1;
    revealTree.clear();
    tool=next;
    reportFilter=0;
    filterFrom=0;
    if (tool==Tool::Browse || tool==Tool::Computer || tool==Tool::Shell) {
        KillTimer(hwnd,30);
        ListView_SetItemCount(results,0);
        rowIndex.clear();
        releaseReport();
        if (tool==Tool::Shell) return layout();
        if (tool==Tool::Computer) {
            computerScroll=0;
            if (ejecting.empty() && (!firstFrame || liveWindows.size()>1)) refreshDrives();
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
    beginReport(left.empty() && tool!=Tool::TextDiff?root:left,right);
    layout();
    SetFocus(results);
}

void Window::releaseReport(bool keepHistory) {
    if (!report) return;
    if (report->tool==Tool::Space) {
        std::erase(spaceWindows,this);
        if (spaceWindows.empty() && !keepHistory) spaceHistory.clear();
    }
    if (scanning && std::ranges::none_of(spaceWindows,[&](Window* peer){return peer->report==report;}))
        report->cancelled=true;
    scanning=false;
    report.reset();
}

void Window::beginReport(Path root,Path right) {
    KillTimer(hwnd,30);
    ListView_SetItemCount(results,0);
    releaseReport(tool==Tool::Space);
    rowIndex.clear();
    spaceFiles.clear();
    cachedSpace=false;
    countedFolders=totalFolders=0;
    if (tool==Tool::Space) {
        spaceWindows.push_back(this);
        for (const auto peer:spaceWindows) {
            if (!peer->scanning || peer->report->hidden!=hidden || _wcsicmp(peer->report->root.c_str(),root.c_str())) continue;
            report=peer->report;
            scanning=true;
            scanStarted=peer->scanStarted;
            countedFolders=peer->countedFolders;
            totalFolders=peer->totalFolders;
            displaySpace(true);
            SetTimer(hwnd,30,100,nullptr);
            return;
        }
        const auto now=GetTickCount64();
        std::erase_if(spaceHistory,[&](const auto& previous) {
            return now-previous->measured>300000;
        });
        for (const auto& previous:spaceHistory) {
            if (previous->hidden!=hidden || _wcsicmp(previous->root.c_str(),root.c_str())) continue;
            report=previous;
            scanning=false;
            cachedSpace=true;
            displaySpace(true);
            return;
        }
    }
    report=std::make_shared<Analysis>();
    report->tool=tool;
    report->root=std::move(root);
    report->right=std::move(right);
    report->hidden=hidden;
    if (tool==Tool::TextDiff && (report->root.empty() || report->right.empty())) {
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    if (tool==Tool::Compare) {
        report->quick=quickCompare;
        report->exclude=exclusions;
    }
    if (tool==Tool::Tags) {
        for (const auto& [path,records]:tags) {
            const auto mask=tagMask(path);
            if (mask && (tagFilter==allTags || (mask&(1u<<tagFilter)))) report->rows.push_back({path});
        }
    }
    scanning=true;
    scanStarted=GetTickCount64();
    std::thread(&Analysis::run,report).detach();
    SetTimer(hwnd,30,100,nullptr);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::displayRows() {
    ListView_SetItemCount(results,0);
    rowIndex.clear();
    if (tool==Tool::TextDiff && report->text && !report->cancelled && report->issue.empty()) {
        const auto& diff=*report->text;
        if (!diff.inserted && !diff.removed && !diff.modified) reportFilter=0;
        const auto& rows=diff.rows;
        for (size_t i=0;i<rows.size();++i)
            if (!reportFilter || rows[i].changed) rowIndex.push_back(i);
    }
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

void Window::layoutTool() {
    const auto name=tool==Tool::Shell?shellTitle():wstring(tr(titles[int(tool)]));
    const auto title=name+L"  —  Wclar";
    if (controlText(hwnd)!=title) SetWindowTextW(hwnd,title.c_str());
    if (tool==Tool::Shell) {
        ShowWindow(results,SW_HIDE);
        RECT area{content.left+px(8),px(110),content.right-px(8),content.bottom};
        browser->SetRect(nullptr,area);
        return;
    }
    if (tool==Tool::Computer) {
        ShowWindow(results,SW_HIDE);
        return;
    }
    reportY=px(tool==Tool::Space?264:198);
    if (tool==Tool::Tags) reportY=px(132);
    if (tool==Tool::TextDiff) reportY=px(162);
    const int width=content.right-content.left-px(32);
    MoveWindow(results,content.left+px(16),reportY,width,content.bottom-reportY,TRUE);
    const int available=width-px(20);
    const bool stats=tool==Tool::Compare || tool==Tool::Space;
    const int last=stats?px(110):std::max(px(132),available*40/100);
    int sizes[]{available-last-px(202),px(98),px(104),last};
    const auto* headers=columns[int(tool)];
    if (tool==Tool::TextDiff) {
        sizes[0]=sizes[2]=px(76);
        sizes[1]=sizes[3]=available/2-px(76);
    }
    if (tool==Tool::Space) {
        static constexpr Text files[]{Text::Name,Text::Size,Text::Modified,Text::ParentFolder};
        static constexpr Text types[]{Text::Type,Text::SpaceMeasured,Text::SpaceShare,Text::SpaceLargestName};
        static constexpr Text review[]{Text::SpaceReview,Text::SpaceMeasured,Text::SpaceShare,Text::SpaceRule};
        if (reportFilter==2) headers=types;
        if (reportFilter==3) headers=review;
        if (fileRanking()) headers=files;
        sizes[1]=px(114);
        sizes[2]=px(fileRanking()?165:86);
        if (reportFilter>=2 && !fileRanking() && available>=px(700)) sizes[2]=px(160);
        sizes[3]=(available-sizes[1]-sizes[2])*(reportFilter==3 && !fileRanking()?55:45)/100;
        sizes[0]=available-sizes[1]-sizes[2]-sizes[3];
    }
    for (int i=0;i<4;++i) {
        LVCOLUMNW col{LVCF_TEXT|LVCF_WIDTH};
        col.pszText=const_cast<LPWSTR>(tr(headers[i]));
        col.cx=sizes[i];
        ListView_SetColumn(results,i,&col);
    }
    ListView_SetExtendedListViewStyleEx(results,LVS_EX_INFOTIP,tool==Tool::Space?LVS_EX_INFOTIP:0);
    ShowWindow(results,SW_SHOWNA);
}


void Window::drawTool(HDC dc) {
    const int left=content.left+px(16), right=content.right-px(16);
    const int width=right-left;
    glass(dc,{left,px(10),left+px(116),px(48)},Material::Glass);
    if (tool==Tool::Shell) {
        const auto back=shellPage==RecyclePage?ShellBack:ShowTool;
        button(dc,{left,px(10),left+px(116),px(48)},back,active,int(shellReturn),L"\uE72B",tr(Text::BackToFiles));
        const bool network=shellPage==NetworkPage;
        label(dc,{left+px(130),0,right-px(network?310:124),px(58)},shellTitle(),titleFont,ink);
        if (network) button(dc,{right-px(306),px(10),right-px(132),px(48)},NetworkPlaces,active,0,L"\uE840",tr(Text::NetworkPlaces));
        int x=left;
        const auto item=[&](Command cmd,Text text,LPCWSTR icon,int size) {
            button(dc,{x,px(62),x+px(size),px(102)},cmd,active,0,icon,tr(text));
            x+=px(size+4);
        };
        item(ShellRefresh,Text::Refresh,L"\uE72C",94);
        if (shellPage!=RecyclePage) {
            item(ZipCopy,Text::CopyTo,L"\uE8C8",120);
            if (shellPage==NetworkPage) {
                item(UsePane,Text::UsePane,L"\uE8B7",146);
                item(MapDrive,Text::MapDrive,L"\uE8CE",std::min(192,MulDiv(right-x,96,dpi)));
            }
            return;
        }
        if (!archivePath.empty()) {
            item(ZipCopy,Text::ExtractSelected,L"\uE8B7",192);
            return;
        }
        item(BinRestore,Text::RestoreItems,L"\uE777",94);
        item(BinDelete,Text::DeleteForever,L"\uE74D",156);
        item(BinEmpty,Text::EmptyBin,L"\uE894",156);
        return;
    }
    button(dc,{left,px(10),left+px(116),px(48)},ShowTool,active,0,L"\uE72B",tr(Text::BackToFiles));
    const int edge=content.right-px(142);
    const bool tagged=tool==Tool::Tags;
    const bool colored=tagged && tagFilter!=allTags;
    if (colored) tagDot(dc,left+px(140),px(29),px(18),tagFilter);
    const bool compare=tool==Tool::Compare;
    const bool compactHeader=(compare || tool==Tool::TextDiff) && width<px(650);
    const int scanWidth=px(compactHeader?40:108);
    const int titleRight=edge-scanWidth-px(compare?110:8);
    if (compare)
        button(dc,{left+px(120),px(10),titleRight,px(48)},CompareOptions,active,0,L"\uE713",
               tr(quickCompare?Text::QuickCompare:Text::DeepCompare));
    if (!compare) label(dc,{left+px(colored?158:130),0,titleRight,px(58)},tr(tagged?tagNames[tagFilter]:titles[int(tool)]),titleFont,ink);
    if (tool==Tool::Computer) {
        button(dc,{edge-px(108),px(10),edge,px(48)},RefreshDrives,active,0,L"\uE72C",tr(Text::Refresh));
        return drawComputer(dc);
    }
    const auto& job=*report;
    if (tool==Tool::TextDiff) {
        const int center=left+width/2;
        const bool chosen=!job.root.empty() && !job.right.empty();
        const bool ready=chosen && !scanning && !job.cancelled && job.issue.empty();
        const bool changed=ready && (job.text->modified || job.text->inserted || job.text->removed);
        button(dc,{edge-scanWidth,px(10),edge,px(48)},scanning?CancelScan:ScanAgain,active,0,
               scanning?L"\uE711":L"\uE72C",compactHeader?L"":tr(scanning?Text::Stop:Text::DiffAgain),false,chosen);
        for (int i=0;i<2;++i) {
            const auto& path=i?job.right:job.root;
            const RECT box{i?center+px(5):left,px(62),i?right:center-px(5),px(102)};
            button(dc,box,i?PickRight:PickRoot,active,0,L"\uE8A5",
                   path.empty()?tr(i?Text::PickRightFile:Text::PickLeftFile):path.native());
        }
        const int controls=right-px(304);
        if (changed) {
            button(dc,{controls,px(113),controls+px(112),px(149)},FilterReport,active,!reportFilter,L"",tr(Text::DiffOnly),reportFilter);
            button(dc,{right-px(186),px(113),right-px(95),px(149)},LocateItem,active,0,L"\uE70E",tr(Text::DiffPrev),false);
            button(dc,{right-px(93),px(113),right,px(149)},LocateRight,active,0,L"\uE70D",tr(Text::DiffNext),false);
        }
        wstring status;
        if (!chosen) status=tr(Text::DiffHint);
        if (scanning) status=tr(Text::Reading);
        if (job.cancelled) status=tr(Text::ScanStopped);
        if (!scanning && !job.issue.empty()) status=job.issue;
        if (ready && !changed) status=tr(Text::DiffSame);
        if (changed) {
            const auto& diff=*job.text;
            status=tr(Text::DiffAdded)+wstring(L" ")+to_wstring(diff.inserted)+L"    "+tr(Text::DiffRemoved)+L" "+
                to_wstring(diff.removed)+L"    "+tr(Text::DiffModified)+L" "+to_wstring(diff.modified);
        }
        label(dc,{left,px(112),changed?controls-px(6):right,px(150)},status,captionFont,ink);
        fill(dc,{content.left,content.bottom,content.right,content.bottom+1},line);
        if (ready) {
            const auto counts=tr(Text::LeftPane)+wstring(L"  ")+to_wstring(job.text->lines[0].size())+
                L"      "+tr(Text::RightPane)+L"  "+to_wstring(job.text->lines[1].size());
            label(dc,{left,content.bottom,right,content.bottom+px(32)},counts,captionFont,muted);
        }
        return;
    }
    const auto selected=ListView_GetSelectedCount(results);
    const auto scanLabel=tagged?tr(Text::Refresh):tr(Text::Rescan);
    const auto scanTitle=scanning?tr(Text::Stop):scanLabel;
    button(dc,{edge-scanWidth,px(10),edge,px(48)},scanning?CancelScan:ScanAgain,active,0,
           scanning?L"\uE711":L"\uE72C",compactHeader?L"":scanTitle);
    int y=px(66);
    if (!tagged) {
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
    if (tool==Tool::Compare) {
        button(dc,{titleRight+px(8),px(10),edge-scanWidth-px(8),px(48)},SyncFolders,active,0,L"\uE895",
               tr(Text::SyncFolders),false,ready && job.differences && !rowIndex.empty());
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
    if (tool==Tool::Space) return drawSpace(dc);
    wstring status;
    if (scanning) {
        status=job.cancelled?tr(Text::Stopping):tr(Text::Scanned)+to_wstring(job.scanned.load())+tr(Text::Items);
        if (job.checked) status+=tr(Text::Verifying)+to_wstring(job.checked.load())+tr(Text::FileCount);
    }
    if (!scanning && job.cancelled) status=tr(Text::ScanStopped);
    if (!scanning && !job.cancelled && !job.issue.empty()) status=job.issue;
    if (ready) {
        if (tagged && rowIndex.empty()) status=tr(Text::TagsEmpty);
        if (tool==Tool::Compare) status=to_wstring(job.differences)+tr(Text::DiffCount)+
            to_wstring(job.rows.size()-job.differences)+tr(Text::SameCount);
        if (job.skipped) status+=tr(Text::SkippedCount)+to_wstring(job.skipped)+tr(Text::Items);
    }
    label(dc,{left,y+px(36),right,reportY},status,font,muted);
    fill(dc,{content.left,content.bottom,content.right,content.bottom+1},line);
    const auto footer=to_wstring(rowIndex.size())+tr(Text::ItemsSelected)+to_wstring(selected)+tr(Text::Items);
    label(dc,{left,content.bottom,right,content.bottom+px(32)},footer,captionFont,muted);
}

static INT_PTR CALLBACK textLineProc(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_INITDIALOG) {
        const auto& owner=*reinterpret_cast<Window*>(l);
        const auto& diff=*owner.report->text;
        const int index=ListView_GetNextItem(owner.results,-1,LVNI_FOCUSED);
        const auto& row=diff.rows[owner.rowIndex[index]];
        SetWindowTextW(dialog,tr(Text::TextDiff));
        SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Close));
        for (int side=0;side<2;++side) {
            const auto number=side?row.right:row.left;
            const auto edit=GetDlgItem(dialog,side?ID_COMPARE_RIGHT:ID_COMPARE_LEFT);
            const auto label=side?ID_LABEL_RIGHT:ID_LABEL_LEFT;
            const auto& path=side?owner.report->right:owner.report->root;
            const auto lineNumber=number<0?L"—":to_wstring(number+1);
            SetDlgItemTextW(dialog,label,(lineNumber+L"    "+path.filename().native()).c_str());
            if (number<0) continue;
            SendMessageW(edit,WM_SETFONT,WPARAM(owner.mono),FALSE);
            SetWindowTextW(edit,wstring(diff.lines[side][number]).c_str());
        }
        SetFocus(GetDlgItem(dialog,IDCANCEL));
        return FALSE;
    }
    if (msg!=WM_COMMAND || LOWORD(w)!=IDCANCEL) return FALSE;
    EndDialog(dialog,IDCANCEL);
    return TRUE;
}

LRESULT Window::toolNotify(NMHDR* header) {
    if (tool==Tool::Space) return spaceNotify(header);
    if (tool==Tool::TextDiff) {
        if (header->code==LVN_ITEMACTIVATE && ListView_GetNextItem(results,-1,LVNI_FOCUSED)>=0) {
            DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_TEXT_LINE),hwnd,textLineProc,LPARAM(this));
            return 0;
        }
        if (header->code==NM_CUSTOMDRAW) {
            auto& draw=reinterpret_cast<NMLVCUSTOMDRAW*>(header)->nmcd;
            if (draw.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (draw.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
            const int i=int(draw.dwItemSpec);
            const auto& diff=*report->text;
            const auto& row=diff.rows[rowIndex[i]];
            const bool selected=ListView_GetItemState(results,i,LVIS_SELECTED)!=0;
            const bool hot=hoverList==results && hoverRow==i;
            const auto background=selected?selectionTint():hot?pale:white;
            RECT box=draw.rc;
            SetBkMode(draw.hdc,TRANSPARENT);
            for (int side=0;side<2;++side) {
                const int number=side?row.right:row.left;
                const bool marked=row.changed && number>=0;
                const int gutter=ListView_GetColumnWidth(results,side*2);
                const int next=box.left+gutter+ListView_GetColumnWidth(results,side*2+1);
                box.right=next;
                const auto tint=side?(night?RGB(23,61,43):RGB(227,247,234)):(night?RGB(71,37,41):RGB(255,235,235));
                const auto color=side?(night?RGB(123,225,161):RGB(20,121,68)):(night?RGB(255,156,158):RGB(181,53,57));
                fill(draw.hdc,box,marked && !selected?tint:background);
                if (marked) fill(draw.hdc,{box.left,box.top,box.left+px(3),box.bottom},color);
                if (side) fill(draw.hdc,{box.left,box.top,box.left+1,box.bottom},line);
                if (number>=0) {
                    const auto prefix=marked?(side?L"+ ":L"− "):L"";
                    label(draw.hdc,{box.left,box.top,box.left+gutter-px(9),box.bottom},
                          prefix+to_wstring(number+1),mono,marked?color:muted,DT_RIGHT);
                    box.left+=gutter+px(6);
                    box.right-=px(6);
                    const auto text=diff.lines[side][number].substr(0,4096);
                    SelectObject(draw.hdc,mono);
                    SetTextColor(draw.hdc,ink);
                    DrawTextW(draw.hdc,text.data(),int(text.size()),&box,
                        DT_NOPREFIX|DT_SINGLELINE|DT_VCENTER|DT_EXPANDTABS|DT_END_ELLIPSIS);
                }
                box.left=next;
            }
            return CDRF_SKIPDEFAULT;
        }
        if (header->code==LVN_GETDISPINFOW) {
            auto& item=reinterpret_cast<NMLVDISPINFOW*>(header)->item;
            if (!(item.mask&LVIF_TEXT)) return 0;
            const auto& diff=*report->text;
            const auto& row=diff.rows[rowIndex[item.iItem]];
            const int side=item.iSubItem/2;
            const int number=side?row.right:row.left;
            item.pszText[0]=0;
            if (number<0) return 0;
            if (!(item.iSubItem%2)) {
                lstrcpynW(item.pszText,to_wstring(number+1).c_str(),item.cchTextMax);
                return 0;
            }
            const auto text=diff.lines[side][number];
            const auto length=std::min(int(text.size()),item.cchTextMax-1);
            std::copy_n(text.data(),length,item.pszText);
            item.pszText[length]=0;
        }
        return 0;
    }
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
        tagMenu(point,true);
        return 0;
    }
    if (header->code==NM_DBLCLK && reinterpret_cast<NMITEMACTIVATE*>(header)->iItem>=0)
        toolCommand(tool==Tool::Tags?OpenTagged:LocateItem,0);
    if (header->code!=LVN_GETDISPINFOW) return 0;
    auto& item=reinterpret_cast<NMLVDISPINFOW*>(header)->item;
    const auto& row=report->rows[rowIndex[item.iItem]];
    const auto& path=row.path.empty()?row.other:row.path;
    if (item.mask&LVIF_IMAGE) item.iImage=rowImage(path,row.attributes);
    if (!(item.mask&LVIF_TEXT)) return 0;
    wstring value;
    const bool tagged=tool==Tool::Tags;
    switch (item.iSubItem) {
    case 0:
        value=tool==Tool::Compare?path.lexically_relative(row.path.empty()?report->right:report->root).wstring():
            path.has_filename()?path.filename().wstring():path.native();
        break;
    case 1:
        if (tool==Tool::Compare) value=tr(differences[int(row.difference)]);
        if (tagged) value=row.difference==Difference::Unreadable?tr(Text::Unavailable):typeName(path,row.attributes);
        break;
    case 2:
        if (row.path.empty() || (tagged && row.difference==Difference::Unreadable)) break;
        if (tool==Tool::Tags && row.directory()) break;
        value=row.directory()?tr(Text::Folder):formatSize(row.size);
        break;
    case 3:
        if (tagged) value=path.parent_path().wstring();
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
        if (tool==Tool::Space && fileRanking()) {
            paths.push_back(spaceFiles[i]->path);
            continue;
        }
        if (tool==Tool::Space && reportFilter!=0) continue;
        const auto& row=report->rows[rowIndex[i]];
        paths.push_back(right || row.path.empty()?row.other:row.path);
    }
    return paths;
}

void Window::scheduleTags() {
    if ((tags.empty() && pins.empty()) || liveWindows.empty()) return;
    SetTimer(liveWindows.front()->hwnd,83,450,nullptr);
}

static Path resolveTag(const Path& root,Bytes id) {
    constexpr auto share=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;
    const auto directory=CreateFileW(root.c_str(),FILE_READ_ATTRIBUTES,share,nullptr,OPEN_EXISTING,
                                     FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if (directory==INVALID_HANDLE_VALUE) return {};
    FILE_ID_DESCRIPTOR descriptor{};
    descriptor.dwSize=sizeof(descriptor);
    descriptor.Type=FileIdType;
    descriptor.FileId.QuadPart=id;
    const auto file=OpenFileById(directory,&descriptor,FILE_READ_ATTRIBUTES,share,nullptr,
                                 FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT);
    CloseHandle(directory);
    if (file==INVALID_HANDLE_VALUE) return {};
    wstring path(32768,L'\0');
    const auto length=GetFinalPathNameByHandleW(file,path.data(),DWORD(path.size()),VOLUME_NAME_DOS);
    CloseHandle(file);
    if (!length || length>=path.size()) return {};
    path.resize(length);
    if (path.starts_with(L"\\\\?\\")) path.erase(0,4);
    if (StrStrIW(path.c_str(),L"\\$Recycle.Bin\\")) return {};
    return path;
}

void Window::reviewTags() {
    if (tags.empty() && pins.empty()) return;
    if (tagReview || std::ranges::any_of(liveWindows,[](Window* w){return bool(w->transfer);})) {
        scheduleTags();
        return;
    }
    std::map<Path,DWORD,PathOrder> volumes;
    for (const auto& drive:drives) {
        if (!drive.volume->ready || !drive.volume->serial || drive.volume->kind==DRIVE_REMOTE) continue;
        volumes.emplace(drive.path,drive.volume->serial);
    }
    tagReview=std::make_shared<TagReview>();
    tagReview->before=tags;
    tagReview->pins=pins;
    tagReview->ids=pinIDs;
    std::thread([work=tagReview,volumes=std::move(volumes),hints=std::move(tagRenames),window=hwnd] {
        SetThreadPriority(GetCurrentThread(),THREAD_MODE_BACKGROUND_BEGIN);
        SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
        const auto resolve=[&](const Path& path,FileTag& tag)->Path {
            Path hinted;
            if (!hints.empty()) {
                for (auto parent=path;parent.has_relative_path();parent=parent.parent_path()) {
                    const auto moved=hints.find(parent);
                    if (moved==hints.end()) continue;
                    hinted=moved->second;
                    if (parent!=path) hinted/=path.lexically_relative(parent);
                    break;
                }
            }
            auto drive=volumes.find(path.root_path());
            if (tag.serial && (drive==volumes.end() || drive->second!=tag.serial)) {
                const auto sameVolume=[&](const auto& volume){return volume.second==tag.serial;};
                if (std::ranges::count_if(volumes,sameVolume)!=1) return path;
                drive=std::ranges::find_if(volumes,sameVolume);
            }
            if (drive==volumes.end()) return !tag.serial && !hinted.empty()?hinted:path;
            const auto next=drive->first/path.relative_path();
            DWORD serial{};
            Bytes id{};
            if (!hinted.empty() && hinted.root_name()==next.root_name() && !StrStrIW(hinted.c_str(),L"\\$Recycle.Bin\\") &&
                identity(hinted,serial,id) && drive->second==serial &&
                (!tag.id || id==tag.id || GetFileAttributesW(next.c_str())==INVALID_FILE_ATTRIBUTES)) {
                tag={tag.mask,serial,id};
                return hinted;
            }
            const bool found=identity(next,serial,id);
            if (found && serial==drive->second && (!tag.id || tag.id==id)) {
                tag={tag.mask,serial,id};
                return next;
            }
            if (!tag.id) return next;
            const auto moved=resolveTag(drive->first,tag.id);
            tag.replaced=found;
            if (moved.empty() || !identity(moved,serial,id) || serial!=tag.serial || id!=tag.id) return next;
            tag.replaced=false;
            return moved;
        };
        for (const auto& [path,records]:work->before) {
            if (work.use_count()==1) return;
            for (auto tag:records) {
                const auto next=resolve(path,tag);
                work->after[next].push_back(tag);
            }
        }
        for (const auto& path:work->pins) {
            if (work.use_count()==1) return;
            const auto old=work->ids.find(path);
            auto file=old==work->ids.end()?FileTag{}:old->second;
            const auto next=resolve(path,file);
            work->updated.push_back(next);
            if (file.serial) work->resolved.emplace(next,file);
        }
        work->ready=true;
        PostMessageW(window,TagsReviewed,0,0);
    }).detach();
}

void Window::finishTags() {
    if (!tagReview || !tagReview->ready) return;
    const auto work=std::move(tagReview);
    if (work->pins==pins && work->ids==pinIDs && (work->pins!=work->updated || work->ids!=work->resolved)) {
        pins=std::move(work->updated);
        pinIDs=std::move(work->resolved);
        saveSettings(L"pinPaths");
    }
    if (work->before==work->after) return;
    saveSettings(L"tags",{},[&] {
        if (tags!=work->before) {
            scheduleTags();
            return false;
        }
        tags=std::move(work->after);
        return true;
    });
    refreshTagSearch();
    for (auto& p:panes) InvalidateRect(p.list,nullptr,FALSE);
    if (tool==Tool::Tags) beginReport(tab().path);
}

void Window::updateTagPaths(const Changes& changes,bool reverse) {
    if (changes.empty() || (tags.empty() && pins.empty())) return;
    std::unordered_map<wstring,Path> moved;
    for (const auto& change:changes) {
        const auto& from=reverse?change.after:change.before;
        moved.emplace(lower(from.native()),reverse?change.before:change.after);
    }
    bool pinsChanged=false;
    PinIDs identities;
    for (auto& pin:pins) {
        const auto old=pinIDs.find(pin);
        for (auto parent=pin;parent.has_relative_path();parent=parent.parent_path()) {
            const auto found=moved.find(lower(parent.native()));
            if (found==moved.end()) continue;
            if (found->second.empty() || pinUnavailable(pin)) break;
            const auto suffix=parent==pin?Path{}:pin.lexically_relative(parent);
            pin=found->second;
            if (!suffix.empty()) pin/=suffix;
            pinsChanged=true;
            break;
        }
        if (old!=pinIDs.end() && old->first.root_name()==pin.root_name()) identities.emplace(pin,old->second);
    }
    if (pinsChanged) {
        pinIDs=std::move(identities);
        saveSettings(L"pinPaths");
        scheduleTags();
    }
    if (tags.empty()) return;
    saveSettings(L"tags",{},[&] {
        TagMap updated;
        bool changed=false;
        for (const auto& [path,records]:tags) {
            auto next=path;
            for (auto parent=path;parent.has_relative_path();parent=parent.parent_path()) {
                const auto found=moved.find(lower(parent.native()));
                if (found==moved.end()) continue;
                changed=true;
                next=found->second;
                if (!next.empty() && parent!=path) next/=path.lexically_relative(parent);
                break;
            }
            const auto serial=tagVolume(path);
            for (auto record:records) {
                if (record.serial && record.serial!=serial) {
                    updated[path].push_back(record);
                    continue;
                }
                if (next.empty()) continue;
                if (path.root_name()!=next.root_name()) {
                    record.serial=tagVolume(next);
                    record.id=0;
                }
                updated[next].push_back(record);
            }
        }
        if (!changed) return false;
        tags=std::move(updated);
        return true;
    });
    if (tool==Tool::Tags) beginReport(tab().path);
}

Job planSync(const Analysis& report,const vector<size_t>& rows,bool toRight,bool replace) {
    Job job{Copy,{},toRight?report.right:report.root};
    job.remoteRevision=report.remoteRevision;
    job.sync=std::make_shared<FolderSync>();
    auto& plan=*job.sync;
    plan.root=toRight?report.root:report.right;
    const auto missing=toRight?Difference::Left:Difference::Right;
    std::unordered_set<wstring> conflicts;
    for (const auto& row:report.rows) {
        if (row.difference==Difference::Type)
            conflicts.insert(lower((toRight?row.path:row.other).native()));
    }
    for (const auto i:rows) {
        const auto& row=report.rows[i];
        const bool changed=row.difference==Difference::Content;
        if (row.difference!=missing && !(replace && changed)) continue;
        const auto& source=toRight?row.path:row.other;
        if (!conflicts.empty()) {
            auto parent=source.parent_path();
            while (parent.has_relative_path() && parent!=plan.root && !conflicts.contains(lower(parent.native())))
                parent=parent.parent_path();
            if (parent!=plan.root && parent.has_relative_path()) continue;
        }
        const auto size=toRight?row.size:row.second;
        job.sources.push_back(source);
        plan.items.push_back({size,toRight?row.second:row.size,toRight?row.modified:row.otherModified,
                              toRight?row.otherModified:row.modified,row.directory(),changed});
        if (changed && report.remoteRevision) {
            const auto tag=report.remoteTags.find(isRemote(row.path)?row.path:row.other);
            if (tag!=report.remoteTags.end()) plan.items.back().remoteTag=tag->second;
        }
        plan.bytes+=size;
        if (changed) ++plan.replacements;
    }
    return job;
}

static INT_PTR CALLBACK compareProc(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_INITDIALOG) {
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        auto& owner=*reinterpret_cast<Window*>(l);
        SetWindowTextW(dialog,tr(Text::CompareTitle));
        SetDlgItemTextW(dialog,ID_LABEL_LEFT,tr(Text::LeftPath));
        SetDlgItemTextW(dialog,ID_LABEL_RIGHT,tr(Text::RightPath));
        const bool comparing=owner.tool==Tool::Compare;
        SetDlgItemTextW(dialog,ID_COMPARE_LEFT,(comparing?owner.report->root:owner.panes[0].current().path).c_str());
        SetDlgItemTextW(dialog,ID_COMPARE_RIGHT,(comparing?owner.report->right:owner.panes[1].current().path).c_str());
        SetDlgItemTextW(dialog,ID_COMPARE_SKIP,owner.exclusions.c_str());
        SendDlgItemMessageW(dialog,ID_COMPARE_SKIP,EM_SETCUEBANNER,TRUE,LPARAM(L"*.tmp;*.log;node_modules;.git"));
        SetDlgItemTextW(dialog,ID_MODE_HINT,tr(Text::QuickHint));
        SetDlgItemTextW(dialog,ID_SKIP_HINT,tr(Text::OmitPatterns));
        SetDlgItemTextW(dialog,IDOK,tr(Text::Compare));
        SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Cancel));
        for (auto key:{Text::DeepCompare,Text::QuickCompare})
            SendDlgItemMessageW(dialog,ID_COMPARE_MODE,CB_ADDSTRING,0,LPARAM(tr(key)));
        SendDlgItemMessageW(dialog,ID_COMPARE_MODE,CB_SETCURSEL,owner.quickCompare,0);
        owner.preset(dialog,0,false);
        return TRUE;
    }
    if (msg!=WM_COMMAND) return FALSE;
    auto& owner=*reinterpret_cast<Window*>(GetWindowLongPtrW(dialog,DWLP_USER));
    const int id=LOWORD(w);
    if ((id==ID_RULES && HIWORD(w)==CBN_SELCHANGE) || id==ID_RULE_SAVE || id==ID_RULE_DELETE)
        owner.preset(dialog,id,false);
    if (id==IDCANCEL) EndDialog(dialog,id);
    if (id!=IDOK) return TRUE;
    const Path left=controlText(GetDlgItem(dialog,ID_COMPARE_LEFT));
    const Path right=controlText(GetDlgItem(dialog,ID_COMPARE_RIGHT));
    if ((!isRemote(left) && !left.is_absolute()) || (!isRemote(right) && !right.is_absolute())) {
        showError(dialog,tr(Text::UnsupportedLink));
        return TRUE;
    }
    if (isRemote(left) && isRemote(right)) {
        showError(dialog,tr(Text::RemoteLocal));
        return TRUE;
    }
    owner.quickCompare=SendDlgItemMessageW(dialog,ID_COMPARE_MODE,CB_GETCURSEL,0,0)==1;
    owner.exclusions=controlText(GetDlgItem(dialog,ID_COMPARE_SKIP));
    EndDialog(dialog,id);
    owner.showTool(Tool::Compare,left,right);
    return TRUE;
}

void Window::compareOptions() {
    DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_COMPARE_OPTS),hwnd,compareProc,LPARAM(this));
}

void Window::toolCommand(Command action,int index) {
    if (action==SyncFolders) {
        if (tool!=Tool::Compare || scanning || report->cancelled || !report->issue.empty()) return;
        if (!index) {
            Popup menu;
            menu.add(1,tr(Text::FillRight),L"\uE72A");
            menu.add(2,tr(Text::SyncRight),L"\uE72A");
            menu.divider();
            menu.add(3,tr(Text::FillLeft),L"\uE72B");
            menu.add(4,tr(Text::SyncLeft),L"\uE72B");
            POINT point;
            GetCursorPos(&point);
            return openMenu(std::move(menu),point,SyncFolders);
        }
        if (under(report->root,report->right) || under(report->right,report->root))
            return showError(hwnd,tr(Text::SyncOverlap));
        const bool toRight=index<=2;
        const bool replace=index==2 || index==4;
        const bool selected=ListView_GetSelectedCount(results)!=0;
        vector<size_t> chosen;
        if (selected) {
            for (int i=ListView_GetNextItem(results,-1,LVNI_SELECTED);i>=0;) {
                const auto& row=report->rows[rowIndex[i]];
                chosen.push_back(rowIndex[i]);
                const auto& path=toRight?row.path:row.other;
                if (row.directory() && !path.empty()) {
                    while (i+1<int(rowIndex.size())) {
                        const auto& next=report->rows[rowIndex[i+1]];
                        if (!under(toRight?next.path:next.other,path)) break;
                        chosen.push_back(rowIndex[++i]);
                    }
                }
                i=ListView_GetNextItem(results,i,LVNI_SELECTED);
            }
        }
        auto job=planSync(*report,selected?chosen:rowIndex,toRight,replace);
        if (job.sources.empty()) {
            MessageBoxW(hwnd,tr(Text::SyncEmpty),tr(Text::SyncFolders),MB_OK|MB_ICONINFORMATION);
            return;
        }
        const auto& plan=*job.sync;
        wstring message=tr(selected?Text::SyncSelection:Text::SyncVisible);
        message+=L"\n\n"+plan.root.native()+L"\n→ "+job.target.native()+L"\n\n";
        message+=tr(Text::SyncNew)+to_wstring(job.sources.size()-plan.replacements)+L"    "+
            tr(Text::SyncReplace)+to_wstring(plan.replacements)+L"    "+formatSize(plan.bytes);
        if (report->quick) message+=L"\n"+wstring(tr(Text::QuickHint));
        if (plan.replacements) message+=L"\n"+wstring(tr(Text::SyncOverwrite));
        message+=L"\n\n"+wstring(tr(Text::SyncKeep));
        if (MessageBoxW(hwnd,message.c_str(),tr(Text::SyncFolders),MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) return;
        tasks=true;
        showTool(Tool::Browse);
        return queue(std::move(job));
    }
    if (action==ShowTag) {
        scheduleTags();
        tagFilter=index;
        if (tool==Tool::Tags) return beginReport(tab().path);
        return showTool(Tool::Tags);
    }
    if (action==RemoveTag) return changeTags(tagFilter,true);
    if (action==EditTags) {
        POINT point;
        GetCursorPos(&point);
        return tagMenu(point,false);
    }
    if (action==ShowTool) return showTool(Tool(index));
    if (tool==Tool::TextDiff && (action==LocateItem || action==LocateRight)) {
        const int count=int(rowIndex.size());
        const int step=action==LocateRight?1:-1;
        const int current=ListView_GetNextItem(results,-1,LVNI_FOCUSED);
        int next=current<0 && step<0?0:current;
        for (int visited=0;visited<count;++visited) {
            next=(next+step+count)%count;
            if (!report->text->rows[rowIndex[next]].changed) continue;
            ListView_SetItemState(results,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemState(results,next,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_EnsureVisible(results,next,FALSE);
            SetFocus(results);
            break;
        }
        return;
    }
    if (action==PickRoot || action==PickRight) {
        if (tool==Tool::TextDiff) {
            const bool left=action==PickRoot;
            const auto& previous=left?report->root:report->right;
            const auto folder=previous.empty()?panes[!left && dual].current().path:previous.parent_path();
            wchar_t file[32768]{};
            OPENFILENAMEW picker{sizeof(picker)};
            picker.hwndOwner=hwnd;
            picker.lpstrTitle=tr(left?Text::PickLeftFile:Text::PickRightFile);
            picker.lpstrFile=file;
            picker.nMaxFile=ARRAYSIZE(file);
            picker.lpstrInitialDir=isRemote(folder)?nullptr:folder.c_str();
            picker.Flags=OFN_NOCHANGEDIR|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_EXPLORER;
            if (!GetOpenFileNameW(&picker)) return;
            reportFilter=0;
            return beginReport(left?Path(file):report->root,left?report->right:Path(file));
        }
        const auto path=chooseFolder(hwnd,action==PickRight?tr(Text::ChooseRight):tr(Text::ChooseScan));
        if (path.empty()) return;
        return beginReport(action==PickRoot?path:report->root,action==PickRight?path:report->right);
    }
    if (action==ScanAgain) {
        if (tool==Tool::Tags) scheduleTags();
        spaceHistory.clear();
        return beginReport(report->root,report->right);
    }
    if (action==CancelScan) {
        if (!scanning) return;
        if (tool==Tool::Space && report->ready) return updateSpace();
        if (tool==Tool::Space) separateSpaceResult();
        report->cancelled=true;
        if (tool==Tool::Space) updateSpace();
        return;
    }
    if (action==SpaceUp) {
        if (spaceGroup>=0) {
            spaceGroup=-1;
            return displaySpace(true);
        }
        if (reportFilter!=0) return toolCommand(FilterReport,0);
        if (report->root.has_relative_path()) beginReport(report->root.parent_path());
        return;
    }
    if (action==SpaceThreshold) {
        threshold=index;
        return displaySpace(true);
    }
    if (action==SpaceSkipped) return skippedItems();
    if (action==SpaceDrill && reportFilter>=2 && spaceGroup<0) {
        const int selected=ListView_GetNextItem(results,-1,LVNI_SELECTED);
        if (selected<0) return;
        spaceGroup=int(rowIndex[selected]);
        return displaySpace(true);
    }
    if (action==FilterReport) {
        if (scanning && tool!=Tool::Space) return;
        filterFrom+=(reportFilter-filterFrom)*filterMotion.value;
        reportFilter=index;
        play(filterMotion,350);
        if (tool==Tool::Space) {
            spaceGroup=-1;
            return displaySpace(true);
        }
        return displayRows();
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
    if (action==SpacePreview) {
        navigate(paths.front().parent_path(),false,paths.front());
        if (!preview) command(Preview);
        return;
    }
    if (action==SpaceDrill && !fileRanking() && report->rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]].directory())
        return beginReport(paths.front());
    if (action==LocateItem || action==LocateRight || action==SpaceDrill) {
        const bool compare=tool==Tool::Compare && dual;
        const auto& path=paths.front();
        const bool right=compare && path==report->rows[rowIndex[ListView_GetNextItem(results,-1,LVNI_SELECTED)]].other;
        if (tool==Tool::Space) return navigate(path.parent_path(),false,path);
        showTool(Tool::Browse);
        if (compare) focus(int(right));
        return navigate(path.parent_path(),false,path);
    }
    if (action==RenameTagged) return renameSelection(paths);
    if (action==CopyTagged || action==MoveTagged) {
        const auto target=chooseFolder(hwnd,action==MoveTagged?tr(Text::MoveSelected):tr(Text::CopySelected));
        if (target.empty()) return;
        if (action==MoveTagged && MessageBoxW(hwnd,(tr(Text::MovePrefix)+to_wstring(paths.size())+tr(Text::MoveSuffix)+
            target.wstring()+tr(Text::Question)).c_str(),tr(Text::MoveFiles),MB_OKCANCEL|MB_ICONQUESTION)!=IDOK) return;
        tasks=true;
        showTool(Tool::Browse);
        queue({action==MoveTagged?Cut:Copy,std::move(paths),target});
    }
}
