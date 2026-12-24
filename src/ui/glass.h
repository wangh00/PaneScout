#pragma once
#include "window.h"

inline COLORREF white=RGB(255,255,255),ink=RGB(24,24,24),muted=RGB(98,98,98);
inline COLORREF line=RGB(228,228,228),panel=RGB(247,247,247),pale=RGB(238,238,238);
inline COLORREF accent=RGB(10,10,10);
inline bool night=false;
void applyTheme(int mode);
void tagDot(HDC dc,int x,int y,int diameter,int color);
HICON monochromeIcon(HICON source);
enum class Material { Glass, Active, Primary, Hover, Input, Focus, Selection, Panel, Card, MenuHighlight, Frame };
void clipFrame(HWND target,HWND owner);
void fill(HDC dc, RECT rect, COLORREF color);
void label(HDC dc,RECT rect,const wstring& text,HFONT font,COLORREF color,UINT align=DT_LEFT);
void column(HWND list,int number,LPCWSTR title,int width);
void backdrop(HDC dc,RECT area,int left,int top);
void styleList(HWND list);
double animationTime();
RECT centerDialog(HWND dialog,int width,int height);

struct DialogShade {
    HWND owner{}, layer{};
    void open(HWND dialog,float opacity=1);
    void fade(float opacity);
    ~DialogShade();
};
