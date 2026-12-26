#include "glass.h"
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cmath>
#include <bit>
#include <chrono>
#include <uxtheme.h>

using namespace Gdiplus;

constexpr int frameRadius=20;

void clipFrame(HWND target,HWND owner) {
    if (IsZoomed(owner)) {
        SetWindowRgn(target,nullptr,FALSE);
        return;
    }
    RECT area;
    GetClientRect(owner,&area);
    const int diameter=2*MulDiv(frameRadius,GetDpiForWindow(owner),96);
    const auto region=CreateRoundRectRgn(0,0,area.right+1,area.bottom+1,diameter,diameter);
    if (!SetWindowRgn(target,region,FALSE)) DeleteObject(region);
}

namespace {
LRESULT CALLBACK shadeProc(HWND layer,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
    const auto dialog=reinterpret_cast<HWND>(data);
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        const auto dc=BeginPaint(layer,&paint);
        fill(dc,paint.rcPaint,RGB(116,120,126));
        if (GetWindowLongPtrW(dialog,GWL_EXSTYLE)&WS_EX_LAYERED) {
            RECT frame;
            GetWindowRect(dialog,&frame);
            MapWindowPoints(nullptr,layer,reinterpret_cast<POINT*>(&frame),2);
            const auto dpi=GetDpiForWindow(dialog);
            const int blur=MulDiv(26,dpi,96),radius=MulDiv(22,dpi,96);
            OffsetRect(&frame,0,MulDiv(6,dpi,96));
            SelectObject(dc,GetStockObject(NULL_PEN));
            SelectObject(dc,GetStockObject(DC_BRUSH));
            for (int i=blur;i>=0;--i) {
                const float t=1.f-float(i)/blur;
                const int depth=int(92*t*t);
                SetDCBrushColor(dc,RGB(116-depth,120-depth,126-depth));
                const int diameter=2*(radius+i);
                RoundRect(dc,frame.left-i,frame.top-i,frame.right+i,frame.bottom+i,diameter,diameter);
            }
        }
        EndPaint(layer,&paint);
        return 0;
    }
    case WM_NCHITTEST: return HTCLIENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        SetCapture(layer);
        return 0;
    case WM_LBUTTONUP: {
        if (GetCapture()!=layer) return 0;
        ReleaseCapture();
        POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        ClientToScreen(layer,&point);
        if (WindowFromPoint(point)==layer && IsWindowEnabled(dialog))
            PostMessageW(dialog,WM_COMMAND,IDCANCEL,0);
        return 0;
    }
    case WM_MOUSEWHEEL:
    case WM_CONTEXTMENU:
        return 0;
    }
    return DefSubclassProc(layer,msg,w,l);
}

void positionShade(HWND owner,HWND layer) {
    RECT area;
    GetClientRect(owner,&area);
    MapWindowPoints(owner,nullptr,reinterpret_cast<POINT*>(&area),2);
    SetWindowPos(layer,nullptr,area.left,area.top,area.right-area.left,area.bottom-area.top,
                 SWP_NOZORDER|SWP_NOACTIVATE);
}

LRESULT CALLBACK shadeOwnerProc(HWND owner,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
    const auto layer=reinterpret_cast<HWND>(data);
    if (msg==WM_WINDOWPOSCHANGED && !IsIconic(owner)) positionShade(owner,layer);
    if (msg==WM_SIZE && w!=SIZE_MINIMIZED) clipFrame(layer,owner);
    return DefSubclassProc(owner,msg,w,l);
}
}

RECT centerDialog(HWND dialog,int width,int height) {
    const auto owner=GetWindow(dialog,GW_OWNER);
    RECT parent;
    GetWindowRect(owner,&parent);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&monitor);
    const auto& work=monitor.rcWork;
    const int x=std::max(work.left,std::min((parent.left+parent.right-width)/2,work.right-width));
    const int y=std::max(work.top,std::min((parent.top+parent.bottom-height)/2,work.bottom-height));
    SetWindowPos(dialog,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
    return {x,y,x+width,y+height};
}

