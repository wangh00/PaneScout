#include "glass.h"
#include "app/update.h"
#include "ids.h"
#include <windowsx.h>
#include <commdlg.h>
#include <objidl.h>
#include <gdiplus.h>

namespace {
constexpr int presets[]{0,1,7,30};
constexpr int fields[]{ID_NAME,ID_TYPES,ID_MIN,ID_MAX,ID_DAYS,ID_QUERY_CONTENT};
constexpr Text regions[]{Text::SideBar,Text::TopBar,Text::MainArea};

wstring skipReason(const SkippedPath& item) {
    if (item.tag==IO_REPARSE_TAG_SYMLINK) return tr(Text::SkipSymlink);
    if (item.tag==IO_REPARSE_TAG_MOUNT_POINT) return tr(Text::SkipJunction);
    if (!item.error) {
        if (!item.tag) return tr(Text::SkipReparse);
        wchar_t tag[16];
        swprintf_s(tag,L"  0x%08X",item.tag);
        return tr(Text::SkipReparse)+wstring(tag);
    }
    wstring reason;
    switch (item.error) {
    case ERROR_ACCESS_DENIED: reason=tr(Text::SkipDenied); break;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: reason=tr(Text::SkipMissing); break;
    case ERROR_SHARING_VIOLATION: reason=tr(Text::SkipBusy); break;
    default:
        reason=errorText(item.error);
        reason.resize(reason.find_last_not_of(L"\r\n ")+1);
    }
    if (item.partial) reason=wstring(tr(Text::SkipInterrupted))+L" · "+reason;
    return reason+L"  ("+to_wstring(item.error)+L")";
}

struct SkipList {
    Window& owner;
    HWND dialog{},list{};
    int filter=ID_SKIP_ALL;
    size_t loaded=0;
    bool scanning=false;
    vector<size_t> rows,targets;
    std::shared_ptr<Analysis> retry;
    wstring status;

    ~SkipList() {
        if (retry) retry->cancelled=true;
    }

    bool retryable(const SkippedPath& item) const {
        return item.error && !item.partial && item.path!=owner.report->root;
    }

    void changed() {
        const auto& items=owner.report->details.items;
        const int first=ListView_GetNextItem(list,-1,LVNI_SELECTED);
        const auto* item=first<0?nullptr:items[rows[first]].get();
        ShowWindow(GetDlgItem(dialog,ID_SKIP_PATH),item?SW_SHOWNA:SW_HIDE);
        if (item) SetDlgItemTextW(dialog,ID_SKIP_PATH,item->path.c_str());
        EnableWindow(GetDlgItem(dialog,ID_SKIP_COPY),item!=nullptr);
        SetDlgItemTextW(dialog,ID_SKIP_RETRY,tr(item?Text::SkipRetryPick:Text::SkipRetry));
        bool enabled=false;
        if (!item) enabled=std::ranges::any_of(rows,[&](size_t i){return retryable(*items[i]);});
        for (int i=first;i>=0 && !enabled;i=ListView_GetNextItem(list,i,LVNI_SELECTED))
            enabled=retryable(*items[rows[i]]);
        EnableWindow(GetDlgItem(dialog,ID_SKIP_RETRY),enabled && !owner.scanning && !retry);
        EnableWindow(GetDlgItem(dialog,ID_SKIP_RESCAN),!retry);
        status.clear();
        const auto selected=ListView_GetSelectedCount(list);
        if (selected>1) status=tr(Text::Selected)+to_wstring(selected)+tr(Text::Items);
        if (selected==1 && !item->error) status=tr(Text::SkipLinkHint);
        if (selected==1 && item->error && !retryable(*item)) status=tr(Text::SkipFullHint);
        InvalidateRect(dialog,nullptr,FALSE);
    }

    void refresh(bool reset) {
        const auto& job=*owner.report;
        const auto& items=job.details.items;
        if (reset) {
            ListView_SetItemCount(list,0);
            rows.clear();
            loaded=0;
        }
        for (;loaded<items.size();++loaded) {
            const bool link=!items[loaded]->error;
            if (filter==ID_SKIP_ERRORS && link) continue;
            if (filter==ID_SKIP_LINKS && !link) continue;
            rows.push_back(loaded);
        }
        scanning=owner.scanning;
        ListView_SetItemCountEx(list,int(rows.size()),LVSICF_NOSCROLL);
        InvalidateRect(list,nullptr,FALSE);
        SetDlgItemTextW(dialog,ID_SKIP_ALL,(tr(Text::All)+wstring(L"  ")+to_wstring(job.skipped)).c_str());
        SetDlgItemTextW(dialog,ID_SKIP_ERRORS,(tr(Text::SkipErrors)+wstring(L"  ")+to_wstring(job.skipped-job.links)).c_str());
        SetDlgItemTextW(dialog,ID_SKIP_LINKS,(tr(Text::SkipLinks)+wstring(L"  ")+to_wstring(job.links)).c_str());
        changed();
    }

    void copy() {
        vector<Path> paths;
        for (int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);i>=0;i=ListView_GetNextItem(list,i,LVNI_SELECTED))
            paths.push_back(owner.report->details.items[rows[i]]->path);
        if (paths.empty() || !clipboard(dialog,CopyPath,paths)) return;
        status=tr(Text::SkipCopied)+wstring(L"  ·  ")+to_wstring(paths.size());
        InvalidateRect(dialog,nullptr,FALSE);
    }

    void startRetry() {
        vector<Path> paths;
        targets.clear();
        const bool selected=ListView_GetSelectedCount(list)!=0;
        for (int i=0;i<int(rows.size());++i) {
            if (selected && !ListView_GetItemState(list,i,LVIS_SELECTED)) continue;
            const auto& item=*owner.report->details.items[rows[i]];
            if (!retryable(item)) continue;
            paths.push_back(item.path);
            targets.push_back(rows[i]);
        }
        retry=std::make_shared<Analysis>();
        retry->tool=Tool::Space;
        retry->hidden=owner.report->hidden;
        std::thread(&Analysis::retryFolders,retry,std::move(paths)).detach();
        changed();
        SetTimer(dialog,2,100,nullptr);
    }

    void tick() {
        if (retry && !retry->ready) {
            InvalidateRect(dialog,nullptr,FALSE);
            return;
        }
        if (retry) {
            const auto failed=std::ranges::count_if(retry->pending.changes,[](const auto& change) {
                return change.skipped!=0;
            });
            ListView_SetItemCount(list,0);
            owner.applySpaceRetry(*retry,targets);
            retry.reset();
            refresh(true);
            status=tr(Text::SkipSuccess)+to_wstring(targets.size()-failed)+L"     "+tr(Text::SkipFailed)+to_wstring(failed);
        }
        if (scanning!=owner.scanning || loaded!=owner.report->details.items.size()) refresh(false);
        if (!owner.scanning) KillTimer(dialog,2);
    }

    void notify(NMHDR& header) {
        if (header.code==LVN_ITEMCHANGED || header.code==LVN_ODSTATECHANGED) {
            changed();
            return;
        }
        if (header.code==LVN_KEYDOWN) {
            const auto key=reinterpret_cast<const NMLVKEYDOWN&>(header).wVKey;
            if (GetKeyState(VK_CONTROL)>=0) return;
            if (key=='C') copy();
            if (key=='A') ListView_SetItemState(list,-1,LVIS_SELECTED,LVIS_SELECTED);
            return;
        }
        if (header.code==LVN_GETDISPINFOW) {
            const auto& view=reinterpret_cast<const NMLVDISPINFOW&>(header).item;
            if (!(view.mask&LVIF_TEXT)) return;
            const auto& item=*owner.report->details.items[rows[view.iItem]];
            const auto value=view.iSubItem==0?item.path.native():skipReason(item);
            lstrcpynW(view.pszText,value.c_str(),view.cchTextMax);
            return;
        }
        if (header.code!=NM_CUSTOMDRAW) return;
        const auto& paint=reinterpret_cast<const NMCUSTOMDRAW&>(header);
        if (paint.dwDrawStage==CDDS_PREPAINT) {
            SetWindowLongPtrW(dialog,DWLP_MSGRESULT,CDRF_NOTIFYITEMDRAW|CDRF_NOTIFYPOSTPAINT);
            return;
        }
        if (paint.dwDrawStage==CDDS_POSTPAINT && rows.empty()) {
            RECT area;
            GetClientRect(list,&area);
            label(paint.hdc,area,tr(Text::SkipNoItems),owner.font,muted,DT_CENTER);
        }
        if (paint.dwDrawStage!=CDDS_ITEMPREPAINT) return;
        const int i=int(paint.dwItemSpec);
        const auto& item=*owner.report->details.items[rows[i]];
        const bool selected=ListView_GetItemState(list,i,LVIS_SELECTED)!=0;
        const bool hot=ListView_GetHotItem(list)==i;
        RECT box;
        ListView_GetItemRect(list,i,&box,LVIR_BOUNDS);
        const auto shade=i%2?panel:white;
        fill(paint.hdc,box,selected?line:hot?pale:shade);
        SetBkMode(paint.hdc,TRANSPARENT);
        const int split=ListView_GetColumnWidth(list,0);
        const auto color=night?muted:item.error?RGB(146,87,37):RGB(85,102,128);
        const auto icon=item.error?L"\uE7BA":L"\uE71B";
        label(paint.hdc,{0,box.top,owner.px(34),box.bottom},selected?L"\uE73E":icon,owner.symbolSmall,selected?ink:color,DT_CENTER);
        RECT pathBox{owner.px(36),box.top,split-owner.px(14),box.bottom};
        SelectObject(paint.hdc,owner.font);
        SIZE size;
        GetTextExtentPoint32W(paint.hdc,item.path.c_str(),int(item.path.native().size()),&size);
        const auto name=size.cx<=pathBox.right-pathBox.left?item.path.native():
            L"…\\"+item.path.lexically_relative(owner.report->root).native();
        label(paint.hdc,pathBox,name,owner.font,ink,DT_PATH_ELLIPSIS);
        label(paint.hdc,{split,box.top,box.right-owner.px(7),box.bottom},skipReason(item),owner.captionFont,color);
        SetWindowLongPtrW(dialog,DWLP_MSGRESULT,CDRF_SKIPDEFAULT);
    }
};

