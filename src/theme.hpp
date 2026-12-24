#pragma once
#include "core.hpp"

namespace qf {
inline constexpr int uiBodySize=12;
inline constexpr int uiHeadingSize=13;
inline constexpr int uiTitleSize=21;

struct UiTheme {
    COLORREF background,rail,surface,field,edge,ink,muted,disabled,hover,selected,accent,accentHover,onAccent,pressed,focus,error,errorBg,success,successBg,warning,warningBg;
};

inline constexpr UiTheme graphiteTheme{
    .background=RGB(19,21,27),.rail=RGB(25,28,36),.surface=RGB(30,34,45),.field=RGB(22,25,34),
    .edge=RGB(62,69,88),.ink=RGB(238,241,248),.muted=RGB(162,171,192),.disabled=RGB(115,123,144),.hover=RGB(43,48,63),
    .selected=RGB(56,68,104),.accent=RGB(158,180,255),.accentHover=RGB(180,197,255),.onAccent=RGB(19,28,58),.pressed=RGB(132,156,238),
    .focus=RGB(158,180,255),.error=RGB(255,148,162),.errorBg=RGB(62,31,42),
    .success=RGB(74,222,128),.successBg=RGB(26,56,42),.warning=RGB(251,191,36),.warningBg=RGB(60,48,26)
};
inline constexpr UiTheme porcelainTheme{
    .background=RGB(245,246,250),.rail=RGB(236,239,246),.surface=RGB(255,255,255),.field=RGB(255,255,255),
    .edge=RGB(214,218,226),.ink=RGB(28,32,42),.muted=RGB(92,100,117),.disabled=RGB(144,149,162),.hover=RGB(234,237,244),
    .selected=RGB(214,227,254),.accent=RGB(37,83,186),.accentHover=RGB(29,69,159),.onAccent=RGB(255,255,255),.pressed=RGB(23,55,130),
    .focus=RGB(46,115,249),.error=RGB(186,32,56),.errorBg=RGB(252,235,238),
    .success=RGB(21,128,61),.successBg=RGB(232,247,238),.warning=RGB(180,83,9),.warningBg=RGB(254,245,231)
};
inline constexpr COLORREF tooltipSurface=RGB(36,40,50),tooltipInk=RGB(248,250,252);
inline constexpr COLORREF recordingRed=RGB(227,66,89);

constexpr const UiTheme& uiTheme(bool light) { return light ? porcelainTheme : graphiteTheme; }
constexpr Pixel uiPixel(COLORREF color) { return solid(GetRValue(color),GetGValue(color),GetBValue(color)); }
inline Gdiplus::Color uiColor(COLORREF color,BYTE alpha=255) {
    return {alpha,GetRValue(color),GetGValue(color),GetBValue(color)};
}
bool highContrastEnabled();

void applyWindowTheme(HWND window,bool light);
void roundFill(Gdiplus::Graphics& graphics,Box bounds,float radius,Gdiplus::Color fill,const Gdiplus::Pen* edge=nullptr);
void roundFill(HDC dc,Box bounds,int radius,COLORREF fill,COLORREF edge);
void trackButtonHover(HWND button);
void drawUiButton(const DRAWITEMSTRUCT& button,const UiTheme& theme,HFONT font,std::wstring_view label,bool primary,
    std::optional<COLORREF> backdrop={});

// Owns the popup and all of its submenus until tracking finishes.
int showUiMenu(HMENU menu,HWND owner,Pt position,bool light);
}