void DialogShade::open(HWND dialog,float opacity) {
    owner=GetWindow(dialog,GW_OWNER);
    if (!(GetWindowLongPtrW(dialog,GWL_EXSTYLE)&WS_EX_LAYERED)) {
        const auto window=reinterpret_cast<Window*>(GetWindowLongPtrW(GetAncestor(owner,GA_ROOTOWNER),GWLP_USERDATA));
        EnumChildWindows(dialog,[](HWND control,LPARAM font) -> BOOL {
            SendMessageW(control,WM_SETFONT,font,FALSE);
            return TRUE;
        },reinterpret_cast<LPARAM>(window->font));
        RECT bounds;
        GetWindowRect(dialog,&bounds);
        centerDialog(dialog,bounds.right-bounds.left,bounds.bottom-bounds.top);
    }
    layer=CreateWindowExW(WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
        WC_STATICW,L"",WS_POPUP|SS_BLACKRECT,0,0,0,0,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
    SetWindowSubclass(layer,shadeProc,1,reinterpret_cast<DWORD_PTR>(dialog));
    SetWindowSubclass(owner,shadeOwnerProc,1,reinterpret_cast<DWORD_PTR>(layer));
    positionShade(owner,layer);
    clipFrame(layer,owner);
    fade(opacity);
    SetWindowPos(layer,dialog,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
}

void DialogShade::fade(float opacity) {
    SetLayeredWindowAttributes(layer,0,BYTE(1+127*opacity),LWA_ALPHA);
}

DialogShade::~DialogShade() {
    RemoveWindowSubclass(owner,shadeOwnerProc,1);
    DestroyWindow(layer);
}

HICON monochromeIcon(HICON source) {
    ICONINFO info{};
    if (!GetIconInfo(source,&info)) return source;
    BITMAP bitmap{};
    GetObjectW(info.hbmColor,sizeof(bitmap),&bitmap);
    const auto dc=GetDC(nullptr);
    BITMAPINFO format{};
    format.bmiHeader={sizeof(BITMAPINFOHEADER),bitmap.bmWidth,bitmap.bmHeight,1,32,BI_RGB};
    vector<RGBQUAD> pixels(bitmap.bmWidth*bitmap.bmHeight);
    if (GetDIBits(dc,info.hbmColor,0,bitmap.bmHeight,pixels.data(),&format,DIB_RGB_COLORS)) {
        for (auto& pixel:pixels) {
            const auto gray=BYTE((pixel.rgbRed*54+pixel.rgbGreen*183+pixel.rgbBlue*19)/256);
            pixel.rgbRed=pixel.rgbGreen=pixel.rgbBlue=gray;
        }
        SetDIBits(dc,info.hbmColor,0,bitmap.bmHeight,pixels.data(),&format,DIB_RGB_COLORS);
    }
    ReleaseDC(nullptr,dc);
    const auto icon=CreateIconIndirect(&info);
    DeleteObject(info.hbmMask);
    DeleteObject(info.hbmColor);
    DestroyIcon(source);
    return icon;
}

void fill(HDC dc,RECT rect,COLORREF color) {
    SetDCBrushColor(dc,color);
    FillRect(dc,&rect,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void label(HDC dc,RECT rect,const wstring& text,HFONT font,COLORREF color,UINT align) {
    SelectObject(dc,font);
    SetTextColor(dc,color);
    if (!(align&DT_PATH_ELLIPSIS)) align|=DT_END_ELLIPSIS;
    DrawTextW(dc,text.c_str(),-1,&rect,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|align);
}

void column(HWND list,int number,LPCWSTR title,int width) {
    LVCOLUMNW col{LVCF_TEXT|LVCF_WIDTH|LVCF_FMT};
    col.pszText=const_cast<LPWSTR>(title);
    col.cx=width;
    col.fmt=LVCFMT_LEFT;
    ListView_InsertColumn(list,number,&col);
}

void backdrop(HDC dc,RECT area,int left,int top) {
    // 顶栏和侧栏共用一张光照图，缩放时保持高光连续。
    constexpr int w=256,h=160;
    static auto mesh=[] {
        std::array<RGBQUAD,w*h> pixels{};
        for (int y=0;y<h;++y) {
            for (int x=0;x<w;++x) {
                const auto spot=[&](float cx,float cy,float rx,float ry) {
                    const float dx=(x-cx)/rx,dy=(y-cy)/ry;
                    return std::exp(-dx*dx-dy*dy);
                };
                const float u=x*.5f,v=y*.5f;
                const float sweep=v+.47f*u+4.2f*std::sin(u*.085f+v*.06f);
                const auto band=[&](float center,float spread) {
                    const float t=(sweep-center)/spread;
                    return std::exp(-t*t);
                };
                const float cool=spot(15,10,58,48)+spot(203,7,56,36)+spot(0,153,42,40);
                const float warm=spot(115,3,52,38)+spot(24,78,54,50);
                const float pearl=228-24*cool-12*warm+23*band(17,4)-15*band(23,5)
                    +19*band(41,6)-16*band(49,7)+24*band(63,5)-13*band(71,6);
                const auto tone=[&](float bias) {return BYTE(std::clamp(pearl+bias,0.f,255.f));};
                pixels[y*w+x]={tone(14*cool-4*warm),tone(6*cool+2*warm),tone(10*warm-4*cool),255};
            }
        }
        return pixels;
    }();
    if (IsRectEmpty(&area)) return;
    Bitmap source(w,h,w*4,PixelFormat32bppRGB,reinterpret_cast<BYTE*>(mesh.data()));
    Graphics g(dc);
    g.SetInterpolationMode(InterpolationModeBilinear);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    Region visible(Rect(0,0,area.right,top));
    visible.Union(Rect(0,top,left,std::max(0,int(area.bottom)-top)));
    g.SetClip(&visible);
    g.DrawImage(&source,Rect(0,0,area.right,area.bottom),1,1,w-2,h-2,UnitPixel);
    if (night) {
        SolidBrush tint(Color(0xd3101217));
        g.FillRectangle(&tint,0,0,int(area.right),int(area.bottom));
    }
}

void Window::frostBackdrop(HDC dc,RECT area) {
    const int width=area.right-area.left,height=area.bottom-area.top;
    const int blur=px(9);
    const int cols=width/blur,lines=height/blur;
    Bitmap blurred(cols,lines,PixelFormat32bppRGB);
    {
        Graphics g(&blurred);
        g.Clear(Color(night?0xff24272d:0xffe2e6eb));
        RECT client,source;
        GetClientRect(hwnd,&client);
        MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&client),2);
        if (IntersectRect(&source,&area,&client)) {
            const auto input=GetDCEx(hwnd,nullptr,DCX_CACHE|DCX_WINDOW);
            const auto output=g.GetHDC();
            SetStretchBltMode(output,HALFTONE);
            SetBrushOrgEx(output,0,0,nullptr);
            StretchBlt(output,MulDiv(source.left-area.left,cols,width),MulDiv(source.top-area.top,lines,height),
                MulDiv(source.right-source.left,cols,width),MulDiv(source.bottom-source.top,lines,height),
                input,source.left-client.left,source.top-client.top,source.right-source.left,source.bottom-source.top,SRCCOPY);
            g.ReleaseHDC(output);
            ReleaseDC(hwnd,input);
        }
    }
    {
        Graphics g(dc);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.DrawImage(&blurred,0,0,width,height);
    }
}

void Window::glass(HDC dc,RECT rect,Material style,float opacity) {
    if (IsRectEmpty(&rect) || opacity<=0) return;
    if (surface && style!=Material::Panel && style!=Material::Frame) {
        const int margin=px(6);
        if (rect.right+margin<=bounds.left || rect.left-margin>=bounds.right ||
            rect.bottom+margin<=bounds.top || rect.top-margin>=bounds.bottom) return;
    }
    const bool focus=style==Material::Focus;
    const bool hoverLayer=style==Material::Hover;
    const bool dark=style==Material::Primary;
    const bool lens=style==Material::Selection;
    const bool card=style==Material::Card;
    const bool selected=style==Material::Active;
    const bool input=style==Material::Input;
    const float width=float(rect.right-rect.left), height=float(rect.bottom-rect.top);
    const bool panelLayer=style==Material::Panel;
    const bool menuHighlight=style==Material::MenuHighlight;
    const bool frame=style==Material::Frame;
    const float radius=panelLayer || card?float(px(21)):std::min(width,height)*(input || focus?.42f:.5f);
    if (hoverLayer || focus || input || panelLayer || menuHighlight || frame || !surface) {
        const float x=rect.left+.5f,y=rect.top+.5f,w=width-1,h=height-1;
        const float outlineRadius=frame?float(px(frameRadius)):radius;
        const float d=menuHighlight?float(px(26)):2*outlineRadius-1;
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        GraphicsPath path;
        path.AddArc(x,y,d,d,180,90);
        path.AddArc(x+w-d,y,d,d,270,90);
        path.AddArc(x+w-d,y+h-d,d,d,0,90);
        path.AddArc(x,y+h-d,d,d,90,90);
        path.CloseFigure();
        if (frame) {
            Pen edge(Color(0x38262930),1.f);
            g.DrawPath(&edge,&path);
            return;
        }
        if (menuHighlight) {
            LinearGradientBrush tint(PointF(x,y),PointF(x,y+h),Color(night?0xf6fafafa:0xf6525559),Color(night?0xf3dcdee1:0xf3212326));
            Pen glint(Color(0xaaffffff),1.f);
            g.FillPath(&tint,&path);
            g.DrawPath(&glint,&path);
            return;
        }
        if (panelLayer) {
            const BYTE alpha=wallpaper?BYTE(255-transparency[2]*115/100):255;
            SolidBrush paper(night?Color(alpha,28,29,32):Color(alpha,tool==Tool::Computer?244:255,tool==Tool::Computer?245:255,tool==Tool::Computer?246:255));
            Pen shade(Color(0x18000000),2.f);
            Pen highlight(Color(night?0x26ffffff:0xdbffffff),1.f);
            g.DrawPath(&shade,&path);
            g.FillPath(&paper,&path);
            g.DrawPath(&highlight,&path);
            return;
        }
        if (focus) {
            Pen ring(Color(BYTE(165*opacity),GetRValue(ink),GetGValue(ink),GetBValue(ink)),2.f);
            g.DrawPath(&ring,&path);
            return;
        }
        if (hoverLayer) {
            SolidBrush wash(Color(BYTE(26*opacity),GetRValue(ink),GetGValue(ink),GetBValue(ink)));
            g.FillPath(&wash,&path);
            return;
        }
        SolidBrush body(night?Color(dark?0xfff1f1f1:selected?0xff52545a:0xfa1c1d20):Color(dark?0xff191919:selected?0xffd6d6d6:0xfaffffff));
        Pen rim(Color(night?0x45ffffff:0x25000000));
        g.FillPath(&body,&path);
        g.DrawPath(&rim,&path);
        return;
    }

    // 先保存控件下方的背景，弯曲边缘的采样不能读回已画过的像素。
    RECT region=rect;
    const int margin=px(6);
    InflateRect(&region,margin,margin);
    if (!IntersectRect(&region,&region,&bounds)) return;
    if (card) {
        RECT visible;
        GetClipBox(dc,&visible);
        if (!IntersectRect(&region,&region,&visible)) return;
    }
    const int span=region.right-region.left;
    samples.resize(span*(region.bottom-region.top));
    GdiFlush();
    for (int y=region.top;y<region.bottom;++y)
        std::copy_n(surface+y*stride+region.left,span,samples.data()+(y-region.top)*span);

    const float cx=rect.left+width*.5f,cy=rect.top+height*.5f;
    const float half=width*.5f-radius,flat=height*.5f-radius;
    const float thickness=radius*.62f;
    const float reach=float(px(115));
    const bool lit=pointer.x+reach>region.left && pointer.x-reach<region.right &&
                   pointer.y+reach>region.top && pointer.y-reach<region.bottom;
    const int straightEnd=std::min(int(region.right)-1,int(cx+half-.5f));
    const float tint=dark?.82f:lens?.50f:card?.24f:selected?.52f:.18f;
    const float target=night?(dark?255.f:selected?119.f:75.f):(dark?9.f:selected?175.f:255.f);
    const float gloss=night?.32f:1.f;
    for (int y=region.top;y<region.bottom;++y) {
        auto* output=surface+y*stride;
        const float dy=y+.5f-cy;
        const float vy=dy-std::clamp(dy,-flat,flat);
        const float rowLight=(y-pointer.y)*float(y-pointer.y);
        const bool flatRow=radius-std::abs(vy)>=std::max(1.85f,thickness);
        const auto centerY=std::clamp(int(y+.5f-vy/std::max(.5f,std::abs(vy))*(.09f*radius)),
                                      int(region.top),int(region.bottom)-1);
        for (int x=region.left;x<region.right;++x) {
            const float dx=x+.5f-cx;
            // Along a straight edge away from the pointer, refraction and light are constant for the row.
            const bool straight=std::abs(dx)<=half;
            const int end=straight && !lit?straightEnd:x;
            if (flatRow && straight) {
                const float light=lit?std::max(0.f,1-((x-pointer.x)*float(x-pointer.x)+rowLight)/(reach*reach)):0.f;
                const float exposure=1+(card?0.f:.065f*light);
                const auto body=[&](BYTE source) {
                    return BYTE(std::min(255.f,(source+(target-source)*tint)*exposure));
                };
                const auto* source=samples.data()+(centerY-region.top)*span;
                for (int i=x;i<=end;++i) {
                    const auto sample=source[i-region.left];
                    output[i]={body(sample.rgbBlue),body(sample.rgbGreen),body(sample.rgbRed),255};
                    while (i<end && std::bit_cast<DWORD>(source[i+1-region.left])==std::bit_cast<DWORD>(sample)) {
                        output[i+1]=output[i];
                        ++i;
                    }
                }
                x=end;
                continue;
            }
            const float vx=dx-std::clamp(dx,-half,half);
            const float distance=vx==0.f?std::abs(vy):std::sqrt(vx*vx+vy*vy);
            const float depth=radius-distance;
            if (depth<=-margin) continue;
            const auto* backgroundRow=samples.data()+(y-region.top)*span;
            const float ny=vy/std::max(.5f,distance);
            const float shadow=std::clamp(1+depth/margin,0.f,1.f);
            const float shade=1-(.08f+.06f*ny)*shadow*shadow;
            if (depth<=-.5f) {
                for (int i=x;i<=end;++i) {
                    const auto original=backgroundRow[i-region.left];
                    output[i]={BYTE(original.rgbBlue*shade),BYTE(original.rgbGreen*shade),BYTE(original.rgbRed*shade),255};
                }
                x=end;
                continue;
            }
            const float nx=vx/std::max(.5f,distance);
            const float bend=std::clamp(1-depth/thickness,0.f,1.f);
            const float shift=(.09f+.83f*bend*bend)*radius;
            const int sx=std::clamp(int(x+.5f-nx*shift),int(region.left),int(region.right)-1);
            const int sy=std::clamp(int(y+.5f-ny*shift),int(region.top),int(region.bottom)-1);
            const auto* refracted=samples.data()+(sy-region.top)*span+(sx-region.left);
            const float light=lit?std::max(0.f,1-((x-pointer.x)*float(x-pointer.x)+rowLight)/(reach*reach)):0.f;
            const float edge=std::clamp((1.85f-depth)*.82f,0.f,1.f);
            const float diagonal=nx*.5f+ny*.86f;
            const float bevel=bend*bend;
            const float rim=edge*(.36f+.64f*diagonal*diagonal+.35f*light);
            const float shine=std::max(0.f,-ny)*bevel*(.42f+.28f*light);
            const float reflection=gloss*std::min(1.f,rim+shine+.22f*bevel*light);
            const float cover=std::min(1.f,depth+.5f);
            const float exposure=1+(card?0.f:.065f*light)-.135f*bevel*std::max(0.f,ny);
            const auto channel=[&](BYTE background,BYTE source) {
                const float body=(source+(target-source)*tint)*exposure;
                const float glossy=body+(255-body)*reflection;
                return BYTE(std::clamp(background*shade*(1-cover)+glossy*cover,0.f,255.f));
            };
            for (int i=x;i<=end;++i) {
                const auto original=backgroundRow[i-region.left];
                const auto sample=refracted[i-x];
                output[i]={channel(original.rgbBlue,sample.rgbBlue),
                           channel(original.rgbGreen,sample.rgbGreen),
                           channel(original.rgbRed,sample.rgbRed),255};
                while (i<end && std::bit_cast<DWORD>(refracted[i+1-x])==std::bit_cast<DWORD>(sample) &&
                       (cover==1 || std::bit_cast<DWORD>(backgroundRow[i+1-region.left])==std::bit_cast<DWORD>(original))) {
                    output[i+1]=output[i];
                    ++i;
                }
            }
            x=end;
        }
    }
}

int Window::frameButton(POINT pt) const {
    RECT box;
    GetClientRect(hwnd,&box);
    const int x=pt.x-box.right+px(128);
    if (pt.y<px(9) || pt.y>=px(47) || x<0 || x>=px(120)) return 0;
    return x<px(40)?HTMINBUTTON:x<px(80)?HTMAXBUTTON:HTCLOSE;
}

void Window::drawFrame(HDC dc,int width) {
    const int start=width-px(128);
    if (bounds.right<start-px(6) || bounds.top>px(53)) return;
    glass(dc,{start,px(9),start+px(120),px(47)},Material::Glass);
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    const int codes[]{HTMINBUTTON,HTMAXBUTTON,HTCLOSE};
    for (int i=0;i<3;++i) {
        const int x=start+px(i*40+20), y=px(28);
        const bool hot=frameHover==codes[i];
        const bool close=hot && i==2;
        if (hot) {
            SolidBrush tint(Color(close?0xff191919:framePressed?0x33000000:0x18000000));
            g.FillEllipse(&tint,x-px(16),y-px(16),px(32),px(32));
        }
        Pen pen(Color(close || night?0xffffffff:0xff202020),float(dpi)/96.f*1.35f);
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        const int r=px(5);
        if (!i) g.DrawLine(&pen,x-r,y,x+r,y);
        if (i==1 && !fullscreen && !IsZoomed(hwnd)) g.DrawRectangle(&pen,x-r,y-r,r*2,r*2);
        if (i==1 && (fullscreen || IsZoomed(hwnd))) {
            g.DrawRectangle(&pen,x-r,y-r+px(3),px(8),px(8));
            const Point corner[]{{x-r+px(3),y-r+px(1)},{x-r+px(3),y-r},{x+r+1,y-r},{x+r+1,y+px(3)},{x+r,y+px(3)}};
            g.DrawLines(&pen,corner,ARRAYSIZE(corner));
        }
        if (i==2) {
            g.DrawLine(&pen,x-r,y-r,x+r,y+r);
            g.DrawLine(&pen,x-r,y+r,x+r,y-r);
        }
    }
}

static void drawSymbol(HDC dc,RECT box,Command cmd,int index,COLORREF color,int size) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform((box.left+box.right-size)*.5f,(box.top+box.bottom-size)*.5f);
    g.ScaleTransform(size/20.f,size/20.f);
    Pen pen(Color(GetRValue(color),GetGValue(color),GetBValue(color)),1.55f);
    pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    if (cmd==Place) {
        switch (index) {
        case 0: {
            const Point house[]{{2,9},{10,2},{18,9},{16,9},{16,17},{12,17},{12,12},{8,12},{8,17},{4,17},{4,9}};
            g.DrawPolygon(&pen,house,ARRAYSIZE(house));
            return;
        }
        case 1:
            g.DrawRectangle(&pen,2,3,16,11);
            g.DrawLine(&pen,10,14,10,17);
            g.DrawLine(&pen,7,17,13,17);
            return;
        case 2: {
            const Point arrow[]{{6,8},{10,12},{14,8}};
            const Point tray[]{{3,13},{3,16},{17,16},{17,13}};
            g.DrawLine(&pen,10,2,10,12);
            g.DrawLines(&pen,arrow,3);
            g.DrawLines(&pen,tray,4);
            return;
        }
        case 3: {
            const Point page[]{{4,2},{12,2},{16,6},{16,18},{4,18}};
            g.DrawPolygon(&pen,page,ARRAYSIZE(page));
            g.DrawLine(&pen,7,9,13,9);
            g.DrawLine(&pen,7,13,11,13);
            return;
        }
        case 4: {
            const Point peaks[]{{2,14},{7,9},{11,13},{15,10},{18,13}};
            g.DrawRectangle(&pen,2,3,16,14);
            g.DrawEllipse(&pen,11,6,2,2);
            g.DrawLines(&pen,peaks,ARRAYSIZE(peaks));
            return;
        }
        case 5: {
            const Point notes[]{{7,15},{7,5},{16,3},{16,13}};
            g.DrawLines(&pen,notes,4);
            g.DrawLine(&pen,7,8,16,6);
            g.DrawEllipse(&pen,3,13,4,4);
            g.DrawEllipse(&pen,12,11,4,4);
            return;
        }
        case 6: {
            const Point camera[]{{13,8},{18,5},{18,15},{13,12}};
            g.DrawRectangle(&pen,2,5,11,10);
            g.DrawPolygon(&pen,camera,4);
            return;
        }
        }
    }
    if (cmd==Dual || cmd==Preview) {
        g.DrawRectangle(&pen,2,3,16,14);
        const int split=cmd==Dual?10:12;
        g.DrawLine(&pen,split,3,split,17);
        if (cmd==Preview) {
            g.DrawLine(&pen,5,8,9,8);
            g.DrawLine(&pen,5,12,8,12);
        }
        return;
    }
    if (index==int(Tool::TextDiff)) {
        g.DrawRectangle(&pen,2,3,16,14);
        g.DrawLine(&pen,10,3,10,17);
        for (int y:{7,10,13}) {
            g.DrawLine(&pen,5,y,7,y);
            if (y!=10) g.DrawLine(&pen,13,y,15,y);
        }
        return;
    }
    if (index==int(Tool::Compare)) {
        const Point top[]{{3,6},{17,6},{14,3}};
        const Point bottom[]{{17,14},{3,14},{6,17}};
        g.DrawLines(&pen,top,3);
        g.DrawLines(&pen,bottom,3);
        return;
    }
    g.DrawArc(&pen,2,2,16,16,0,270);
    g.DrawLine(&pen,10,2,10,10);
    g.DrawLine(&pen,10,10,18,10);
    g.DrawArc(&pen,6,1,13,13,270,90);
}

void tagDot(HDC dc,int x,int y,int diameter,int color) {
    constexpr DWORD colors[]{0xffea423a,0xfffa8b17,0xffefbf17,0xff39b955,0xff2284ed,0xffab58d2,0xff8b8d94};
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    SolidBrush brush{Color(colors[color])};
    Pen rim(Color(0xeaffffff),1.2f);
    g.FillEllipse(&brush,x-diameter/2,y-diameter/2,diameter,diameter);
    g.DrawEllipse(&rim,x-diameter/2,y-diameter/2,diameter,diameter);
}

void Window::button(HDC dc,RECT r,Command cmd,int side,int index,const wstring& icon,
                    const wstring& name,bool selected,bool enabled) {
    const int id=int(hits.size());
    const float hoverAmount=hover==id?hoverMotion.value:previousHover==id?1-hoverMotion.value:0;
    const bool hot=hover==id && enabled;
    hits.push_back({r,cmd,side,index,enabled});
    if (moving && drag==Place && cmd==Place && side==dragSide && dragTarget==index) {
        const int y=index>dragIndex?r.bottom:r.top;
        fill(dc,{r.left,y-px(2),r.right,y},accent);
    }
    if (r.right<=bounds.left || r.left>=bounds.right || r.bottom<=bounds.top || r.top>=bounds.bottom) return;
    const bool primary=cmd==NewMenu;
    const float pulse=pressMotion.duration && EqualRect(&r,&pressBox)?
        std::sin(3.141593f*pressMotion.value):0.f;
    const int inset=int(px(2)*pulse+.5f);
    InflateRect(&r,-inset,-inset);
    const bool toolAction=cmd==OpenTagged || cmd==EditTags || cmd==RemoveTag || cmd==SpaceDrill || cmd==PickRoot || cmd==PickRight || cmd==RefreshDrives || cmd==ScanAgain || cmd==CancelScan ||
        (cmd>=BinRestore && cmd<=ShellRefresh) || cmd==SpaceUp || cmd==SpaceSkipped || cmd==LocateItem || cmd==LocateRight || cmd==SyncFolders;
    const bool utility=cmd==ShowTool && index>0;
    const bool sideItem=cmd==RecyclePage || cmd==ShowTag || cmd==DriveOpen || cmd==TreeOpen || cmd==Place || cmd==LoadSpace || cmd==SaveSpace || utility;
    if (primary && enabled) glass(dc,r,Material::Primary);
    if (toolAction || (primary && !enabled))
        glass(dc,r,r.top<px(56)?Material::Glass:Material::Input);
    if (selected && !sideItem && cmd!=FilterReport) glass(dc,r,Material::Active);
    if (enabled) glass(dc,r,Material::Hover,std::max(pulse,selected?0.f:hoverAmount));
    const auto textColor=!enabled?RGB(135,135,135):primary?white:selected?accent:ink;
    const auto iconColor=!enabled || primary?textColor:hot || selected?accent:night?ink:RGB(62,62,62);
    if (cmd==EditQuickAccess) {
        label(dc,{r.left+px(10),r.top,r.right-px(10),r.bottom},name,captionFont,hot?ink:muted);
        return;
    }
    if (!icon.empty()) {
        RECT box=r;
        if (!name.empty()) box.right=r.left+px(36);
        const bool tiny=cmd==CloseTab || cmd==ClearFilter || cmd==Pin || cmd==NewTab;
        const bool folder=icon==L"\uE8B7";
        const int symbol=cmd==Place && index>=int(places.size())?
            int(std::ranges::find(places,icon,&PlaceItem::icon)-places.begin()):index;
        const bool vectorIcon=(utility && index!=int(Tool::Computer)) || cmd==Dual || (cmd==Preview && !name.empty()) ||
            (cmd==Place && symbol<int(places.size()));
        if (folder) {
            int cellWidth,cellHeight;
            ImageList_GetIconSize(images,&cellWidth,&cellHeight);
            ImageList_Draw(images,0,dc,(box.left+box.right-px(22))/2,(box.top+box.bottom-cellHeight)/2,ILD_TRANSPARENT);
        }
        if (vectorIcon) drawSymbol(dc,box,cmd,symbol,iconColor,px(19)-inset);
        const auto disk=cmd==DriveOpen && drives[index].volume->ready?drives[index].volume->icon:nullptr;
        if (disk) {
            const int size=px(19)-inset;
            DrawIconEx(dc,(box.left+box.right-size)/2,(box.top+box.bottom-size)/2,disk,size,size,0,nullptr,DI_NORMAL);
        }
        const bool dot=cmd==ShowTag && index<allTags;
        if (dot) tagDot(dc,(box.left+box.right)/2,(box.top+box.bottom)/2,px(16)-inset,index);
        if (!dot && !folder && !vectorIcon && !disk) label(dc,box,icon,tiny?symbolSmall:icons,iconColor,DT_CENTER);
        r.left+=px(36);
    }
    if (name.empty()) return;
    if (!icon.empty()) r.right-=px(6);
    const bool path=cmd==PickRoot || cmd==PickRight;
    label(dc,r,name,selected||primary?strong:font,textColor,path?DT_PATH_ELLIPSIS:icon.empty()?DT_CENTER:DT_LEFT);
}

void Window::trackRow(HWND list,POINT point) {
    if (list && hoverList!=list) {
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,list,0};
        TrackMouseEvent(&track);
    }
    listPointer=point;
    int row=-1;
    if (list) {
        RECT client;
        GetClientRect(list,&client);
        if (PtInRect(&client,point)) {
            if (list==panes[0].list || list==panes[1].list) {
                auto& p=panes[list==panes[1].list];
                row=p.itemAt(point);
                if (row>=0 && (row>=int(p.visible.size()) || !p.visible[row]->folder)) row=-1;
            }
            if (list!=panes[0].list && list!=panes[1].list) {
                LVHITTESTINFO hit{};
                hit.pt={1,point.y};
                row=ListView_SubItemHitTest(list,&hit);
            }
        }
    }
    if (list==hoverList && row==hoverRow) return;
    const auto redraw=[](HWND control,int index) {
        RECT row;
        if (index<0 || !ListView_GetItemRect(control,index,&row,LVIR_BOUNDS)) return;
        RECT area;
        GetClientRect(control,&area);
        row.left=0;
        row.right=area.right;
        InvalidateRect(control,&row,FALSE);
    };
    if (rowMotion.duration) redraw(previousListHover,previousRow);
    previousListHover=hoverList;
    previousRow=hoverRow;
    rowMotion={};
    if (!wheelMotion.duration && !reveal.duration) play(rowMotion,110);
    redraw(hoverList,hoverRow);
    hoverList=list;
    hoverRow=row;
    if (list==panes[0].list || list==panes[1].list) scheduleSizes(list==panes[1].list,false);
    redraw(list,row);
}