struct QuickList {
    HWND list{};
    vector<Path> paths;
    size_t pinnedCount=0;
    vector<size_t> changed;

    auto find(const Path& path) const {
        return std::ranges::find_if(paths,[&](const Path& item){return !_wcsicmp(item.c_str(),path.c_str());});
    }

    void add(const Path& path,bool checked) {
        const auto index=paths.size();
        paths.push_back(path);
        SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(path.c_str()));
        if (checked) SendMessageW(list,LB_SETSEL,TRUE,index);
    }

    void choose(HWND dialog) {
        const auto path=chooseFolder(dialog,tr(Text::AddQuickFolder));
        if (path.empty()) return;
        const auto found=find(path);
        const auto index=found-paths.begin();
        if (found==paths.end()) add(path,false);
        SendMessageW(list,LB_SETSEL,TRUE,index);
        SendMessageW(list,LB_SETCARETINDEX,index,FALSE);
        SetFocus(list);
    }
};

struct DialogPanel {
    Window& owner;
    Query* query=nullptr;
    SkipList* skipped=nullptr;
    QuickList* quick=nullptr;
    static constexpr int rail=172;
    static constexpr int sections[]{ID_GENERAL_PAGE,ID_APPEARANCE,ID_FILES_PAGE,ID_SIZE_PAGE,
                                    ID_SEARCH_PAGE,ID_NETWORK_PAGE,ID_CUSTOMIZE,ID_UPDATES,ID_ABOUT_PAGE};
    static constexpr Text pages[]{Text::GeneralPage,Text::StylePage,Text::FilesPage,Text::FolderSizes,
                                  Text::Search,Text::BrowseNetwork,Text::KeysPage,Text::Updates,Text::AboutPage};
    static constexpr Command actions[]{Fast,Search,SearchHelp,RemoteConnections,NetworkPlaces,MapDrive};
    int page=ID_GENERAL_PAGE;
    int inset=0;
    int commandRow=0;
    bool styleChanged=false;
    HWND dialog{};
    DialogShade shade;
    HDC background{};
    HBITMAP bitmap{};
    RECT frame{};
    RECT inputs[std::size(fields)]{};
    double start=0;
    float visibility=1,closeFrom=1;
    int result=0;
    LPCWSTR error=nullptr;

    ~DialogPanel() {
        DeleteDC(background);
        DeleteObject(bitmap);
    }

    int px(int value) const { return owner.px(value); }
    RECT box(int left,int top,int right,int bottom) const {
        return {px(left+inset),px(top),px(right+inset),px(bottom)};
    }

    void paintGlass(int width,int height) {
        owner.frostBackdrop(background,frame);
        using namespace Gdiplus;
        Graphics g(background);
        LinearGradientBrush tint(Point(0,0),Point(0,height),Color(night?0xce252830:0xace6ebf1),Color(night?0xf21d1e22:0xe5f7f7f8));
        g.FillRectangle(&tint,0,0,width,height);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        GraphicsPath rim;
        const int d=px(44);
        rim.AddArc(1,1,d,d,180,90);
        rim.AddArc(width-d-2,1,d,d,270,90);
        rim.AddArc(width-d-2,height-d-2,d,d,0,90);
        rim.AddArc(1,height-d-2,d,d,90,90);
        rim.CloseFigure();
        Pen shadow(Color(0x6632363b),3.f);
        Pen light(Color(night?0x60ffffff:0xf4ffffff),1.6f);
        g.DrawPath(&shadow,&rim);
        g.DrawPath(&light,&rim);
        SetBkMode(background,TRANSPARENT);
    }

