#include "glass.h"
#include "ids.h"
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>

namespace {
constexpr int presets[]{0,1,7,30};
constexpr int fields[]{ID_NAME,ID_TYPES,ID_MIN,ID_MAX,ID_DAYS};

struct SearchPanel {
    Window& owner;
    Query& query;
    HWND dialog{};
    HDC background{};
    HBITMAP bitmap{};
    RECT frame{};
    RECT inputs[5]{};
    double start=0;
    LPCWSTR error=nullptr;

    ~SearchPanel() {
        DeleteDC(background);
        DeleteObject(bitmap);
    }

    int px(int value) const { return owner.px(value); }
    RECT box(int left,int top,int right,int bottom) const {
        return {px(left),px(top),px(right),px(bottom)};
    }

    void setup() {
        RECT parent;
        GetWindowRect(owner.hwnd,&parent);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(owner.hwnd,MONITOR_DEFAULTTONEAREST),&monitor);
        const auto& work=monitor.rcWork;
        const int width=px(520),height=px(390);
        const int x=std::max(work.left,std::min((parent.left+parent.right-width)/2,work.right-width));
        const int y=std::max(work.top,std::min((parent.top+parent.bottom-height)/2,work.bottom-height));
        frame={x,y,x+width,y+height};
        SetWindowTextW(dialog,L"条件搜索");
        SetWindowPos(dialog,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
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
        label(background,box(26,15,450,45),L"条件搜索",owner.titleFont,ink);
        int cellWidth,cellHeight;
        ImageList_GetIconSize(owner.images,&cellWidth,&cellHeight);
        ImageList_Draw(owner.images,0,background,px(26),px(58)-cellHeight/2,ILD_TRANSPARENT);
        label(background,box(54,47,402,69),owner.tab().path.native(),owner.captionFont,muted,DT_PATH_ELLIPSIS);
        label(background,box(411,47,493,69),L"含子目录",owner.captionFont,muted,DT_RIGHT);
        label(background,box(27,148,112,188),L"扩展名",owner.font,ink);
        label(background,box(27,200,112,240),L"文件大小",owner.font,ink);
        label(background,box(27,252,112,292),L"修改时间",owner.font,ink);
        label(background,box(286,200,324,240),L"至",owner.captionFont,muted,DT_CENTER);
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
        field(ID_NAME,box(24,83,496,131),L"输入文件名或文件夹名",44,16);
        label(background,box(32,83,65,131),L"\uE721",owner.icons,ink,DT_CENTER);
        field(ID_TYPES,box(116,148,496,188),L"例如 pdf, docx, zip",14,14);
        field(ID_MIN,box(116,200,286,240),L"最小值",14,42);
        field(ID_MAX,box(324,200,496,240),L"最大值",14,42);
        label(background,box(248,200,273,240),L"KB",owner.captionFont,muted,DT_RIGHT);
        label(background,box(458,200,483,240),L"KB",owner.captionFont,muted,DT_RIGHT);
        field(ID_DAYS,box(397,252,496,292),L"自定",13,31);
        label(background,box(466,252,483,292),L"天",owner.captionFont,muted,DT_RIGHT);
        owner.glass(background,box(116,252,387,292),Material::Input);
        fill(background,{px(24),px(315),px(496),px(315)+1},RGB(218,221,225));
        const auto button=[&](int id,RECT r) {
            MoveWindow(GetDlgItem(dialog,id),r.left,r.top,r.right-r.left,r.bottom-r.top,FALSE);
        };
        button(ID_TIME_ALL,box(119,255,174,289));
        button(ID_TIME_DAY,box(174,255,241,289));
        button(ID_TIME_WEEK,box(241,255,308,289));
        button(ID_TIME_MONTH,box(308,255,384,289));
        button(ID_QUERY_CLOSE,box(463,15,496,48));
        button(ID_QUERY_RESET,box(20,331,104,371));
        button(IDCANCEL,box(290,331,382,371));
        button(IDOK,box(392,331,496,371));
        SetDlgItemTextW(dialog,ID_NAME,query.name.c_str());
        SetDlgItemTextW(dialog,ID_TYPES,query.extensions.c_str());
        if (query.minimum) SetDlgItemInt(dialog,ID_MIN,UINT(query.minimum/1024),FALSE);
        if (query.maximum) SetDlgItemInt(dialog,ID_MAX,UINT(query.maximum/1024),FALSE);
        if (query.days) SetDlgItemInt(dialog,ID_DAYS,query.days,FALSE);
        SendMessageW(dialog,DM_SETDEFID,IDOK,0);
        start=animationTime();
        SetLayeredWindowAttributes(dialog,0,owner.animate?0:255,LWA_ALPHA);
        if (owner.animate) SetTimer(dialog,1,15,nullptr);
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
        if (id==ID_QUERY_RESET || id==IDOK) {
            const int x=id==IDOK?px(22):px(8);
            label(dc,{x,r.top,x+px(18),r.bottom},id==IDOK?L"\uE721":L"\uE72C",owner.icons,dark?white:muted,DT_CENTER);
            r.left+=px(23);
        }
        const auto font=preset?owner.captionFont:id==IDOK?owner.strong:owner.font;
        label(dc,r,controlText(draw.hwndItem),font,dark?white:ink,DT_CENTER);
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
                if (!valid || value>36500) return reject(id,L"天数不能超过 36500");
                next.days=value;
                continue;
            }
            if (!valid) return reject(id,L"请输入有效的文件大小");
            const Bytes bytes=1024ULL*value;
            if (id==ID_MIN) next.minimum=bytes;
            if (id==ID_MAX) next.maximum=bytes;
        }
        if (next.maximum && next.minimum>next.maximum)
            return reject(ID_MAX,L"最大值不能小于最小值");
        query=std::move(next);
        EndDialog(dialog,IDOK);
    }
};

INT_PTR CALLBACK queryProc(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_INITDIALOG) {
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        auto& sheet=*reinterpret_cast<SearchPanel*>(l);
        sheet.dialog=dialog;
        sheet.setup();
        return TRUE;
    }
    auto* state=reinterpret_cast<SearchPanel*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if (!state) return FALSE;
    auto& sheet=*state;
    switch (msg) {
    case WM_TIMER: {
        const float t=std::min(1.f,float((animationTime()-sheet.start)/185));
        const float remaining=(1-t)*(1-t)*(1-t);
        SetWindowPos(dialog,nullptr,sheet.frame.left,sheet.frame.top+int(sheet.px(9)*remaining),
                     0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        SetLayeredWindowAttributes(dialog,0,BYTE(255*(1-remaining)),LWA_ALPHA);
        if (t==1) KillTimer(dialog,1);
        return TRUE;
    }
    case WM_ERASEBKGND: return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        const auto dc=BeginPaint(dialog,&ps);
        const auto r=ps.rcPaint;
        BitBlt(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,sheet.background,r.left,r.top,SRCCOPY);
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
        const int id=LOWORD(w);
        if (id==IDOK) {
            sheet.submit();
            return TRUE;
        }
        if (id==IDCANCEL || id==ID_QUERY_CLOSE) {
            EndDialog(dialog,IDCANCEL);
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
    SearchPanel sheet{*this,query};
    return DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_QUERY),hwnd,queryProc,
                            reinterpret_cast<LPARAM>(&sheet))==IDOK;
}