void ListSnapshot::reset() {
    if (!dc) return;
    const auto bitmap=GetCurrentObject(dc,OBJ_BITMAP);
    DeleteDC(dc);
    DeleteObject(bitmap);
    dc=nullptr;
}

void ListSnapshot::allocate(HDC source,RECT size) {
    if (dc && EqualRect(&area,&size)) return;
    reset();
    area=size;
    if (IsRectEmpty(&area)) return;
    const auto bitmap=CreateCompatibleBitmap(source,area.right,area.bottom);
    if (!bitmap) return;
    dc=CreateCompatibleDC(source);
    SelectObject(dc,bitmap);
}

void ListSnapshot::capture(HWND list) {
    RECT size;
    GetClientRect(list,&size);
    const auto source=GetDC(list);
    allocate(source,size);
    if (dc) BitBlt(dc,0,0,size.right,size.bottom,source,0,0,SRCCOPY);
    ReleaseDC(list,source);
}

void Window::endListMotion() {
    reveal={};
    wheelMotion={};
    wheelRemainder=0;
    previousList.reset();
    clearListFrame();
    if (enteringList) InvalidateRect(enteringList,nullptr,FALSE);
    enteringList=nullptr;
}

void Window::holdList(HWND list) {
    if (!animate || !IsWindowVisible(list)) return;
    if (!ListView_GetItemCount(list) && !previousList.dc) return;
    if (enteringList!=list) endListMotion();
    enteringList=list;
    previousList.capture(list);
    reveal={};
    wheelMotion={};
    wheelRemainder=0;
    clearListFrame();
}

