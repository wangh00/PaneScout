#include "glass.h"
#include "ids.h"
#include <windowsx.h>
#include <commdlg.h>
#include <objidl.h>
#include <gdiplus.h>

namespace {
constexpr int presets[]{0,1,7,30};
constexpr int fields[]{ID_NAME,ID_TYPES,ID_MIN,ID_MAX,ID_DAYS};
constexpr Text regions[]{Text::SideBar,Text::TopBar,Text::MainArea};

struct DialogPanel {
    Window& owner;
    Query* query=nullptr;
    bool sizes=false;
    bool appearance=false,styleChanged=false;
    HWND dialog{};
    DialogShade shade;
    HDC background{};
    HBITMAP bitmap{};
    RECT frame{};
    RECT inputs[5]{};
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
        return {px(left),px(top),px(right),px(bottom)};
    }

    void setup() {
        const int width=px(query?520:432),height=px(query?390:512);
        frame=centerDialog(dialog,width,height);
        SetWindowRgn(dialog,CreateRoundRectRgn(0,0,width+1,height+1,px(44),px(44)),FALSE);
        const auto dc=GetDC(dialog);
        background=CreateCompatibleDC(dc);
        bitmap=CreateCompatibleBitmap(dc,width,height);
        SelectObject(background,bitmap);
        ReleaseDC(dialog,dc);
        owner.frostBackdrop(background,frame);
        {
            using namespace Gdiplus;
            Graphics g(background);
            LinearGradientBrush tint(Point(0,0),Point(0,height),Color(0xace6ebf1),Color(0xe5f7f7f8));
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
            Pen light(Color(0xf4ffffff),1.6f);
            g.DrawPath(&shadow,&rim);
            g.DrawPath(&light,&rim);
        }
        SetBkMode(background,TRANSPARENT);
        start=animationTime();
        visibility=owner.animate?0.f:1.f;
        shade.open(dialog,visibility);
        SetLayeredWindowAttributes(dialog,0,owner.animate?1:255,LWA_ALPHA);
        if (owner.animate) SetTimer(dialog,1,15,nullptr);
        if (!query) {
            const int rows[]{ID_SYSTEM,ID_SIMPLIFIED,ID_TRADITIONAL,ID_ENGLISH,
                             ID_HIDDEN,ID_EXTENSIONS,ID_COMPACT};
            for (int i=0;i<7;++i) {
                const int top=86+i*39+(i>=4?38:0);
                button(rows[i],box(22,top,410,top+37));
            }
            button(ID_QUERY_CLOSE,box(377,15,410,48));
            button(ID_APPEARANCE,box(22,404,212,441));
            button(ID_WALLPAPER,box(22,103,212,142));
            button(ID_CLEAR_WALL,box(220,103,410,142));
            button(ID_RESET_STYLE,box(22,342,410,380));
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
        fill(background,{px(24),px(315),px(496),px(315)+1},RGB(218,221,225));
        button(ID_TIME_ALL,box(119,255,174,289));
        button(ID_TIME_DAY,box(174,255,241,289));
        button(ID_TIME_WEEK,box(241,255,308,289));
        button(ID_TIME_MONTH,box(308,255,384,289));
        button(ID_QUERY_CLOSE,box(463,15,496,48));
        button(ID_QUERY_RESET,box(20,331,104,371));
        button(IDCANCEL,box(282,331,374,371));
        button(IDOK,box(384,331,496,371));
        SetDlgItemTextW(dialog,ID_NAME,query->name.c_str());
        SetDlgItemTextW(dialog,ID_TYPES,query->extensions.c_str());
        if (query->minimum) SetDlgItemInt(dialog,ID_MIN,UINT(query->minimum/1024),FALSE);
        if (query->maximum) SetDlgItemInt(dialog,ID_MAX,UINT(query->maximum/1024),FALSE);
        if (query->days) SetDlgItemInt(dialog,ID_DAYS,query->days,FALSE);
        SendMessageW(dialog,DM_SETDEFID,IDOK,0);
    }

    void button(int id,RECT r) {
        MoveWindow(GetDlgItem(dialog,id),r.left,r.top,r.right-r.left,r.bottom-r.top,FALSE);
    }

    void updateSettings() {
        const bool main=!sizes && !appearance;
        SetWindowTextW(dialog,tr(appearance?Text::Appearance:sizes?Text::FolderSizes:Text::Settings));
        for (int id=ID_SIMPLIFIED;id<=ID_COMPACT;++id)
            ShowWindow(GetDlgItem(dialog,id),main?SW_SHOWNA:SW_HIDE);
        for (int id=ID_SMART;id<=ID_CLEAR_SIZE;++id)
            ShowWindow(GetDlgItem(dialog,id),sizes?SW_SHOWNA:SW_HIDE);
        button(ID_SIZE_PAGE,box(main?220:22,404,410,441));
        ShowWindow(GetDlgItem(dialog,ID_APPEARANCE),main?SW_SHOWNA:SW_HIDE);
        for (int id=ID_WALLPAPER;id<=ID_RESET_STYLE;++id)
            ShowWindow(GetDlgItem(dialog,id),appearance?SW_SHOWNA:SW_HIDE);
        SetDlgItemTextW(dialog,ID_SIZE_PAGE,tr(main?Text::FolderSizes:Text::BackSettings));
        SetDlgItemTextW(dialog,ID_APPEARANCE,tr(Text::Appearance));
        SetDlgItemTextW(dialog,ID_WALLPAPER,tr(Text::PickWallpaper));
        SetDlgItemTextW(dialog,ID_CLEAR_WALL,tr(Text::ClearWallpaper));
        SetDlgItemTextW(dialog,ID_RESET_STYLE,tr(Text::Reset));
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
        SetDlgItemTextW(dialog,ID_HIDDEN,tr(Text::ShowHidden));
        SetDlgItemTextW(dialog,ID_EXTENSIONS,tr(Text::ShowExtensions));
        SetDlgItemTextW(dialog,ID_COMPACT,tr(Text::Compact));
        SetDlgItemTextW(dialog,IDOK,tr(Text::Done));
        SetDlgItemTextW(dialog,ID_QUERY_CLOSE,tr(Text::Close));
        RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }

    void choose(int id) {
        if (id==ID_APPEARANCE) {
            appearance=true;
        }
        if (id==ID_SIZE_PAGE) {
            sizes=!sizes && !appearance;
            appearance=false;
            EnableWindow(GetDlgItem(dialog,ID_CLEAR_SIZE),TRUE);
        }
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
            if (id==ID_RESET_STYLE) owner.transparency=Window::defaultTransparency;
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
        if (id==ID_HIDDEN) owner.command(Hidden);
        if (id==ID_EXTENSIONS) owner.command(Extensions);
        if (id==ID_COMPACT) owner.command(Compact);
        updateSettings();
        if (id==ID_APPEARANCE) SetFocus(GetDlgItem(dialog,ID_WALLPAPER));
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
        const int inset=(thumb.right-thumb.left)/2+px(2);
        const bool enabled=IsWindowEnabled(track);
        using namespace Gdiplus;
        Graphics g(draw.hdc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        Pen rail(Color(0x30313843),float(px(5)));
        rail.SetLineCap(LineCapRound,LineCapRound,DashCapFlat);
        g.DrawLine(&rail,inset,y,int(box.right)-inset,y);
        rail.SetColor(Color(enabled?0xff28292e:0xffbabcc0));
        if (x>inset) g.DrawLine(&rail,inset,y,x,y);
        const int radius=px(8);
        SolidBrush knob(Color(enabled?0xffffffff:0xfff1f1f1));
        Pen edge(Color(GetFocus()==track?0xff45464a:0x6040444a),float(px(1)));
        g.FillEllipse(&knob,x-radius,y-radius,2*radius,2*radius);
        g.DrawEllipse(&edge,x-radius,y-radius,2*radius,2*radius);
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
        const bool dark=id==IDOK || selected;
        const bool pressed=draw.itemState&ODS_SELECTED;
        const bool focus=(draw.itemState&ODS_FOCUS) && !(draw.itemState&ODS_NOFOCUSRECT);
        if (pressed || focus) InflateRect(&r,-px(2),-px(2));
        if (dark) owner.glass(dc,r,Material::MenuHighlight);
        if (id==IDCANCEL || id==ID_QUERY_CLOSE) owner.glass(dc,r,Material::Input);
        if (!dark && (pressed || (SendMessageW(draw.hwndItem,BM_GETSTATE,0,0)&BST_HOT)))
            owner.glass(dc,r,Material::Hover);
        if (focus) owner.glass(dc,draw.rcItem,Material::Focus);
        if (id==ID_QUERY_CLOSE) {
            label(dc,r,L"\uE711",owner.symbolSmall,ink,DT_CENTER);
            return;
        }
        if (!query && id!=IDOK) {
            const bool checked=id==int(preference())+ID_SIMPLIFIED ||
                (id==ID_HIDDEN && owner.hidden) || (id==ID_EXTENSIONS && owner.extensions) ||
                (id==ID_COMPACT && owner.compact) || id==ID_SMART+int(owner.sizeMode) ||
                (id==ID_SIZE_HDD && owner.sizeHdd) || (id==ID_SIZE_NETWORK && owner.sizeNetwork);
            if (id==ID_CLEAR_SIZE) {
                const auto bytes=(draw.itemState&ODS_DISABLED)?0:folderSizes.diskBytes.load();
                label(dc,{r.left,r.top,r.right-px(16),r.bottom},formatSize(bytes),owner.captionFont,muted,DT_RIGHT);
            }
            if (id==ID_SIZE_PAGE || id==ID_APPEARANCE) {
                owner.glass(dc,r,Material::Input);
                label(dc,{r.right-px(42),r.top,r.right-px(10),r.bottom},sizes || appearance?L"\uE76B":L"\uE76C",owner.symbolSmall,ink,DT_CENTER);
                r.right-=px(36);
            }
            if (id==ID_WALLPAPER || id==ID_CLEAR_WALL || id==ID_RESET_STYLE) {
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
    case WM_NOTIFY: {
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
        if (!sheet.query) {
            SetBkMode(dc,TRANSPARENT);
            label(dc,sheet.box(26,15,360,45),controlText(dialog),sheet.owner.titleFont,ink);
            if (sheet.sizes) {
                const auto mode=sheet.owner.sizeMode;
                const auto hint=mode==SizeMode::Smart && !sheet.owner.sizeHdd?Text::SmartInfo:Text::ModeInfo;
                if (mode!=SizeMode::Off) label(dc,sheet.box(29,53,410,83),
                    tr(mode==SizeMode::Manual?Text::ManualInfo:hint),sheet.owner.captionFont,muted);
            }
        }
        if (sheet.appearance) {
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
        if (!sheet.query && !sheet.sizes && !sheet.appearance) {
            label(dc,sheet.box(29,53,410,83),tr(Text::Language),sheet.owner.captionFont,muted);
            label(dc,sheet.box(29,245,410,277),tr(Text::View),sheet.owner.captionFont,muted);
        }
        const int id=GetDlgCtrlID(GetFocus());
        if (id>=ID_NAME && id<=ID_DAYS)
            sheet.owner.glass(dc,sheet.inputs[id-ID_NAME],Material::Focus);
        if (sheet.error) {
            SetBkMode(dc,TRANSPARENT);
            label(dc,sheet.box(26,292,494,315),sheet.error,sheet.owner.captionFont,RGB(172,46,36),DT_RIGHT);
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
        sheet.drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
        return TRUE;
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(w),ink);
        SetBkColor(reinterpret_cast<HDC>(w),white);
        return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
    case WM_COMMAND: {
        if (sheet.result) return TRUE;
        const int id=LOWORD(w);
        if (id==IDOK) {
            if (sheet.query) sheet.submit();
            if (!sheet.query) sheet.close(IDOK);
            return TRUE;
        }
        if (id==IDCANCEL || id==ID_QUERY_CLOSE) {
            sheet.close(IDCANCEL);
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

void Window::settings() {
    DialogPanel sheet{*this};
    DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_SETTINGS),hwnd,panelProc,
                    reinterpret_cast<LPARAM>(&sheet));
}