    void setup() {
        if (!skipped && !quick && !query) inset=rail;
        const int width=px(skipped?720:query?520:432+inset),height=px(skipped?488:query?442:512);
        frame=centerDialog(dialog,width,height);
        SetWindowRgn(dialog,CreateRoundRectRgn(0,0,width+1,height+1,px(44),px(44)),FALSE);
        const auto dc=GetDC(dialog);
        background=CreateCompatibleDC(dc);
        bitmap=CreateCompatibleBitmap(dc,width,height);
        SelectObject(background,bitmap);
        ReleaseDC(dialog,dc);
        paintGlass(width,height);
        start=animationTime();
        visibility=owner.animate?0.f:1.f;
        shade.open(dialog,visibility);
        SetLayeredWindowAttributes(dialog,0,owner.animate?1:255,LWA_ALPHA);
        if (owner.animate) SetTimer(dialog,1,15,nullptr);
        if (quick) {
            SetWindowTextW(dialog,tr(Text::EditQuickAccess));
            SetDlgItemTextW(dialog,ID_QUERY_CLOSE,tr(Text::Close));
            SetDlgItemTextW(dialog,ID_ADD_PIN,tr(Text::AddQuickFolder));
            SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Cancel));
            SetDlgItemTextW(dialog,IDOK,tr(Text::Done));
            button(ID_QUERY_CLOSE,box(377,15,410,48));
            button(ID_ADD_PIN,box(22,454,188,494));
            button(IDCANCEL,box(212,454,306,494));
            button(IDOK,box(316,454,410,494));
            quick->list=GetDlgItem(dialog,ID_ROWS);
            const int rowHeight=px(54);
            SendMessageW(quick->list,LB_SETITEMHEIGHT,0,rowHeight);
            MoveWindow(quick->list,px(22),px(60),px(388),7*rowHeight,FALSE);
            for (const auto& path:owner.pins) quick->add(path,true);
            quick->pinnedCount=quick->paths.size();
            for (const auto& place:owner.places)
                if (!place.path.empty() && quick->find(place.path)==quick->paths.end()) quick->add(place.path,false);
            return;
        }
        if (skipped) {
            skipped->dialog=dialog;
            skipped->list=GetDlgItem(dialog,ID_ROWS);
            SetWindowTextW(dialog,tr(Text::SpaceSkipTitle));
            SetDlgItemTextW(dialog,ID_QUERY_CLOSE,tr(Text::Close));
            SetDlgItemTextW(dialog,ID_SKIP_COPY,tr(Text::CopyPath));
            SetDlgItemTextW(dialog,ID_SKIP_RESCAN,tr(Text::SkipRescan));
            label(background,box(26,14,470,49),tr(Text::SpaceSkipTitle),owner.titleFont,ink);
            button(ID_QUERY_CLOSE,box(663,15,696,48));
            owner.glass(background,box(24,58,632,96),Material::Input);
            button(ID_SKIP_ALL,box(26,60,156,94));
            button(ID_SKIP_ERRORS,box(156,60,368,94));
            button(ID_SKIP_LINKS,box(368,60,630,94));
            owner.glass(background,box(22,106,698,359),Material::Panel);
            label(background,box(42,106,457,136),tr(Text::SkipPath),owner.captionFont,muted);
            label(background,box(456,106,690,136),tr(Text::SkipReason),owner.captionFont,muted);
            const auto list=skipped->list;
            button(ID_ROWS,box(28,136,692,350));
            ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
            ListView_SetImageList(list,owner.images,LVSIL_SMALL);
            SendMessageW(list,WM_SETFONT,reinterpret_cast<WPARAM>(owner.font),FALSE);
            column(list,0,tr(Text::SkipPath),px(428));
            column(list,1,tr(Text::SkipReason),px(214));
            owner.glass(background,box(24,368,696,402),Material::Input);
            button(ID_SKIP_PATH,box(37,374,683,396));
            SendDlgItemMessageW(dialog,ID_SKIP_PATH,WM_SETFONT,reinterpret_cast<WPARAM>(owner.captionFont),FALSE);
            label(background,box(37,368,683,402),tr(Text::SkipChoose),owner.captionFont,muted);
            button(ID_SKIP_COPY,box(24,432,184,471));
            button(ID_SKIP_RETRY,box(382,432,530,471));
            button(ID_SKIP_RESCAN,box(540,432,696,471));
            skipped->refresh(true);
            if (owner.scanning) SetTimer(dialog,2,150,nullptr);
            return;
        }
        if (!query) {
            for (int i=0;i<int(std::size(sections));++i) {
                const int top=61+i*45;
                button(sections[i],box(12-rail,top,-10,top+39));
            }
            const int languages[]{ID_SYSTEM,ID_SIMPLIFIED,ID_TRADITIONAL,ID_ENGLISH};
            for (int i=0;i<4;++i) {
                const int y=82+i*46;
                button(languages[i],box(22,y,410,y+42));
            }
            button(ID_REOPEN,box(22,283,410,325));
            button(ID_TAB_DEFAULT,box(22,332,410,374));
            button(ID_START_SPACE,box(22,381,410,423));
            const int files[]{ID_HIDDEN,ID_PROTECTED,ID_EXTENSIONS,ID_COMPACT};
            for (int i=0;i<4;++i) {
                const int y=80+i*48;
                button(files[i],box(22,y,410,y+43));
            }
            for (int id=ID_FIND_FAST;id<=ID_MAP_SHARE;++id) {
                const int y=80+((id-ID_FIND_FAST)%3)*52;
                button(id,box(22,y,410,y+44));
            }
            button(ID_INDEX_SKIP,box(22,236,410,280));
            button(ID_INDEX_RESET,box(22,288,410,332));
            button(ID_HISTORY_PAGE,box(102,269,330,311));
            button(ID_MOTION,box(22,370,212,408));
            button(ID_TINT,box(220,370,410,408));
            button(ID_QUERY_CLOSE,box(377,15,410,48));
            const auto list=GetDlgItem(dialog,ID_COMMAND_LIST);
            SendMessageW(list,LB_SETITEMHEIGHT,0,px(34));
            MoveWindow(list,px(rail+22),px(76),px(388),px(34)*7,FALSE);
            button(ID_SHORTCUT,box(22,350,294,384));
            SendDlgItemMessageW(dialog,ID_SHORTCUT,WM_SETFONT,reinterpret_cast<WPARAM>(owner.font),FALSE);
            button(ID_BIND,box(302,348,410,386));
            button(ID_CONTEXT,box(22,396,410,434));
            button(ID_RESET_KEYS,box(220,458,410,496));
            button(ID_WALLPAPER,box(22,103,212,142));
            button(ID_CLEAR_WALL,box(220,103,410,142));
            for (int i=0;i<3;++i) button(ID_THEME_SYSTEM+i,box(22+131*i,330,148+131*i,364));
            button(ID_RESET_STYLE,box(22,458,166,496));
            for (int i=0;i<3;++i) {
                const int y=194+i*48;
                button(ID_SIDE_ALPHA+i,box(110,y,346,y+34));
                SendDlgItemMessageW(dialog,ID_SIDE_ALPHA+i,TBM_SETRANGE,FALSE,MAKELONG(0,100));
            }
            for (int i=0;i<8;++i) {
                const int top=86+i*39;
                button(ID_SMART+i,box(22,top,410,top+37));
            }
            button(IDOK,box(306,458,410,496));
            button(ID_UPDATE_NOTES,box(32,124,400,214));
            SendDlgItemMessageW(dialog,ID_UPDATE_NOTES,WM_SETFONT,reinterpret_cast<WPARAM>(owner.captionFont),FALSE);
            for (int id=ID_UPDATE_OFF;id<=ID_UPDATE_ROUTE;++id) {
                const int top=226+(id-ID_UPDATE_OFF)*32;
                button(id,box(22,top,410,top+31));
            }
            button(ID_UPDATE_HISTORY,box(22,355,212,392));
            button(ID_UPDATE_CHECK,box(220,355,410,392));
            button(ID_UPDATE_SKIP,box(22,399,212,436));
            button(ID_UPDATE_LATER,box(220,399,410,436));
            button(ID_UPDATE_ACTION,box(220,458,410,496));
            updates.panel=dialog;
            updateSettings();
            return;
        }
        SetWindowTextW(dialog,tr(Text::Advanced));
        SetDlgItemTextW(dialog,ID_QUERY_CLOSE,tr(Text::Close));
        SetDlgItemTextW(dialog,ID_QUERY_RESET,tr(Text::Reset));
        SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Cancel));
        SetDlgItemTextW(dialog,IDOK,tr(Text::Search));
        SetDlgItemTextW(dialog,ID_TIME_ALL,tr(Text::AnyTime));
        SetDlgItemTextW(dialog,ID_TIME_DAY,tr(Text::Day));
        SetDlgItemTextW(dialog,ID_TIME_WEEK,tr(Text::Week));
        SetDlgItemTextW(dialog,ID_TIME_MONTH,tr(Text::Month));
        label(background,box(26,15,450,45),tr(Text::Advanced),owner.titleFont,ink);
        int cellWidth,cellHeight;
        ImageList_GetIconSize(owner.images,&cellWidth,&cellHeight);
        ImageList_Draw(owner.images,0,background,px(26),px(58)-cellHeight/2,ILD_TRANSPARENT);
        label(background,box(54,47,402,69),owner.tab().path.native(),owner.captionFont,muted,DT_PATH_ELLIPSIS);
        label(background,box(411,47,493,69),tr(Text::Recursive),owner.captionFont,muted,DT_RIGHT);
        label(background,box(27,148,112,188),tr(Text::Extension),owner.font,ink);
        label(background,box(27,200,112,240),tr(Text::FileSize),owner.font,ink);
        label(background,box(27,252,112,292),tr(Text::Modified),owner.font,ink);
        label(background,box(27,304,112,344),tr(Text::FileContent),owner.font,ink);
        label(background,box(286,200,324,240),tr(Text::RangeTo),owner.captionFont,muted,DT_CENTER);
        const auto field=[&](int id,RECT r,LPCWSTR hint,int left,int right) {
            inputs[id-ID_NAME]=r;
            owner.glass(background,r,Material::Input);
            const auto edit=GetDlgItem(dialog,id);
            SendMessageW(edit,WM_SETFONT,reinterpret_cast<WPARAM>(owner.font),FALSE);
            SendMessageW(edit,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(hint));
            const int heightEdit=px(22);
            MoveWindow(edit,r.left+px(left),(r.top+r.bottom-heightEdit)/2,
                       r.right-r.left-px(left+right),heightEdit,FALSE);
        };
        field(ID_NAME,box(24,83,496,131),tr(Text::SearchName),44,16);
        label(background,box(32,83,65,131),L"\uE721",owner.icons,ink,DT_CENTER);
        field(ID_TYPES,box(116,148,496,188),tr(Text::ExtensionsExample),14,14);
        field(ID_MIN,box(116,200,286,240),tr(Text::Min),14,42);
        field(ID_MAX,box(324,200,496,240),tr(Text::Max),14,42);
        label(background,box(248,200,273,240),L"KB",owner.captionFont,muted,DT_RIGHT);
        label(background,box(458,200,483,240),L"KB",owner.captionFont,muted,DT_RIGHT);
        field(ID_DAYS,box(397,252,496,292),tr(Text::Custom),9,39);
        label(background,box(455,252,489,292),tr(Text::Days),owner.captionFont,muted,DT_RIGHT);
        owner.glass(background,box(116,252,387,292),Material::Input);
        field(ID_QUERY_CONTENT,box(116,304,496,344),tr(Text::ContentHint),14,14);
        fill(background,{px(24),px(367),px(496),px(367)+1},RGB(218,221,225));
        button(ID_TIME_ALL,box(119,255,174,289));
        button(ID_TIME_DAY,box(174,255,241,289));
        button(ID_TIME_WEEK,box(241,255,308,289));
        button(ID_TIME_MONTH,box(308,255,384,289));
        button(ID_QUERY_CLOSE,box(463,15,496,48));
        button(ID_QUERY_RESET,box(20,383,104,423));
        button(IDCANCEL,box(282,383,374,423));
        button(IDOK,box(384,383,496,423));
        SetDlgItemTextW(dialog,ID_NAME,query->name.c_str());
        SetDlgItemTextW(dialog,ID_TYPES,query->extensions.c_str());
        SetDlgItemTextW(dialog,ID_QUERY_CONTENT,query->content.c_str());
        if (query->minimum) SetDlgItemInt(dialog,ID_MIN,UINT(query->minimum/1024),FALSE);
        if (query->maximum) SetDlgItemInt(dialog,ID_MAX,UINT(query->maximum/1024),FALSE);
        if (query->days) SetDlgItemInt(dialog,ID_DAYS,query->days,FALSE);
        SendMessageW(dialog,DM_SETDEFID,IDOK,0);
    }

    void button(int id,RECT r) {
        MoveWindow(GetDlgItem(dialog,id),r.left,r.top,r.right-r.left,r.bottom-r.top,FALSE);
    }

    int selectedUpdateMode() const {
        if (!updates.automatic) return ID_UPDATE_OFF;
        return updates.onExit?ID_UPDATE_EXIT:ID_UPDATE_AUTO;
    }

    void updateControls() {
        const bool available=updates.latest.size!=0;
        const bool busy=updates.busy;
        SetDlgItemTextW(dialog,ID_UPDATES,tr(Text::Updates));
        for (int id=ID_UPDATE_CHECK;id<=ID_UPDATE_NOTES;++id)
            ShowWindow(GetDlgItem(dialog,id),page==ID_UPDATES && (id<ID_UPDATE_SKIP || available)?SW_SHOWNA:SW_HIDE);
        if (page!=ID_UPDATES) return;
        SetDlgItemTextW(dialog,ID_UPDATE_OFF,tr(Text::UpdateOff));
        SetDlgItemTextW(dialog,ID_UPDATE_AUTO,tr(Text::UpdateAuto));
        SetDlgItemTextW(dialog,ID_UPDATE_EXIT,tr(Text::UpdateExit));
        SetDlgItemTextW(dialog,ID_UPDATE_ROUTE,tr(Text::UpdateRoute));
        SetDlgItemTextW(dialog,ID_UPDATE_HISTORY,tr(Text::UpdateHistory));
        SetDlgItemTextW(dialog,ID_UPDATE_SKIP,tr(Text::UpdateSkip));
        SetDlgItemTextW(dialog,ID_UPDATE_LATER,tr(Text::UpdateLater));
        SetDlgItemTextW(dialog,ID_UPDATE_CHECK,tr(busy?Text::Cancel:Text::UpdateCheck));
        SetDlgItemTextW(dialog,ID_UPDATE_ACTION,tr(updates.ready?Text::UpdateRestart:Text::UpdateDownload));
        for (int id=ID_UPDATE_CHECK;id<=ID_UPDATE_EXIT;++id)
            EnableWindow(GetDlgItem(dialog,id),cacheWriter);
        for (const auto id:{ID_UPDATE_ROUTE,ID_UPDATE_SKIP,ID_UPDATE_LATER,ID_UPDATE_ACTION})
            EnableWindow(GetDlgItem(dialog,id),cacheWriter && !busy);
        if (available) {
            const auto& notes=displayLanguage()==Language::English?updates.latest.en:updates.latest.zh;
            if (controlText(GetDlgItem(dialog,ID_UPDATE_NOTES))!=notes)
                SetDlgItemTextW(dialog,ID_UPDATE_NOTES,notes.c_str());
        }
    }

    void paintUpdate(HDC dc) {
        label(dc,box(210,15,362,46),L"Wclar  "+wstring(currentVersion()),owner.captionFont,muted,DT_RIGHT);
        auto status=cacheWriter?updates.status:Text::UpdateOther;
        if (status==Text::UpdateFound || status==Text::UpdateReady) {
            if (updates.later>std::time(nullptr)) status=Text::UpdateLaterStatus;
            if (updates.skipped==updates.latest.version) status=Text::UpdateSkipped;
        }
        wstring text=tr(status);
        if (status==Text::UpdateDownloading) text+=L"  "+to_wstring(updates.progress())+L"%";
        if (status==Text::UpdateReady || status==Text::UpdateFound || status==Text::UpdateDownloading)
            text+=L"   v"+updates.latest.version+L"  ·  "+formatSize(updates.latest.size);
        label(dc,box(27,54,408,82),text,owner.strong,ink);
        if (updates.checked) {
            std::tm local{};
            localtime_s(&local,&updates.checked);
            wchar_t time[32];
            wcsftime(time,32,L"  %Y-%m-%d  %H:%M",&local);
            label(dc,box(28,82,410,106),tr(Text::UpdateLast)+wstring(time),owner.captionFont,muted);
        }
        if (updates.latest.size) {
            owner.glass(dc,box(22,116,410,222),Material::Panel);
            return;
        }
        DrawIconEx(dc,px(inset+194),px(117),reinterpret_cast<HICON>(GetClassLongPtrW(owner.hwnd,GCLP_HICON)),
                   px(44),px(44),0,nullptr,DI_NORMAL);
        label(dc,box(22,169,410,202),tr(Text::UpdateHint),owner.captionFont,muted,DT_CENTER);
    }

    void updateAction(int id) {
        if (id==ID_UPDATE_HISTORY) {
            ShellExecuteW(dialog,L"open",L"https://github.com/wangh00/Wclar/releases",nullptr,nullptr,SW_SHOWNORMAL);
            return;
        }
        if (id==ID_UPDATE_CHECK) {
            if (updates.busy) return updates.cancel();
            return updates.run(false,true);
        }
        if (id>=ID_UPDATE_OFF && id<=ID_UPDATE_EXIT) {
            if (id==selectedUpdateMode()) return;
            updates.automatic=id!=ID_UPDATE_OFF;
            updates.onExit=id==ID_UPDATE_EXIT;
        }
        if (id==ID_UPDATE_ROUTE) updates.route=(updates.route+1)%3;
        if (id==ID_UPDATE_SKIP || id==ID_UPDATE_LATER) {
            updates.skipped=id==ID_UPDATE_SKIP?updates.latest.version:L"";
            updates.later=id==ID_UPDATE_LATER?std::time(nullptr)+86400:0;
            updates.save();
            return close(IDCANCEL);
        }
        if (id==ID_UPDATE_ACTION) {
            updates.skipped.clear();
            updates.later=0;
            updates.save();
            if (!updates.ready) return updates.run(true,true);
            if (updates.install(owner,true)) return close(ID_UPDATE_ACTION);
            InvalidateRect(dialog,nullptr,FALSE);
            return;
        }
        updates.save();
        if (id==ID_UPDATE_EXIT && !updates.busy && updates.notify() && !updates.ready)
            updates.run(true,false);
    }

    void selectCommand() {
        commandRow=int(SendDlgItemMessageW(dialog,ID_COMMAND_LIST,LB_GETCURSEL,0,0));
        SendDlgItemMessageW(dialog,ID_SHORTCUT,HKM_SETHOTKEY,owner.commands[commandRow].key,0);
        InvalidateRect(GetDlgItem(dialog,ID_CONTEXT),nullptr,FALSE);
    }

    void editCommand(int id) {
        if (id==ID_RESET_KEYS) {
            if (MessageBoxW(dialog,tr(Text::ResetCommandsPrompt),tr(Text::Customize),MB_YESNO|MB_DEFBUTTON2)!=IDYES) return;
            owner.commands=defaultCommands;
            owner.saveSettings(L"commands");
            selectCommand();
            InvalidateRect(GetDlgItem(dialog,ID_COMMAND_LIST),nullptr,FALSE);
            return;
        }
        auto& option=owner.commands[commandRow];
        if (id==ID_CONTEXT) option.hidden=!option.hidden;
        if (id==ID_BIND) {
            const WORD key=WORD(SendDlgItemMessageW(dialog,ID_SHORTCUT,HKM_GETHOTKEY,0,0))&0x07ff;
            if (!shortcutAllowed(key)) return showError(dialog,tr(Text::ReservedKey));
            const auto other=std::ranges::find(owner.commands,key,&CommandOption::key);
            if (key && other!=owner.commands.end() && other->action!=option.action)
                return showError(dialog,wstring(tr(Text::KeyInUse))+tr(other->label));
            option.key=key;
        }
        owner.saveSettings(L"commands",option.name);
        InvalidateRect(GetDlgItem(dialog,ID_COMMAND_LIST),nullptr,FALSE);
        InvalidateRect(GetDlgItem(dialog,ID_CONTEXT),nullptr,FALSE);
    }

    void updateSettings() {
        const bool main=page==ID_GENERAL_PAGE;
        const bool files=page==ID_FILES_PAGE;
        const bool appearance=page==ID_APPEARANCE;
        const bool customize=page==ID_CUSTOMIZE;
        for (int i=0;i<int(std::size(sections));++i) {
            SetDlgItemTextW(dialog,sections[i],tr(pages[i]));
            if (sections[i]==page) SetWindowTextW(dialog,tr(pages[i]));
        }
        const Text links[]{Text::QuickSearch,Text::Advanced,Text::FindHelp,Text::RemoteConnections,
                           Text::NetworkPlaces,Text::MapDrive,Text::UpdateHistory};
        for (int id=ID_FIND_FAST;id<=ID_HISTORY_PAGE;++id) {
            const int section=id<ID_SERVERS?ID_SEARCH_PAGE:id<ID_HISTORY_PAGE?ID_NETWORK_PAGE:ID_ABOUT_PAGE;
            SetDlgItemTextW(dialog,id,tr(links[id-ID_FIND_FAST]));
            ShowWindow(GetDlgItem(dialog,id),page==section?SW_SHOWNA:SW_HIDE);
        }
        for (int id:{ID_FIND_FAST,ID_FIND_QUERY}) EnableWindow(GetDlgItem(dialog,id),owner.tool==Tool::Browse);
        SetDlgItemTextW(dialog,ID_INDEX_SKIP,tr(Text::IndexSkip));
        SetDlgItemTextW(dialog,ID_INDEX_RESET,tr(Text::IndexReset));
        ShowWindow(GetDlgItem(dialog,ID_INDEX_SKIP),page==ID_SEARCH_PAGE?SW_SHOWNA:SW_HIDE);
        ShowWindow(GetDlgItem(dialog,ID_INDEX_RESET),page==ID_SEARCH_PAGE && !owner.indexExclusions.empty()?SW_SHOWNA:SW_HIDE);
        const Text levels[]{Text::OffSizes,Text::MotionLow,Text::MotionNormal};
        const Text tints[]{Text::TintSlate,Text::TintBlue,Text::TintGreen,Text::TintPurple};
        SetDlgItemTextW(dialog,ID_MOTION,(wstring(tr(Text::MotionLabel))+L"   "+tr(levels[owner.motionLevel])).c_str());
        SetDlgItemTextW(dialog,ID_TINT,(wstring(tr(Text::TintLabel))+L"   "+tr(tints[owner.accentIndex])).c_str());
        for (int id:{ID_MOTION,ID_TINT}) ShowWindow(GetDlgItem(dialog,id),appearance?SW_SHOWNA:SW_HIDE);
        for (int id=ID_COMMAND_LIST;id<=ID_RESET_KEYS;++id)
            ShowWindow(GetDlgItem(dialog,id),customize?SW_SHOWNA:SW_HIDE);
        if (customize) {
            SetWindowTextW(dialog,tr(Text::Customize));
            SetDlgItemTextW(dialog,ID_BIND,tr(Text::Apply));
            SetDlgItemTextW(dialog,ID_CONTEXT,tr(Text::ShowInMenu));
            SetDlgItemTextW(dialog,ID_RESET_KEYS,tr(Text::ResetCommands));
            const auto list=GetDlgItem(dialog,ID_COMMAND_LIST);
            SendMessageW(list,LB_RESETCONTENT,0,0);
            for (const auto& option:owner.commands)
                SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(tr(option.label)));
            SendMessageW(list,LB_SETCURSEL,commandRow,0);
            selectCommand();
        }
        ShowWindow(GetDlgItem(dialog,IDOK),page==ID_UPDATES || customize?SW_HIDE:SW_SHOWNA);
        updateControls();
        for (int id:{ID_REOPEN,ID_TAB_DEFAULT,ID_START_SPACE})
            ShowWindow(GetDlgItem(dialog,id),main?SW_SHOWNA:SW_HIDE);
        const auto target=owner.newTabPath.empty()?wstring(tr(Text::Current)):
            owner.newTabPath==L"computer:"?wstring(tr(Text::Computer)):owner.newTabPath.native();
        SetDlgItemTextW(dialog,ID_TAB_DEFAULT,(tr(Text::TabStart)+wstring(L"    ")+target).c_str());
        SetDlgItemTextW(dialog,ID_START_SPACE,(tr(Text::StartSpace)+wstring(L"    ")+
            (owner.startSpace.empty()?tr(Text::NoDefault):owner.startSpace.c_str())).c_str());
        for (int id=ID_SIMPLIFIED;id<=ID_SYSTEM;++id)
            ShowWindow(GetDlgItem(dialog,id),main?SW_SHOWNA:SW_HIDE);
        for (int id:{ID_HIDDEN,ID_PROTECTED,ID_EXTENSIONS,ID_COMPACT})
            ShowWindow(GetDlgItem(dialog,id),files?SW_SHOWNA:SW_HIDE);
        for (int id=ID_SMART;id<=ID_CLEAR_SIZE;++id)
            ShowWindow(GetDlgItem(dialog,id),page==ID_SIZE_PAGE?SW_SHOWNA:SW_HIDE);
        for (int id=ID_WALLPAPER;id<=ID_RESET_STYLE;++id)
            ShowWindow(GetDlgItem(dialog,id),appearance?SW_SHOWNA:SW_HIDE);
        SetDlgItemTextW(dialog,ID_WALLPAPER,tr(Text::PickWallpaper));
        SetDlgItemTextW(dialog,ID_CLEAR_WALL,tr(Text::ClearWallpaper));
        SetDlgItemTextW(dialog,ID_RESET_STYLE,tr(Text::Reset));
        constexpr Text themes[]{Text::FollowSystem,Text::Light,Text::Dark};
        for (int i=0;i<3;++i) {
            ShowWindow(GetDlgItem(dialog,ID_THEME_SYSTEM+i),appearance?SW_SHOWNA:SW_HIDE);
            SetDlgItemTextW(dialog,ID_THEME_SYSTEM+i,tr(themes[i]));
        }
        EnableWindow(GetDlgItem(dialog,ID_CLEAR_WALL),bool(owner.wallpaper));
        for (int i=0;i<3;++i) {
            SetDlgItemTextW(dialog,ID_SIDE_ALPHA+i,tr(regions[i]));
            SendDlgItemMessageW(dialog,ID_SIDE_ALPHA+i,TBM_SETPOS,TRUE,owner.transparency[i]);
        }
        EnableWindow(GetDlgItem(dialog,ID_CONTENT_ALPHA),bool(owner.wallpaper));
        const Text labels[]{Text::SmartSizes,Text::AutoSizes,Text::HoverSizes,Text::ManualSizes,
                            Text::OffSizes,Text::HddSizes,Text::NetworkSizes,Text::ClearSizes};
        for (int i=0;i<8;++i) SetDlgItemTextW(dialog,ID_SMART+i,tr(labels[i]));
        EnableWindow(GetDlgItem(dialog,ID_SIZE_HDD),owner.sizeMode==SizeMode::Smart);
        EnableWindow(GetDlgItem(dialog,ID_SIZE_NETWORK),owner.sizeMode<=SizeMode::Automatic);
        SetDlgItemTextW(dialog,ID_SYSTEM,tr(Text::System));
        SetDlgItemTextW(dialog,ID_PROTECTED,tr(Text::ShowProtected));
        SetDlgItemTextW(dialog,ID_HIDDEN,tr(Text::ShowHidden));
        SetDlgItemTextW(dialog,ID_EXTENSIONS,tr(Text::ShowExtensions));
        SetDlgItemTextW(dialog,ID_COMPACT,tr(Text::Compact));
        SetDlgItemTextW(dialog,ID_REOPEN,tr(Text::ReopenWindows));
        SetDlgItemTextW(dialog,IDOK,tr(Text::Done));
        SetDlgItemTextW(dialog,ID_QUERY_CLOSE,tr(Text::Close));
        RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }

    void choose(int id) {
        if (std::ranges::find(sections,id)!=std::end(sections)) page=id;
        if (id==ID_SIZE_PAGE) EnableWindow(GetDlgItem(dialog,ID_CLEAR_SIZE),TRUE);
        if (id==ID_HISTORY_PAGE) return updateAction(ID_UPDATE_HISTORY);
        if (id==ID_INDEX_SKIP || id==ID_INDEX_RESET) {
            const auto rules=id==ID_INDEX_SKIP?prompt(dialog,tr(Text::IndexRuleHint),owner.indexExclusions):wstring{};
            if (id==ID_INDEX_SKIP && rules.empty()) return;
            if (rules==owner.indexExclusions) return;
            owner.indexExclusions=rules;
            owner.saveSettings(L"indexExclusions");
            if (owner.tool==Tool::Browse)
                for (int side=0;side<=int(owner.dual);++side) if (owner.panes[side].current().fast) owner.refresh(side);
        }
        if (id==ID_FIND_HELP) {
            MessageBoxW(dialog,tr(Text::SyntaxHelp),tr(Text::QuickSearch),MB_OK);
            return;
        }
        if (id>=ID_FIND_FAST && id<=ID_MAP_SHARE) return close(id);
        if (id==ID_MOTION) {
            owner.motionLevel=(owner.motionLevel+1)%3;
            owner.setMotion();
            styleChanged=true;
        }
        if (id==ID_TINT) {
            owner.accentIndex=(owner.accentIndex+1)%4;
            owner.refreshBackground();
            styleChanged=true;
        }
        if (id>=ID_BIND && id<=ID_RESET_KEYS) return editCommand(id);
        if (id>=ID_THEME_SYSTEM && id<=ID_THEME_DARK) {
            applyTheme(id-ID_THEME_SYSTEM);
            owner.saveSettings(L"theme");
            paintGlass(px(rail+432),px(512));
        }
        if (id>=ID_UPDATE_CHECK && id<=ID_UPDATE_ACTION) return updateAction(id);
        if (id==ID_WALLPAPER) {
            wchar_t path[32768]{};
            OPENFILENAMEW picker{sizeof(picker)};
            picker.hwndOwner=dialog;
            picker.lpstrTitle=tr(Text::PickWallpaper);
            picker.lpstrFile=path;
            picker.nMaxFile=ARRAYSIZE(path);
            picker.lpstrFilter=L"PNG, JPEG, BMP, TIFF, GIF\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.gif\0";
            picker.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_DONTADDTORECENT|OFN_NOCHANGEDIR;
            if (!GetOpenFileNameW(&picker)) return;
            if (!owner.setWallpaper(path)) return showError(dialog,tr(Text::WallpaperError));
            styleChanged=true;
        }
        if (id==ID_CLEAR_WALL || id==ID_RESET_STYLE) {
            if (id==ID_RESET_STYLE) {
                owner.transparency=Window::defaultTransparency;
                owner.accentIndex=0;
                owner.motionLevel=2;
                owner.setMotion();
            }
            owner.setWallpaper({});
            styleChanged=true;
        }
        if (id>=ID_SMART && id<=ID_SIZE_NETWORK) {
            if (id<=ID_OFF) {
                owner.sizeMode=SizeMode(id-ID_SMART);
                owner.saveSettings(L"folderSizes");
            }
            if (id==ID_SIZE_HDD) {
                owner.sizeHdd=!owner.sizeHdd;
                owner.saveSettings(L"sizeHdd");
            }
            if (id==ID_SIZE_NETWORK) {
                owner.sizeNetwork=!owner.sizeNetwork;
                owner.saveSettings(L"sizeNetwork");
            }
            owner.resetSizes(false);
        }
        if (id==ID_CLEAR_SIZE) {
            owner.resetSizes(true);
            EnableWindow(GetDlgItem(dialog,id),FALSE);
        }
        if (id>=ID_SIMPLIFIED && id<=ID_SYSTEM) {
            selectLanguage(Language(id-ID_SIMPLIFIED));
            owner.saveSettings(L"language");
            updateWindowsLanguage();
        }
        if (id==ID_PROTECTED) owner.command(ShowProtected);
        if (id==ID_HIDDEN) owner.command(Hidden);
        if (id==ID_EXTENSIONS) owner.command(Extensions);
        if (id==ID_COMPACT) owner.command(Compact);
        if (id==ID_TAB_DEFAULT || id==ID_START_SPACE) {
            const auto menu=CreatePopupMenu();
            const bool tab=id==ID_TAB_DEFAULT;
            if (tab) {
                AppendMenuW(menu,MF_STRING,1,tr(Text::Current));
                AppendMenuW(menu,MF_STRING,2,tr(Text::Computer));
                AppendMenuW(menu,MF_STRING,3,tr(Text::PickPath));
            }
            if (!tab) {
                AppendMenuW(menu,MF_STRING,1,tr(Text::NoDefault));
                for (size_t i=0;i<owner.spaces.size();++i)
                    AppendMenuW(menu,MF_STRING,i+2,owner.spaces[i].name.c_str());
            }
            RECT box;
            GetWindowRect(GetDlgItem(dialog,id),&box);
            const int chosen=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,box.left,box.bottom,0,dialog,nullptr);
            DestroyMenu(menu);
            if (!chosen) return;
            if (tab) {
                const auto path=chosen==3?chooseFolder(dialog,tr(Text::PickPath)):Path{};
                if (chosen==3 && path.empty()) return;
                owner.newTabPath=chosen==2?Path(L"computer:"):path;
                owner.saveSettings(L"newTabPath");
            }
            if (!tab) {
                owner.startSpace=chosen==1?L"":owner.spaces[chosen-2].name;
                owner.saveSettings(L"startupSpace");
                if (chosen>1 && owner.reopenWindows) {
                    owner.reopenWindows=false;
                    owner.saveSettings(L"reopenWindows");
                }
            }
        }
        if (id==ID_REOPEN) {
            if (!owner.reopenWindows && !owner.startSpace.empty()) {
                owner.startSpace.clear();
                owner.saveSettings(L"startupSpace");
            }
            owner.reopenWindows=!owner.reopenWindows;
            owner.saveSettings(L"reopenWindows");
        }
        updateSettings();
        if (id==ID_CUSTOMIZE) SetFocus(GetDlgItem(dialog,ID_COMMAND_LIST));
        if (id==ID_APPEARANCE) SetFocus(GetDlgItem(dialog,ID_WALLPAPER));
        if (id==ID_UPDATES) SetFocus(GetDlgItem(dialog,ID_UPDATE_CHECK));
    }

    void drawSlider(const NMCUSTOMDRAW& draw) {
        const auto track=draw.hdr.hwndFrom;
        POINT origin{};
        MapWindowPoints(track,dialog,&origin,1);
        RECT thumb,box;
        GetClientRect(track,&box);
        SendMessageW(track,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
        BitBlt(draw.hdc,0,0,box.right,box.bottom,background,origin.x,origin.y,SRCCOPY);
        const int x=(thumb.left+thumb.right)/2,y=box.bottom/2;
        const int margin=(thumb.right-thumb.left)/2+px(2);
        const bool enabled=IsWindowEnabled(track);
        using namespace Gdiplus;
        Graphics g(draw.hdc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        Pen trackPen(Color(night?0x50ffffff:0x30313843),float(px(5)));
        trackPen.SetLineCap(LineCapRound,LineCapRound,DashCapFlat);
        g.DrawLine(&trackPen,margin,y,int(box.right)-margin,y);
        trackPen.SetColor(Color(night?0xffe8e9eb:enabled?0xff28292e:0xffbabcc0));
        if (x>margin) g.DrawLine(&trackPen,margin,y,x,y);
        const int radius=px(8);
        SolidBrush knob(Color(enabled?0xffffffff:0xfff1f1f1));
        Pen edge(Color(GetFocus()==track?0xff45464a:0x6040444a),float(px(1)));
        g.FillEllipse(&knob,x-radius,y-radius,2*radius,2*radius);
        g.DrawEllipse(&edge,x-radius,y-radius,2*radius,2*radius);
    }

    void drawPlace(const DRAWITEMSTRUCT& draw) {
        if (draw.itemID==UINT(-1)) return;
        const auto dc=draw.hDC;
        auto r=draw.rcItem;
        BitBlt(dc,0,r.top,r.right,r.bottom-r.top,background,px(22),px(60)+r.top,SRCCOPY);
        SetBkMode(dc,TRANSPARENT);
        InflateRect(&r,-px(1),-px(2));
        const bool checked=draw.itemState&ODS_SELECTED;
        if (checked) owner.glass(dc,r,Material::Active);
        if ((draw.itemState&ODS_FOCUS) && !(draw.itemState&ODS_NOFOCUSRECT))
            owner.glass(dc,r,Material::Focus);
        const auto& path=quick->paths[draw.itemID];
        const auto place=owner.placeAt(path);
        const bool known=place!=owner.places.end();
        const auto name=known?tr(place->name):path.has_filename()?path.filename().native():path.native();
        label(dc,{px(4),r.top,px(41),r.bottom},known?place->icon:L"\uE8B7",owner.icons,ink,DT_CENTER);
        label(dc,{px(44),r.top+px(3),r.right-px(40),r.top+px(27)},name,owner.strong,ink);
        label(dc,{px(44),r.top+px(25),r.right-px(40),r.bottom-px(3)},path.native(),owner.captionFont,muted,DT_PATH_ELLIPSIS);
        label(dc,{r.right-px(38),r.top,r.right-px(6),r.bottom},checked?L"\uE73D":L"\uE739",owner.icons,checked?ink:muted,DT_CENTER);
    }

    void drawCommand(const DRAWITEMSTRUCT& draw) {
        if (draw.itemID==UINT(-1)) return;
        const auto& option=owner.commands[draw.itemID];
        const auto dc=draw.hDC;
        auto r=draw.rcItem;
        BitBlt(dc,0,r.top,r.right,r.bottom-r.top,background,px(rail+22),px(76)+r.top,SRCCOPY);
        SetBkMode(dc,TRANSPARENT);
        if (draw.itemState&ODS_SELECTED) owner.glass(dc,r,Material::Active);
        if ((draw.itemState&ODS_FOCUS) && !(draw.itemState&ODS_NOFOCUSRECT)) owner.glass(dc,r,Material::Focus);
        if (!option.hidden) label(dc,{0,r.top,px(30),r.bottom},L"\uE73E",owner.symbolSmall,ink,DT_CENTER);
        label(dc,{px(32),r.top,r.right-px(130),r.bottom},tr(option.label),owner.font,ink);
        label(dc,{r.right-px(130),r.top,r.right-px(12),r.bottom},shortcutName(option.key),owner.captionFont,muted,DT_RIGHT);
    }

    void drawButton(const DRAWITEMSTRUCT& draw) {
        const auto dc=draw.hDC;
        const int id=draw.CtlID;
        auto r=draw.rcItem;
        POINT origin{};
        MapWindowPoints(draw.hwndItem,dialog,&origin,1);
        BitBlt(dc,0,0,r.right,r.bottom,background,origin.x,origin.y,SRCCOPY);
        SetBkMode(dc,TRANSPARENT);
        const bool preset=id>=ID_TIME_ALL && id<=ID_TIME_MONTH;
        const bool selected=preset && GetDlgItemInt(dialog,ID_DAYS,nullptr,FALSE)==UINT(presets[id-ID_TIME_ALL]);
        const bool active=skipped && skipped->filter==id;
        const bool dark=id==IDOK || selected || (id==ID_SKIP_RETRY && !(draw.itemState&ODS_DISABLED)) ||
            (id==ID_UPDATE_ACTION && !updates.busy) || (id==ID_UPDATE_CHECK && !updates.latest.size);
        const bool pressed=draw.itemState&ODS_SELECTED;
        const bool focus=(draw.itemState&ODS_FOCUS) && !(draw.itemState&ODS_NOFOCUSRECT);
        if (pressed || focus) InflateRect(&r,-px(2),-px(2));
        if (dark) owner.glass(dc,r,Material::MenuHighlight);
        if (active) owner.glass(dc,r,Material::Active);
        if (id==ID_SKIP_COPY || id==ID_SKIP_RESCAN || (id==ID_SKIP_RETRY && !dark))
            owner.glass(dc,r,Material::Input);
        if (id==IDCANCEL || id==ID_QUERY_CLOSE || id==ID_ADD_PIN) owner.glass(dc,r,Material::Input);
        if (!dark && (pressed || (SendMessageW(draw.hwndItem,BM_GETSTATE,0,0)&BST_HOT)))
            owner.glass(dc,r,Material::Hover);
        if (focus) owner.glass(dc,draw.rcItem,Material::Focus);
        if (id==ID_QUERY_CLOSE) {
            label(dc,r,L"\uE711",owner.symbolSmall,ink,DT_CENTER);
            return;
        }
        if (id==ID_UPDATE_CHECK || (id>=ID_UPDATE_HISTORY && id<=ID_UPDATE_ACTION)) {
            if (!dark) owner.glass(dc,r,Material::Input);
            const auto color=draw.itemState&ODS_DISABLED?muted:dark?white:ink;
            label(dc,r,controlText(draw.hwndItem),dark?owner.strong:owner.font,color,DT_CENTER);
            return;
        }
        if (skipped) {
            const auto color=draw.itemState&ODS_DISABLED?RGB(145,145,145):dark?white:ink;
            label(dc,r,controlText(draw.hwndItem),active || dark?owner.strong:owner.font,color,DT_CENTER);
            return;
        }
        if (!quick && !query && id!=IDOK) {
            const bool checked=id==int(preference())+ID_SIMPLIFIED || id==selectedUpdateMode() ||
                (id==ID_CONTEXT && !owner.commands[commandRow].hidden) ||
                (id==ID_HIDDEN && (owner.hidden&1)) || (id==ID_PROTECTED && (owner.hidden&2)) || (id==ID_EXTENSIONS && owner.extensions) ||
                (id==ID_REOPEN && owner.reopenWindows) || (id==ID_COMPACT && owner.compact) || id==ID_SMART+int(owner.sizeMode) ||
                (id==ID_SIZE_HDD && owner.sizeHdd) || (id==ID_SIZE_NETWORK && owner.sizeNetwork);
            if (id==ID_CLEAR_SIZE) {
                const auto bytes=(draw.itemState&ODS_DISABLED)?0:folderSizes.diskBytes.load();
                label(dc,{r.left,r.top,r.right-px(16),r.bottom},formatSize(bytes),owner.captionFont,muted,DT_RIGHT);
            }
            if (id==ID_UPDATE_ROUTE) {
                const wstring routes[]{tr(Text::UpdateDefault),L"GitHub",L"gh-proxy.com · "+wstring(tr(Text::UpdateProxy))};
                label(dc,{r.left,r.top,r.right-px(34),r.bottom},routes[updates.route],owner.captionFont,muted,DT_RIGHT);
                label(dc,{r.right-px(32),r.top,r.right-px(8),r.bottom},L"\uE8AB",owner.symbolSmall,muted,DT_CENTER);
            }
            if (std::ranges::find(sections,id)!=std::end(sections)) {
                if (id==page) owner.glass(dc,r,Material::Active);
                if (id==ID_UPDATES && updates.notify()) tagDot(dc,r.right-px(16),r.bottom/2,px(8),0);
                r.left+=px(14);
                label(dc,r,controlText(draw.hwndItem),id==page?owner.strong:owner.font,id==page?ink:muted);
                return;
            }
            if ((id>=ID_MOTION && id<=ID_HISTORY_PAGE) || id==ID_TAB_DEFAULT || id==ID_START_SPACE || id==ID_INDEX_SKIP || id==ID_INDEX_RESET) {
                owner.glass(dc,r,Material::Input);
                if (id==ID_TINT) {
                    const int x=r.right-px(19),y=r.bottom/2;
                    const auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
                    const auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
                    SetDCBrushColor(dc,owner.selectionTint());
                    Ellipse(dc,x-px(6),y-px(6),x+px(6),y+px(6));
                    SelectObject(dc,brush);
                    SelectObject(dc,pen);
                    r.right-=px(22);
                }
                label(dc,r,controlText(draw.hwndItem),owner.font,draw.itemState&ODS_DISABLED?muted:ink,DT_CENTER);
                return;
            }
            if (id>=ID_THEME_SYSTEM && id<=ID_THEME_DARK) {
                const bool activeTheme=id==ID_THEME_SYSTEM+Window::theme;
                owner.glass(dc,r,activeTheme?Material::Primary:Material::Input);
                label(dc,r,controlText(draw.hwndItem),owner.font,activeTheme?white:ink,DT_CENTER);
                return;
            }
            if (id==ID_WALLPAPER || id==ID_CLEAR_WALL || id==ID_RESET_STYLE || id==ID_BIND || id==ID_RESET_KEYS) {
                owner.glass(dc,r,Material::Input);
                label(dc,r,controlText(draw.hwndItem),owner.font,draw.itemState&ODS_DISABLED?muted:ink,DT_CENTER);
                return;
            }
            if (checked) {
                owner.glass(dc,r,Material::Active);
                label(dc,{r.right-px(42),r.top,r.right-px(10),r.bottom},L"\uE73E",owner.icons,ink,DT_CENTER);
            }
            r.left+=px(15);
            label(dc,r,controlText(draw.hwndItem),checked?owner.strong:owner.font,draw.itemState&ODS_DISABLED?muted:ink);
            return;
        }
        if (query && (id==ID_QUERY_RESET || id==IDOK)) {
            const int x=id==IDOK?px(12):px(8);
            label(dc,{x,r.top,x+px(18),r.bottom},id==IDOK?L"\uE721":L"\uE72C",owner.icons,dark?white:muted,DT_CENTER);
            r.left+=px(30);
        }
        const auto font=preset?owner.captionFont:id==IDOK?owner.strong:owner.font;
        label(dc,r,controlText(draw.hwndItem),font,dark?white:ink,DT_CENTER);
    }

    void close(int code) {
        if (skipped) KillTimer(dialog,2);
        if (styleChanged) {
            owner.saveSettings(L"appearance");
            styleChanged=false;
        }
        if (!owner.animate || !visibility) {
            EndDialog(dialog,code);
            return;
        }
        result=code;
        closeFrom=visibility;
        start=animationTime();
        SetTimer(dialog,1,15,nullptr);
    }

    void animate() {
        const float t=std::min(1.f,float((animationTime()-start)/(result?125:185)));
        const float remaining=(1-t)*(1-t)*(1-t);
        visibility=result?closeFrom*(1-t*t):1-remaining;
        SetWindowPos(dialog,nullptr,frame.left,frame.top+int(px(9)*(1-visibility)),
                     0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        shade.fade(visibility);
        SetLayeredWindowAttributes(dialog,0,BYTE(1+254*visibility),LWA_ALPHA);
        if (t<1) return;
        KillTimer(dialog,1);
        if (result) EndDialog(dialog,result);
    }

    void submit() {
        Query next;
        next.name=controlText(GetDlgItem(dialog,ID_NAME));
        next.extensions=controlText(GetDlgItem(dialog,ID_TYPES));
        next.content=controlText(GetDlgItem(dialog,ID_QUERY_CONTENT));
        const auto reject=[&](int id,LPCWSTR reason) {
            error=reason;
            SetFocus(GetDlgItem(dialog,id));
            SendDlgItemMessageW(dialog,id,EM_SETSEL,0,-1);
            InvalidateRect(dialog,nullptr,FALSE);
        };
        for (const int id:{ID_MIN,ID_MAX,ID_DAYS}) {
            if (!GetWindowTextLengthW(GetDlgItem(dialog,id))) continue;
            BOOL valid;
            const auto value=GetDlgItemInt(dialog,id,&valid,FALSE);
            if (id==ID_DAYS) {
                if (!valid || value>36500) return reject(id,tr(Text::DaysMax));
                next.days=value;
                continue;
            }
            if (!valid) return reject(id,tr(Text::SizeError));
            const Bytes bytes=1024ULL*value;
            if (id==ID_MIN) next.minimum=bytes;
            if (id==ID_MAX) next.maximum=bytes;
        }
        if (next.maximum && next.minimum>next.maximum)
            return reject(ID_MAX,tr(Text::RangeError));
        *query=std::move(next);
        close(IDOK);
    }
};

INT_PTR CALLBACK panelProc(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_INITDIALOG) {
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        auto& sheet=*reinterpret_cast<DialogPanel*>(l);
        sheet.dialog=dialog;
        sheet.setup();
        return TRUE;
    }
    auto* state=reinterpret_cast<DialogPanel*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if (!state) return FALSE;
    auto& sheet=*state;
    switch (msg) {
    case Updates::changed:
        if (sheet.result) return TRUE;
        if (w) {
            const auto progress=sheet.box(26,54,409,82);
            if (sheet.page==ID_UPDATES) InvalidateRect(dialog,&progress,FALSE);
            return TRUE;
        }
        sheet.updateControls();
        RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        return TRUE;
    case WM_NOTIFY: {
        if (sheet.skipped && w==ID_ROWS) {
            SetWindowLongPtrW(dialog,DWLP_MSGRESULT,0);
            sheet.skipped->notify(*reinterpret_cast<NMHDR*>(l));
            return TRUE;
        }
        const auto& header=*reinterpret_cast<NMHDR*>(l);
        if (header.code!=NM_CUSTOMDRAW || header.idFrom<ID_SIDE_ALPHA || header.idFrom>ID_CONTENT_ALPHA)
            return FALSE;
        const auto& draw=*reinterpret_cast<NMCUSTOMDRAW*>(l);
        if (draw.dwDrawStage!=CDDS_PREPAINT) return FALSE;
        sheet.drawSlider(draw);
        SetWindowLongPtrW(dialog,DWLP_MSGRESULT,CDRF_SKIPDEFAULT);
        return TRUE;
    }
    case WM_HSCROLL: {
        const auto track=reinterpret_cast<HWND>(l);
        const int index=GetDlgCtrlID(track)-ID_SIDE_ALPHA;
        if (index<0 || index>=3) return FALSE;
        // The native thumb's dirty rectangle is narrower than the custom circle.
        InvalidateRect(track,nullptr,FALSE);
        const int value=int(SendMessageW(track,TBM_GETPOS,0,0));
        if (value==sheet.owner.transparency[index]) return TRUE;
        sheet.owner.transparency[index]=value;
        sheet.styleChanged=true;
        sheet.owner.refreshBackground();
        const int y=194+index*48;
        const auto percent=sheet.box(347,y,401,y+34);
        InvalidateRect(dialog,&percent,FALSE);
        return TRUE;
    }
    case WM_TIMER:
        if (w==2 && sheet.skipped && !sheet.result) {
            sheet.skipped->tick();
            return TRUE;
        }
        if (w!=1) return FALSE;
        sheet.animate();
        return TRUE;
    case WM_CLOSE:
        if (!sheet.result) sheet.close(IDCANCEL);
        return TRUE;
    case WM_ERASEBKGND: return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        const auto dc=BeginPaint(dialog,&ps);
        const auto r=ps.rcPaint;
        BitBlt(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,sheet.background,r.left,r.top,SRCCOPY);
        if (sheet.skipped) {
            const auto& view=*sheet.skipped;
            SetBkMode(dc,TRANSPARENT);
            wstring status=view.status;
            if (sheet.owner.scanning) status=tr(Text::Scanning)+formatSize(sheet.owner.report->total);
            if (view.retry) status=tr(Text::SkipWait)+to_wstring(view.retry->checked.load())+L" / "+to_wstring(view.targets.size());
            label(dc,sheet.box(28,402,693,431),status,sheet.owner.captionFont,muted);
            if (sheet.owner.report->skipped>SkipDetails::limit)
                label(dc,sheet.box(400,14,649,49),tr(Text::SkipLimit),sheet.owner.captionFont,muted,DT_RIGHT);
            EndPaint(dialog,&ps);
            return TRUE;
        }
        if (!sheet.query) {
            SetBkMode(dc,TRANSPARENT);
            label(dc,sheet.box(26,15,360,45),controlText(dialog),sheet.owner.titleFont,ink);
            if (sheet.page==ID_SIZE_PAGE) {
                const auto mode=sheet.owner.sizeMode;
                const auto hint=mode==SizeMode::Smart && !sheet.owner.sizeHdd?Text::SmartInfo:Text::ModeInfo;
                if (mode!=SizeMode::Off) label(dc,sheet.box(29,53,410,83),
                    tr(mode==SizeMode::Manual?Text::ManualInfo:hint),sheet.owner.captionFont,muted);
            }
        }
        if (sheet.page==ID_SEARCH_PAGE && !sheet.owner.indexExclusions.empty())
            label(dc,sheet.box(29,337,403,369),sheet.owner.indexExclusions,sheet.owner.captionFont,muted,DT_PATH_ELLIPSIS);
        if (sheet.page==ID_APPEARANCE) {
            const auto& window=sheet.owner;
            label(dc,sheet.box(28,51,394,74),tr(Text::Wallpaper),window.captionFont,muted);
            label(dc,sheet.box(28,73,401,99),window.wallpaper?window.wallpaperFile.filename().wstring():tr(Text::NoWallpaper),window.font,ink);
            label(dc,sheet.box(28,158,404,188),tr(Text::Transparency),window.captionFont,muted);
            for (int i=0;i<3;++i) {
                const int y=194+i*48;
                const auto color=i==2 && !window.wallpaper?muted:ink;
                label(dc,sheet.box(29,y,108,y+34),tr(regions[i]),window.font,color);
                label(dc,sheet.box(347,y,401,y+34),to_wstring(window.transparency[i])+L"%",window.font,color,DT_RIGHT);
            }
        }
        if (sheet.page==ID_UPDATES) sheet.paintUpdate(dc);
        if (sheet.page==ID_CUSTOMIZE) {
            label(dc,sheet.box(28,47,406,74),tr(Text::MenuHint),sheet.owner.captionFont,muted);
            label(dc,sheet.box(28,316,406,347),tr(Text::ShortcutHint),sheet.owner.captionFont,muted);
        }
        if (sheet.inset) {
            const int rail=sheet.px(sheet.inset);
            fill(dc,{rail,sheet.px(20),rail+1,sheet.px(492)},line);
            label(dc,sheet.box(22-sheet.inset,15,-8,45),tr(Text::Settings),sheet.owner.titleFont,ink);
            if (sheet.page==ID_GENERAL_PAGE)
                label(dc,sheet.box(29,51,410,80),tr(Text::Language),sheet.owner.captionFont,muted);
            if (sheet.page==ID_ABOUT_PAGE) {
                DrawIconEx(dc,rail+sheet.px(174),sheet.px(102),reinterpret_cast<HICON>(GetClassLongPtrW(sheet.owner.hwnd,GCLP_HICON)),
                           sheet.px(84),sheet.px(84),0,nullptr,DI_NORMAL);
                label(dc,sheet.box(22,207,410,242),L"Wclar   v"+wstring(currentVersion()),sheet.owner.titleFont,ink,DT_CENTER);
            }
        }
        const int id=GetDlgCtrlID(GetFocus());
        if (id>=ID_NAME && id<=ID_QUERY_CONTENT)
            sheet.owner.glass(dc,sheet.inputs[id-ID_NAME],Material::Focus);
        if (sheet.error) {
            SetBkMode(dc,TRANSPARENT);
            label(dc,sheet.box(26,344,494,367),sheet.error,sheet.owner.captionFont,RGB(172,46,36),DT_RIGHT);
        }
        EndPaint(dialog,&ps);
        return TRUE;
    }
    case WM_LBUTTONDOWN: {
        const POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        for (int id:fields) {
            if (!PtInRect(&sheet.inputs[id-ID_NAME],point)) continue;
            SetFocus(GetDlgItem(dialog,id));
            return TRUE;
        }
        return FALSE;
    }
    case WM_DRAWITEM:
        if (w==ID_COMMAND_LIST) {
            sheet.drawCommand(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
            return TRUE;
        }
        if (sheet.quick && w==ID_ROWS) {
            sheet.drawPlace(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
            return TRUE;
        }
        sheet.drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
        return TRUE;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor(reinterpret_cast<HDC>(w),ink);
        SetBkColor(reinterpret_cast<HDC>(w),white);
        SetDCBrushColor(reinterpret_cast<HDC>(w),white);
        return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
    case WM_COMMAND: {
        if (sheet.result) return TRUE;
        const int id=LOWORD(w);
        if (id==ID_COMMAND_LIST && HIWORD(w)==LBN_SELCHANGE) {
            sheet.selectCommand();
            return TRUE;
        }
        if (id==IDOK) {
            if (sheet.page==ID_CUSTOMIZE) {
                sheet.editCommand(ID_BIND);
                return TRUE;
            }
            if (sheet.quick) {
                auto& view=*sheet.quick;
                for (size_t i=0;i<view.paths.size();++i) {
                    const bool checked=SendMessageW(view.list,LB_GETSEL,i,0)>0;
                    if (checked!=(i<view.pinnedCount)) view.changed.push_back(i);
                }
            }
            if (sheet.query) sheet.submit();
            if (!sheet.query) sheet.close(IDOK);
            return TRUE;
        }
        if (id==IDCANCEL || id==ID_QUERY_CLOSE) {
            sheet.close(IDCANCEL);
            return TRUE;
        }
        if (sheet.quick) {
            if (id==ID_ADD_PIN) sheet.quick->choose(dialog);
            return TRUE;
        }
        if (sheet.skipped) {
            auto& view=*sheet.skipped;
            if (HIWORD(w)!=BN_CLICKED) return FALSE;
            if (id==ID_SKIP_RESCAN) sheet.close(ID_SKIP_RESCAN);
            if (id==ID_SKIP_COPY) view.copy();
            if (id==ID_SKIP_RETRY) view.startRetry();
            if (id>=ID_SKIP_ALL && id<=ID_SKIP_LINKS) {
                view.filter=id;
                view.refresh(true);
                SetFocus(view.list);
            }
            return TRUE;
        }
        if (!sheet.query) {
            if (HIWORD(w)==BN_CLICKED) sheet.choose(id);
            return TRUE;
        }
        if (id==ID_QUERY_RESET) {
            for (const int field:fields) SetDlgItemTextW(dialog,field,L"");
            SetFocus(GetDlgItem(dialog,ID_NAME));
            return TRUE;
        }
        if (id>=ID_TIME_ALL && id<=ID_TIME_MONTH) {
            const auto days=presets[id-ID_TIME_ALL];
            if (days) SetDlgItemInt(dialog,ID_DAYS,days,FALSE);
            if (!days) SetDlgItemTextW(dialog,ID_DAYS,L"");
            return TRUE;
        }
        if (HIWORD(w)==EN_CHANGE) {
            sheet.error=nullptr;
            if (id==ID_DAYS)
                for (int button=ID_TIME_ALL;button<=ID_TIME_MONTH;++button)
                    InvalidateRect(GetDlgItem(dialog,button),nullptr,FALSE);
        }
        if (HIWORD(w)==EN_CHANGE || HIWORD(w)==EN_SETFOCUS || HIWORD(w)==EN_KILLFOCUS)
            InvalidateRect(dialog,nullptr,FALSE);
        return TRUE;
    }
    }
    return FALSE;
}
}

bool Window::editQuery(Query& query) {
    DialogPanel sheet{*this,&query};
    return DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_QUERY),hwnd,panelProc,
                            reinterpret_cast<LPARAM>(&sheet))==IDOK;
}