int Window::wheelOffset() const {
    return int(std::round(wheelRemainder+(wheelDistance-wheelRemainder)*(1-wheelMotion.value)));
}

static void paintListTransition(Window& window,HWND list) {
    PAINTSTRUCT ps;
    const auto dc=BeginPaint(list,&ps);
    RECT area,header;
    GetClientRect(list,&area);
    GetWindowRect(ListView_GetHeader(list),&header);
    area.top=IsWindowVisible(ListView_GetHeader(list))?header.bottom-header.top:0;
    const auto& old=window.previousList;
    if (!window.reveal.duration && !window.wheelMotion.duration) {
        if (area.right>old.area.right || area.bottom>old.area.bottom) fill(dc,area,white);
        BitBlt(dc,0,area.top,std::min(area.right,old.area.right),std::min(area.bottom,old.area.bottom)-area.top,
               old.dc,0,area.top,SRCCOPY);
        EndPaint(list,&ps);
        return;
    }
    auto& frame=window.listFrame.dc;
    if (!frame) {
        window.listFrame.allocate(dc,{0,0,area.right,area.bottom});
        if (!frame) {
            EndPaint(list,&ps);
            window.endListMotion();
            return;
        }
        fill(frame,area,white);
        DefSubclassProc(list,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(frame),PRF_CLIENT);
    }
    const bool scrolling=window.wheelMotion.duration!=0;
    const int width=area.right,height=area.bottom-area.top;
    HDC buffer{};
    const auto paint=BeginBufferedPaint(dc,&area,BPBF_COMPATIBLEBITMAP,nullptr,&buffer);
    const auto target=paint?buffer:dc;
    if (scrolling) {
        const int dy=window.wheelOffset();
        const int edge=dy>0?area.top:area.bottom+dy;
        const int from=dy>0?area.top+window.wheelDistance-dy:area.bottom+window.wheelDistance;
        BitBlt(target,0,edge,width,std::abs(dy),old.dc,0,from,SRCCOPY);
        BitBlt(target,0,area.top+std::max(0,dy),width,height-std::abs(dy),
               frame,0,area.top+std::max(0,-dy),SRCCOPY);
    }
    if (!scrolling) {
        const float remaining=1-window.reveal.value;
        const int shift=window.slideDirection*int(std::round(window.px(30)*remaining));
        const int retreat=window.slideDirection*int(std::round(window.px(12)*(1-remaining)));
        fill(target,area,white);
        if (old.dc) {
            const int w=std::min(width,int(old.area.right))-std::abs(retreat);
            const int h=std::min(height,int(old.area.bottom-area.top));
            if (w>0 && h>0) BitBlt(target,std::max(0,-retreat),area.top,w,h,old.dc,std::max(0,retreat),area.top,SRCCOPY);
        }
        const BYTE opacity=BYTE(255-std::round((old.dc?255:65)*remaining));
        GdiAlphaBlend(target,std::max(0,shift),area.top,width-std::abs(shift),height,frame,
                      std::max(0,-shift),area.top,width-std::abs(shift),height,{AC_SRC_OVER,0,opacity,0});
    }
    if (paint) EndBufferedPaint(paint,TRUE);
    EndPaint(list,&ps);
}

static LRESULT CALLBACK listProcedure(HWND list,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    auto& window=*reinterpret_cast<Window*>(data);
    if (msg==WM_NCMOUSEMOVE && w==HTVSCROLL && window.hotBar!=list) {
        window.hotBar=list;
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE|TME_NONCLIENT,list,0};
        TrackMouseEvent(&track);
        RedrawWindow(list,nullptr,nullptr,RDW_FRAME|RDW_INVALIDATE);
    }
    if (msg==WM_NCMOUSELEAVE && window.hotBar==list) {
        window.hotBar=nullptr;
        RedrawWindow(list,nullptr,nullptr,RDW_FRAME|RDW_INVALIDATE);
    }
    if (msg==WM_NCPAINT && (GetWindowLongW(list,GWL_STYLE)&WS_VSCROLL)) {
        const auto result=DefSubclassProc(list,msg,w,l);
        SCROLLBARINFO bar{sizeof(bar)};
        if (!GetScrollBarInfo(list,OBJID_VSCROLL,&bar) || bar.rgstate[0]&STATE_SYSTEM_INVISIBLE) return result;
        RECT box;
        GetWindowRect(list,&box);
        OffsetRect(&bar.rcScrollBar,-box.left,-box.top);
        const auto dc=GetWindowDC(list);
        const auto r=bar.rcScrollBar;
        const bool hot=window.hotBar==list;
        const int x=(r.left+r.right)/2;
        const int radius=window.px(hot?4:2);
        fill(dc,r,white);
        SelectObject(dc,GetStockObject(DC_BRUSH));
        SelectObject(dc,GetStockObject(NULL_PEN));
        SetDCBrushColor(dc,hot?muted:night?RGB(92,95,103):RGB(188,192,199));
        RoundRect(dc,x-radius,r.top+bar.xyThumbTop,x+radius+1,r.top+bar.xyThumbBottom,radius*2,radius*2);
        if (hot) {
            SetBkMode(dc,TRANSPARENT);
            label(dc,{r.left,r.top,r.right,r.top+bar.dxyLineButton},L"\uE70E",window.symbolSmall,muted,DT_CENTER);
            label(dc,{r.left,r.bottom-bar.dxyLineButton,r.right,r.bottom},L"\uE70D",window.symbolSmall,muted,DT_CENTER);
        }
        ReleaseDC(list,dc);
        return result;
    }
    if (window.wallpaper && (msg==WM_MOUSEWHEEL || msg==WM_VSCROLL || msg==WM_HSCROLL ||
        msg==LVM_SCROLL || msg==LVM_ENSUREVISIBLE || msg==WM_KEYDOWN))
        InvalidateRect(list,nullptr,FALSE);
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(list,listProcedure,id);
    if (list==window.panes[0].list || list==window.panes[1].list) {
        const int side=list==window.panes[1].list;
        auto& p=window.panes[side];
        if (msg==WM_SIZE && p.gridSide && !p.groupRows.empty())
            SetTimer(window.hwnd,92+side,90,nullptr);
        if (msg==WM_XBUTTONUP) {
            window.focus(side);
            return SendMessageW(window.hwnd,msg,w,l);
        }
        if (msg==WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(w)&MK_CONTROL)) {
            window.focus(side);
            const int mode=std::clamp(std::min(p.current().grid,4)+(GET_WHEEL_DELTA_WPARAM(w)>0?1:-1),0,4);
            if (mode!=p.current().grid) window.changeView(Command(Details+mode));
            return 0;
        }
        if ((p.gridSide || (p.current().columns&lazyColumns)) && (msg==WM_MOUSEWHEEL || msg==WM_VSCROLL)) {
            p.scrolling=true;
            SetTimer(window.hwnd,64+side,125,nullptr);
        }
        if (msg==WM_MOUSEWHEEL && window.animate && !window.editing && p.gridSide && !p.loading && !(GET_KEYSTATE_WPARAM(w)&MK_SHIFT)) {
            const int top=GetScrollPos(list,SB_VERT);
            const int pending=window.enteringList==list?window.wheelOffset():0;
            window.endListMotion();
            window.previousList.capture(list);
            const auto result=DefSubclassProc(list,msg,w,l);
            const int distance=GetScrollPos(list,SB_VERT)-top+pending;
            if (window.previousList.dc && distance && std::abs(distance)<window.previousList.area.bottom) {
                window.enteringList=list;
                window.wheelDistance=distance;
                window.play(window.wheelMotion,120);
            }
            if (!window.wheelMotion.duration) window.previousList.reset();
            if (window.hoverList==list) window.trackRow(list,window.listPointer);
            InvalidateRect(list,nullptr,FALSE);
            return result;
        }
        if (msg==WM_MOUSEWHEEL && window.animate && !p.gridSide && !p.loading &&
            !window.editing && !(GET_KEYSTATE_WPARAM(w)&MK_SHIFT)) {
            UINT lines=3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0);
            const int page=ListView_GetCountPerPage(list);
            if (lines!=WHEEL_PAGESCROLL && page>1) {
                const int first=ListView_GetTopIndex(list);
                RECT row;
                if (!ListView_GetItemRect(list,first,&row,LVIR_BOUNDS)) return 0;
                const int height=row.bottom-row.top;
                const bool continuing=window.enteringList==list && window.wheelMotion.duration;
                const float previous=continuing?window.wheelRemainder:0;
                const int pending=continuing?window.wheelOffset():0;
                const int delta=GET_WHEEL_DELTA_WPARAM(w);
                const bool precise=std::abs(delta)<WHEEL_DELTA;
                const float pixels=-float(delta)*lines*height/WHEEL_DELTA-previous;
                const int steps=delta<0?int(std::ceil(pixels/height)):int(std::floor(pixels/height));
                if (!continuing) window.endListMotion();
                window.enteringList=nullptr;
                window.wheelMotion={};
                window.wheelRemainder=0;
                window.previousList.capture(list);
                if (steps) {
                    window.clearListFrame();
                    ListView_Scroll(list,0,steps*height);
                }
                const auto distance=(ListView_GetTopIndex(list)-first)*height+pending;
                if (window.previousList.dc && distance && std::abs(distance)<page*height) {
                    window.enteringList=list;
                    window.wheelDistance=distance;
                    if (precise && ListView_GetTopIndex(list)==first+steps)
                        window.wheelRemainder=steps*height-pixels;
                    window.play(window.wheelMotion,precise?58:145);
                }
                if (!window.wheelMotion.duration) window.endListMotion();
                InvalidateRect(list,nullptr,FALSE);
                return 0;
            }
        }
        if (window.enteringList==list && window.wheelMotion.duration &&
            (msg==WM_MBUTTONUP || msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK || msg==WM_RBUTTONDOWN)) {
            const int dy=window.wheelOffset();
            window.endListMotion();
            ListView_Scroll(list,0,-dy);
        }
        if (msg==WM_MBUTTONUP || msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK || msg==WM_RBUTTONDOWN) {
            const int row=p.itemAt({GET_X_LPARAM(l),GET_Y_LPARAM(l)});
            if (row>=0 && !p.visible[row]->folder) {
                if (msg!=WM_LBUTTONDOWN || p.visible[row]->name.empty()) return 0;
                window.focus(side);
                p.remember();
                const auto& name=p.visible[row]->name;
                auto& collapsed=p.current().collapsed;
                if (!collapsed.erase(name)) collapsed.insert(name);
                window.saveView(&p);
                p.rebuild(true);
                window.scheduleSizes(side);
                window.schedulePreview();
                InvalidateRect(window.hwnd,nullptr,FALSE);
                return 0;
            }
            if (window.checkItems && row>=0 && (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK)) {
                RECT icon;
                ListView_GetItemRect(list,row,&icon,LVIR_ICON);
                if (p.gridSide) {
                    icon.left=(icon.left+icon.right)/2-LOWORD(ListView_GetItemSpacing(list,FALSE))/2+window.px(4);
                    icon.right=icon.left+window.px(21);
                    icon.bottom=icon.top+window.px(21);
                }
                if (PtInRect(&icon,POINT{GET_X_LPARAM(l),GET_Y_LPARAM(l)})) {
                    if (msg==WM_LBUTTONDBLCLK) return 0;
                    window.focus(side);
                    const auto selected=ListView_GetItemState(list,row,LVIS_SELECTED);
                    ListView_SetItemState(list,row,LVIS_FOCUSED|(selected^LVIS_SELECTED),LVIS_SELECTED|LVIS_FOCUSED);
                    ListView_SetSelectionMark(list,row);
                    return 0;
                }
            }
            if (msg==WM_MBUTTONUP && row>=0 && p.visible[row]->directory()) {
                const auto path=p.visible[row]->path();
                window.focus(side);
                window.openTab(path);
                return 0;
            }
        }
        if (msg==WM_KEYDOWN && !p.gridSide && !p.groupRows.empty() && (w==VK_DOWN || w==VK_UP || w==VK_HOME)) {
            const int step=w==VK_UP?-1:1;
            const int next=w==VK_HOME?0:ListView_GetNextItem(list,-1,LVNI_FOCUSED)+step;
            if (next>=0 && next<int(p.visible.size()) && !p.visible[next]->folder) {
                int dest=next+step;
                while (dest>=0 && dest<int(p.visible.size()) && !p.visible[dest]->folder) dest+=step;
                if (dest<0 || dest>=int(p.visible.size())) return 0;
                if (GetKeyState(VK_SHIFT)>=0) ListView_SetItemState(list,-1,0,LVIS_SELECTED);
                ListView_SetItemState(list,dest,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                ListView_EnsureVisible(list,dest,FALSE);
                return 0;
            }
        }
    }
    if ((msg==WM_SIZE || msg==WM_MOUSEWHEEL || msg==WM_VSCROLL || msg==LVM_ENSUREVISIBLE || msg==LVM_SCROLL) &&
        (list==window.panes[0].list || list==window.panes[1].list))
        window.scheduleSizes(list==window.panes[1].list);
    if (window.enteringList==list && window.wheelMotion.duration && msg==LVM_SETITEMCOUNT) window.endListMotion();
    if (window.enteringList==list && (window.reveal.duration || window.previousList.dc)) {
        if (msg==LVM_SETITEMCOUNT || msg==LVM_SETITEMSTATE || msg==LVM_REDRAWITEMS || msg==WM_SIZE ||
            msg==LVM_ENSUREVISIBLE || msg==WM_SETFONT)
            window.clearListFrame();
        if (msg==WM_MOUSEWHEEL || msg==WM_VSCROLL || msg==WM_HSCROLL || msg==WM_KEYDOWN ||
            msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN || (msg==LVM_SCROLL && (window.wheelMotion.duration || window.reveal.duration)) ||
            (msg==WM_SIZE && (window.wheelMotion.duration || window.reveal.duration)) ||
            (msg==WM_NOTIFY && reinterpret_cast<NMHDR*>(l)->code==HDN_BEGINTRACKW) ||
            (msg==WM_SHOWWINDOW && !w)) {
            window.endListMotion();
        }
        if (msg==WM_PAINT && (window.previousList.dc || ListView_GetItemCount(list)>0)) {
            paintListTransition(window,list);
            return 0;
        }
    }
    if (msg==WM_MOUSEMOVE) window.trackRow(list,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});
    if (window.hoverList==list) {
        if (msg==WM_MOUSELEAVE || (msg==WM_SHOWWINDOW && !w))
            window.trackRow(nullptr,{});
        if (msg==WM_MOUSEWHEEL || msg==WM_VSCROLL || msg==WM_KEYDOWN ||
            msg==LVM_SCROLL || msg==LVM_ENSUREVISIBLE || msg==LVM_SETITEMCOUNT || msg==WM_SIZE) {
            const auto result=DefSubclassProc(list,msg,w,l);
            if (window.hoverList==list) window.trackRow(list,window.listPointer);
            return result;
        }
    }
    if (msg!=WM_NOTIFY) return DefSubclassProc(list,msg,w,l);
    const auto header=reinterpret_cast<NMHDR*>(l);
    const bool files=list==window.panes[0].list || list==window.panes[1].list;
    if (files && header->code==HDN_ENDDRAG) SetTimer(window.hwnd,77+(list==window.panes[1].list),10,nullptr);
    if (files && header->code==HDN_DROPDOWN) {
        const auto column=reinterpret_cast<NMHEADERW*>(l)->iItem;
        RECT box;
        Header_GetItemRect(header->hwndFrom,column,&box);
        POINT point{box.right-window.px(24),box.bottom};
        ClientToScreen(header->hwndFrom,&point);
        window.filterMenu(list==window.panes[1].list,column,point);
        return 0;
    }
    if (header->code==HDN_ENDTRACKW && (list==window.panes[0].list || list==window.panes[1].list)) {
        auto& p=window.panes[list==window.panes[1].list];
        const auto& track=*reinterpret_cast<NMHEADERW*>(l);
        const auto width=track.pitem->cxy;
        if (width>=window.px(32)) {
            p.current().widths[track.iItem]=MulDiv(width,96,window.dpi);
            window.saveView(&p);
        }
    }
    if (header->code!=NM_CUSTOMDRAW || header->hwndFrom!=ListView_GetHeader(list))
        return DefSubclassProc(list,msg,w,l);
    auto& draw=*reinterpret_cast<NMCUSTOMDRAW*>(l);
    if (draw.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    auto r=draw.rc;
    const int pad=MulDiv(9,GetDpiForWindow(list),96);
    fill(draw.hdc,r,(draw.uItemState&CDIS_HOT)?pale:white);
    if (window.wallpaper && window.backdropLayout.right && !(draw.uItemState&CDIS_HOT))
        window.paintPaper(header->hwndFrom,draw.hdc,r);
    fill(draw.hdc,{r.left,r.bottom-1,r.right,r.bottom},line);
    if (r.right>r.left) fill(draw.hdc,{r.right-1,r.top+window.px(5),r.right,r.bottom-window.px(5)},line);
    wchar_t title[80]{};
    HDITEMW item{HDI_TEXT|HDI_FORMAT};
    item.pszText=title;
    item.cchTextMax=ARRAYSIZE(title);
    Header_GetItem(header->hwndFrom,int(draw.dwItemSpec),&item);
    r.left+=pad;
    r.right-=pad;
    SetBkMode(draw.hdc,TRANSPARENT);
    if (files) {
        const auto& pane=window.panes[list==window.panes[1].list];
        const bool filtered=pane.tabs[pane.index].filters.contains(int(draw.dwItemSpec));
        if (filtered || draw.uItemState&CDIS_HOT) {
            label(draw.hdc,r,filtered?L"\uE71C":L"\uE70D",window.symbolSmall,ink,DT_RIGHT);
            r.right-=window.px(18);
        }
    }
    if (item.fmt&(HDF_SORTUP|HDF_SORTDOWN)) {
        label(draw.hdc,r,item.fmt&HDF_SORTUP?L"\uE70E":L"\uE70D",window.symbolSmall,muted,DT_RIGHT);
        r.right-=window.px(16);
    }
    label(draw.hdc,r,title,window.captionFont,item.fmt&(HDF_SORTUP|HDF_SORTDOWN)?ink:muted);
    return CDRF_SKIPDEFAULT;
}