void Window::editQuickAccess() {
    QuickList view;
    DialogPanel sheet{*this};
    sheet.quick=&view;
    const auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_QUICK_ACCESS),hwnd,panelProc,
                                     reinterpret_cast<LPARAM>(&sheet));
    if (result!=IDOK || view.changed.empty()) return;
    loadSettings(true);
    for (const auto i:view.changed) {
        const auto found=pinAt(view.paths[i]);
        if (i<view.pinnedCount && found!=pins.end()) pins.erase(found);
        if (i>=view.pinnedCount && found==pins.end()) pins.push_back(view.paths[i]);
    }
    hits.clear();
    previousHover=hover=-1;
    saveSettings(L"pins");
}

void Window::settings() {
    if (updates.panel) {
        SetForegroundWindow(updates.panel);
        return;
    }
    DialogPanel sheet{*this};
    const auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_SETTINGS),hwnd,panelProc,
                    reinterpret_cast<LPARAM>(&sheet));
    updates.panel=nullptr;
    if (result>=ID_FIND_FAST && result<=ID_MAP_SHARE) return command(DialogPanel::actions[result-ID_FIND_FAST]);
    if (result==ID_UPDATE_ACTION) {
        updates.onExit=false;
        PostMessageW(hwnd,WM_CLOSE,0,0);
    }
}

void Window::skippedItems() {
    SkipList view{*this};
    DialogPanel sheet{*this,nullptr,&view};
    const auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_SKIPPED),hwnd,panelProc,
                                     reinterpret_cast<LPARAM>(&sheet));
    if (result==ID_SKIP_RESCAN) command(ScanAgain);
}