void styleList(HWND list) {
    ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
    ListView_SetTextColor(list,ink);
    SetWindowSubclass(list,listProcedure,1,GetWindowLongPtrW(GetParent(list),GWLP_USERDATA));
}

double animationTime() {
    return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Window::requestFrame() {
    const double now=animationTime();
    nextFrame+=framePeriod;
    if (nextFrame<=now) nextFrame=now+framePeriod-std::fmod(now-nextFrame,framePeriod);
    LARGE_INTEGER due;
    due.QuadPart=-LONGLONG((nextFrame-now)*10000);
    SetWaitableTimer(frameTimer,&due,0,nullptr,nullptr,FALSE);
}

void Window::play(Transition& motion,int milliseconds) {
    if (!animate) return;
    motion={animationTime(),motionLevel==1?milliseconds*2/3:milliseconds,0};
    if (ticking) return;
    ticking=true;
    if (!frameTimerChecked) {
        frameTimerChecked=true;
        frameTimer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
        if (frameTimer) RegisterWaitForSingleObject(&frameWait,frameTimer,[](void* context,BOOLEAN) {
            PostMessageW(static_cast<HWND>(context),AnimationFrame,0,0);
        },hwnd,INFINITE,WT_EXECUTEDEFAULT);
    }
    if (!frameWait) {
        SetTimer(hwnd,31,15,nullptr);
        return;
    }
    MONITORINFOEXW monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&monitor);
    DEVMODEW mode{};
    mode.dmSize=sizeof(mode);
    EnumDisplaySettingsW(monitor.szDevice,ENUM_CURRENT_SETTINGS,&mode);
    framePeriod=1000.0/std::clamp(mode.dmDisplayFrequency,60ul,240ul);
    nextFrame=motion.start;
    requestFrame();
}

void Window::tick() {
    const auto now=animationTime();
    bool running=false;
    const bool resizing=taskMotion.duration || previewMotion.duration;
    for (auto motion:{&launchMotion,&tabMotion,&sideMotion,&hoverMotion,&focusMotion,&graphMotion,&reveal,&pressMotion,&filterMotion,&taskMotion,&previewMotion,&treeMotion,&pathMotion,
                      &rowMotion,&scrollMotion,&wheelMotion,&tabSizeMotion,&dragMotion,&paneMotion,&imageMotion}) {
        if (!motion->duration) continue;
        const float previous=motion->value;
        const float t=float((now-motion->start)/motion->duration);
        const bool spring=motion==&tabMotion || motion==&sideMotion || motion==&filterMotion || motion==&launchMotion;
        if (!animate || t>=1) *motion={};
        if (motion->duration) {
            running=true;
            motion->value=spring?1-std::exp(-7.f*t)*(std::cos(7.f*t)+std::sin(7.f*t)):
                1-(1-t)*(1-t)*(1-t);
        }
        if (motion==&launchMotion) {
            const auto offset=[&](float value) { return int(std::round(px(22)*(1-value))); };
            if (!previous || offset(previous)!=offset(motion->value))
                SetWindowPos(hwnd,nullptr,launchPosition.x,launchPosition.y+offset(motion->value),0,0,
                             SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER);
            if (!motion->duration) {
                finishLaunch();
                continue;
            }
            const float fade=std::max(0.f,1-t*1.35f);
            SetLayeredWindowAttributes(hwnd,0,BYTE(255*(1-fade*fade*fade)),LWA_ALPHA);
            continue;
        }
        if (motion==&treeMotion && !motion->duration) finishFold();
        if (motion==&wheelMotion) {
            if (!motion->duration && animate && std::abs(wheelRemainder)>=1) {
                wheelDistance=int(std::round(wheelRemainder));
                const int height=px(compact?24:36);
                if (std::abs(wheelDistance)>height/2) {
                    const int shift=wheelDistance>0?-height:height;
                    const auto list=enteringList;
                    enteringList=nullptr;
                    previousList.capture(list);
                    clearListFrame();
                    ListView_Scroll(list,0,shift);
                    enteringList=list;
                    wheelDistance+=shift;
                }
                wheelRemainder=0;
                if (wheelDistance) {
                    play(wheelMotion,110);
                    running=true;
                }
            }
            if (!motion->duration) endListMotion();
            if (enteringList) InvalidateRect(enteringList,nullptr,FALSE);
            continue;
        }
        if (motion==&scrollMotion) {
            auto& position=scrollTree?scroll:computerScroll;
            position=std::clamp(int(std::round(scrollFrom+(scrollTo-scrollFrom)*motion->value)),0,scrollTree?maxScroll:computerMaxScroll);
            InvalidateRect(hwnd,scrollTree?&sidebar:&content,FALSE);
            continue;
        }
        if (motion==&imageMotion) {
            if (!motion->duration) previousImage.reset();
            InvalidateRect(hwnd,&previewRect,FALSE);
            continue;
        }
        if (motion==&rowMotion) {
            for (auto [list,index]:{std::pair{previousListHover,previousRow},std::pair{hoverList,hoverRow}}) {
                RECT row;
                if (index>=0 && ListView_GetItemRect(list,index,&row,LVIR_BOUNDS)) InvalidateRect(list,&row,FALSE);
            }
            continue;
        }
        if (motion==&reveal) {
            if (!motion->duration) {
                previousList.reset();
                clearListFrame();
            }
            InvalidateRect(enteringList,nullptr,FALSE);
            for (auto& p:panes)
                if (p.list==enteringList && IsWindowVisible(p.empty)) InvalidateRect(p.empty,nullptr,TRUE);
            continue;
        }
        if (resizing && tool==Tool::Browse) continue;
        if (motion==&hoverMotion) {
            for (int index:{hover,previousHover})
                if (size_t(index)<hits.size()) InvalidateRect(hwnd,&hits[index].rect,FALSE);
            continue;
        }
        if (motion==&pressMotion) {
            auto dirty=pressBox;
            InflateRect(&dirty,px(7),px(7));
            InvalidateRect(hwnd,&dirty,FALSE);
            continue;
        }
        if (motion==&sideMotion || motion==&treeMotion) {
            InvalidateRect(hwnd,&sidebar,FALSE);
            continue;
        }
        if (motion==&pathMotion) {
            auto address=panes[pathSide].addressBox;
            InflateRect(&address,px(4),px(4));
            InvalidateRect(hwnd,&address,FALSE);
            const auto inset=[&](float value) { return int(px(4)*4*value*(1-value)); };
            if (sideTarget>=0 && inset(previous)!=inset(motion->value)) {
                const int y=sideTarget-scroll;
                const RECT lens{0,y-px(10),sidebar.right,y+px(42)};
                InvalidateRect(hwnd,&lens,FALSE);
            }
            continue;
        }
        const RECT header{sidebar.right,0,content.right,tool==Tool::Space?reportY:px(198)};
        InvalidateRect(hwnd,&header,FALSE);
    }
    if (resizing && tool==Tool::Browse) layout();
    ticking=running;
    if (running && frameWait) requestFrame();
    if (!running && !frameWait) KillTimer(hwnd,31);
}

void Window::enterList(HWND list,bool returning) {
    clearListFrame();
    if (enteringList!=list || wheelMotion.duration || !animate) endListMotion();
    enteringList=list;
    slideDirection=returning?-1:1;
    play(reveal,235);
    if (previousList.dc && list==panes[pathSide].list) play(pathMotion,235);
    InvalidateRect(list,nullptr,FALSE);
}

void Window::drawCheck(HDC dc,RECT icon,bool selected) {
    const int size=px(18);
    const int x=(icon.left+icon.right-size)/2,y=(icon.top+icon.bottom-size)/2;
    RECT box{x,y,x+size,y+size};
    fill(dc,box,selected?ink:white);
    SetDCBrushColor(dc,muted);
    FrameRect(dc,&box,HBRUSH(GetStockObject(DC_BRUSH)));
    if (selected) label(dc,box,L"\uE73E",symbolSmall,white,DT_CENTER);
}

COLORREF Window::selectionTint() const {
    const COLORREF colors[]{night?RGB(164,190,229):RGB(62,106,164),RGB(50,136,247),RGB(30,174,128),RGB(157,113,238)};
    return colors[accentIndex];
}

static COLORREF mixColor(COLORREF a,COLORREF b,float amount) {
    const auto channel=[&](int x,int y) { return int(x+(y-x)*amount); };
    return RGB(channel(GetRValue(a),GetRValue(b)),channel(GetGValue(a),GetGValue(b)),channel(GetBValue(a),GetBValue(b)));
}

LRESULT Window::styleRows(NMLVCUSTOMDRAW& drawing) {
    const auto& paint=drawing.nmcd;
    const auto list=paint.hdr.hwndFrom;
    if (list==panes[0].list || list==panes[1].list) {
        auto& p=panes[list==panes[1].list];
        if (p.gridSide) return drawGrid(p,drawing);
        if (paint.dwDrawStage==CDDS_ITEMPREPAINT && paint.dwItemSpec<p.visible.size() &&
            !p.visible[paint.dwItemSpec]->folder) {
            auto box=paint.rc;
            fill(paint.hdc,box,night?pale:RGB(242,243,245));
            box.left+=px(12);
            SetBkMode(paint.hdc,TRANSPARENT);
            const auto& name=p.visible[paint.dwItemSpec]->name;
            label(paint.hdc,box,p.current().collapsed.contains(name)?L"\uE76C":L"\uE70D",symbolSmall,muted);
            box.left+=px(21);
            label(paint.hdc,box,name,strong,ink);
            return CDRF_SKIPDEFAULT;
        }
    }
    const bool paper=wallpaper && backdropLayout.right && transparency[2];
    const bool files=list==panes[0].list || list==panes[1].list;
    const bool names=files || (list==results && (tool==Tool::Tags || (tool==Tool::Space && fileRanking())));
    const bool tracking=paint.hdr.hwndFrom==hoverList && hoverRow>=0;
    const COLORREF hoverShade=night?RGB(46,49,55):RGB(229,233,238);
    const COLORREF selectedHover=night?RGB(80,84,93):RGB(197,202,208);
    if (paint.dwDrawStage==CDDS_PREPAINT) {
        if (paper) paintPaper(list,paint.hdc,paint.rc);
        if (!names) return CDRF_NOTIFYITEMDRAW|((tracking || paper)?CDRF_NOTIFYPOSTPAINT:0);
        const auto header=ListView_GetHeader(list);
        const int count=Header_GetItemCount(header);
        cells={};
        for (int i=0;i<count;++i) {
            auto& cell=cells[i];
            Header_GetItemRect(header,i,&cell);
            if (cell.left==cell.right) continue;
            MapWindowPoints(header,list,reinterpret_cast<POINT*>(&cell),2);
        }
        return CDRF_NOTIFYITEMDRAW;
    }
    if (names && paint.dwDrawStage==CDDS_ITEMPREPAINT) {
        const int index=int(paint.dwItemSpec);
        const auto dc=paint.hdc;
        const auto state=ListView_GetItemState(list,index,LVIS_SELECTED|LVIS_FOCUSED);
        const bool selected=(state&LVIS_SELECTED)!=0;
        const bool focused=(state&LVIS_FOCUSED) && GetFocus()==list && !(SendMessageW(list,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS);
        const bool scrolling=list==enteringList && wheelMotion.duration;
        const bool hot=!scrolling && tracking && index==hoverRow;
        const bool leaving=!scrolling && rowMotion.duration && previousListHover==list && previousRow==index;
        const float amount=hot?rowMotion.value:leaving?1-rowMotion.value:0;
        const auto tint=selectionTint();
        const auto stripe=index%2?mixColor(white,ink,.016f):white;
        auto area=paint.rc;
        if (!paper) fill(dc,area,stripe);
        if (selected || amount>0 || focused) {
            const bool inactive=files && dual && list!=pane().list;
            const float strength=selected?(inactive?.095f:.22f):0;
            const auto shade=mixColor(stripe,tint,strength+amount*.10f);
            const auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
            const auto pen=SelectObject(dc,GetStockObject(focused?DC_PEN:NULL_PEN));
            SetDCBrushColor(dc,shade);
            SetDCPenColor(dc,tint);
            InflateRect(&area,-1,-1);
            RoundRect(dc,area.left,area.top,area.right,area.bottom,px(13),px(13));
            SelectObject(dc,pen);
            SelectObject(dc,brush);
        }
        SetBkMode(dc,TRANSPARENT);
        const int center=(paint.rc.top+paint.rc.bottom)/2;
        NMLVDISPINFOW info{};
        info.hdr={list,paint.hdr.idFrom,LVN_GETDISPINFOW};
        wchar_t text[1024];
        info.item.iItem=index;
        info.item.pszText=text;
        info.item.cchTextMax=ARRAYSIZE(text);
        for (int col=0;col<columnCount;++col) {
            RECT cell{cells[col].left,paint.rc.top,cells[col].right,paint.rc.bottom};
            if (cell.left==cell.right || !RectVisible(dc,&cell)) continue;
            info.item.mask=col?LVIF_TEXT:LVIF_TEXT|LVIF_IMAGE;
            info.item.iSubItem=col;
            text[0]=0;
            notify(&info.hdr);
            cell.right-=px(8);
            if (col) {
                cell.left+=px(9);
                label(dc,cell,text,font,muted);
                continue;
            }
            RECT icon;
            ListView_GetItemRect(list,index,&icon,LVIR_ICON);
            const int saved=SaveDC(dc);
            IntersectClipRect(dc,cell.left,cell.top,cell.right+px(8),cell.bottom);
            ImageList_Draw(images,info.item.iImage,dc,icon.left+px(2),icon.top,ILD_TRANSPARENT);
            if (files && checkItems && (selected || hot)) drawCheck(dc,icon,selected);
            cell.left=icon.right+px(5);
            if (!tags.empty()) {
                const auto mask=tagMask(files?panes[list==panes[1].list].visible[index]->path():
                    tool==Tool::Space?spaceFiles[index]->path:report->rows[rowIndex[index]].path);
                const int count=std::popcount(mask);
                if (count) {
                    const int reserve=px(count>3?64:46);
                    const int step=std::clamp(int(cell.right-cell.left-reserve)/count,px(6),px(14));
                    const int size=std::min(px(11),step-1);
                    int x=cell.right-size/2;
                    cell.right-=count*step+px(4);
                    for (int color=allTags-1;color>=0;--color) {
                        if (!(mask&(1u<<color))) continue;
                        tagDot(dc,x,center,size,color);
                        x-=step;
                    }
                }
            }
            if (files && cell.right-cell.left>px(150)) {
                auto& p=panes[list==panes[1].list];
                if (p.scan->textQuery || !p.current().query.content.empty()) {
                    Scan::Excerpt snippet;
                    {
                        std::lock_guard guard(p.scan->lock);
                        const auto it=p.scan->excerpts.find(p.visible[index]->path());
                        if (it!=p.scan->excerpts.end()) snippet=it->second;
                    }
                    if (!snippet.text.empty()) {
                        SelectObject(dc,font);
                        SIZE extent;
                        GetTextExtentPoint32W(dc,text,lstrlenW(text),&extent);
                        RECT excerptBox=cell;
                        cell.right=cell.left+std::min(extent.cx,(cell.right-cell.left)/2);
                        excerptBox.left=cell.right+px(12);
                        SelectObject(dc,captionFont);
                        auto hit=snippet.text.substr(snippet.start,snippet.length);
                        auto before=snippet.text.substr(0,snippet.start);
                        GetTextExtentPoint32W(dc,before.c_str(),int(before.size()),&extent);
                        if (extent.cx>(excerptBox.right-excerptBox.left)/3) {
                            before.clear();
                            extent.cx=0;
                        }
                        label(dc,excerptBox,before,captionFont,muted);
                        excerptBox.left+=extent.cx;
                        GetTextExtentPoint32W(dc,hit.c_str(),int(hit.size()),&extent);
                        RECT mark=excerptBox;
                        mark.right=std::min(excerptBox.right,excerptBox.left+extent.cx);
                        mark.top=center-extent.cy/2;
                        mark.bottom=mark.top+extent.cy;
                        fill(dc,mark,night?RGB(116,84,24):RGB(255,226,139));
                        label(dc,excerptBox,hit,captionFont,ink);
                        excerptBox.left+=extent.cx;
                        if (excerptBox.left<excerptBox.right) label(dc,excerptBox,snippet.text.substr(snippet.start+hit.size()),captionFont,muted);
                    }
                }
            }
            if (cell.right>cell.left) label(dc,cell,text,font,ink);
            RestoreDC(dc,saved);
        }
        return CDRF_SKIPDEFAULT;
    }
    RECT row;
    if (tracking && paint.dwDrawStage==CDDS_POSTPAINT && ListView_GetItemRect(hoverList,hoverRow,&row,LVIR_BOUNDS)) {
        const bool selected=ListView_GetItemState(hoverList,hoverRow,LVIS_SELECTED)!=0;
        const auto shade=selected?selectedHover:hoverShade;
        RECT area;
        GetClientRect(hoverList,&area);
        if (row.right<area.right) fill(paint.hdc,{row.right,row.top,area.right,row.bottom},shade);
        if (hoverList!=log) {
            RECT icon;
            ListView_GetItemRect(hoverList,hoverRow,&icon,LVIR_ICON);
            fill(paint.hdc,{icon.left,row.top,icon.right,row.bottom},shade);
            LVITEMW item{LVIF_IMAGE};
            item.iItem=hoverRow;
            ListView_GetItem(hoverList,&item);
            ImageList_Draw(images,item.iImage,paint.hdc,icon.left,icon.top,ILD_TRANSPARENT);
        }
        fill(paint.hdc,{0,row.top+px(5),px(3),row.bottom-px(5)},RGB(65,70,78));
    }
    if (paper && list!=log && paint.dwDrawStage==CDDS_POSTPAINT) {
        const int first=ListView_GetTopIndex(list);
        const int end=std::min(ListView_GetItemCount(list),first+ListView_GetCountPerPage(list)+2);

        for (int i=first;i<end;++i) {
            RECT icon;
            if (!ListView_GetItemRect(list,i,&icon,LVIR_ICON) || !RectVisible(paint.hdc,&icon)) continue;

            if (paper && (!tracking || i!=hoverRow) && !ListView_GetItemState(list,i,LVIS_SELECTED)) {
                paintPaper(list,paint.hdc,icon);
                LVITEMW item{LVIF_IMAGE};
                item.iItem=i;
                ListView_GetItem(list,&item);
                ImageList_Draw(images,item.iImage,paint.hdc,icon.left,icon.top,ILD_TRANSPARENT);
            }
        }
    }
    switch (drawing.nmcd.dwDrawStage) {
    case CDDS_ITEMPREPAINT: {
        const int index=int(paint.dwItemSpec);
        const bool selected=ListView_GetItemState(list,index,LVIS_SELECTED)!=0;
        drawing.nmcd.uItemState&=~(CDIS_SELECTED|CDIS_HOT);
        drawing.clrTextBk=paper?CLR_NONE:index%2?(night?panel:RGB(249,249,249)):white;
        if (selected) drawing.clrTextBk=night?RGB(63,68,75):RGB(211,214,218);
        if (tracking && index==hoverRow) drawing.clrTextBk=selected?selectedHover:hoverShade;
        return CDRF_NOTIFYSUBITEMDRAW;
    }
    case CDDS_SUBITEM|CDDS_ITEMPREPAINT:
        drawing.nmcd.uItemState&=~(CDIS_SELECTED|CDIS_HOT);
        drawing.clrText=drawing.iSubItem==0?ink:muted;
        return CDRF_NEWFONT;
    }
    return CDRF_DODEFAULT;
}
