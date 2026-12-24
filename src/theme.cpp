#include "theme.hpp"

#include <commctrl.h>
#include <dwmapi.h>

using namespace Gdiplus;

namespace qf {
bool highContrastEnabled() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0) &&
        (contrast.dwFlags&HCF_HIGHCONTRASTON)!=0;
}

void applyWindowTheme(HWND window,bool light) {
    const auto& theme=uiTheme(light);
    BOOL dark=!light;
    DWM_WINDOW_CORNER_PREFERENCE corners=DWMWCP_ROUND;
    DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&corners,sizeof(corners));
    DwmSetWindowAttribute(window,DWMWA_CAPTION_COLOR,&theme.surface,sizeof(theme.surface));
    DwmSetWindowAttribute(window,DWMWA_TEXT_COLOR,&theme.ink,sizeof(theme.ink));
    DwmSetWindowAttribute(window,DWMWA_BORDER_COLOR,&theme.edge,sizeof(theme.edge));
}

void roundFill(Graphics& graphics,Box b,float radius,Color fill,const Pen* edge) {
    if (!b.valid()) return;
    const float x=static_cast<float>(b.x),y=static_cast<float>(b.y);
    const float w=b.w-1.f,h=b.h-1.f,d=std::min({radius*2.f,w,h});
    SolidBrush brush(fill);
    if (d<1.f) {
        graphics.FillRectangle(&brush,x,y,w+1.f,h+1.f);
        if (edge) graphics.DrawRectangle(edge,x,y,w,h);
        return;
    }
    GraphicsPath path;
    path.AddArc(x,y,d,d,180,90);
    path.AddArc(x+w-d,y,d,d,270,90);
    path.AddArc(x+w-d,y+h-d,d,d,0,90);
    path.AddArc(x,y+h-d,d,d,90,90);
    path.CloseFigure();
    graphics.FillPath(&brush,&path);
    if (edge) graphics.DrawPath(edge,&path);
}

void roundFill(HDC dc,Box bounds,int radius,COLORREF fill,COLORREF edge) {
    Graphics graphics(dc);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    Pen rim(uiColor(edge));
    roundFill(graphics,bounds,static_cast<float>(radius),uiColor(fill),&rim);
}

namespace {
constexpr wchar_t hoverProp[]=L"qf.hot";

LRESULT CALLBACK hoverProc(HWND button,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if (message==WM_MOUSEMOVE) {
        if (!GetPropW(button,hoverProp)) {
            SetPropW(button,hoverProp,reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,button,0};
            TrackMouseEvent(&tracking);
            InvalidateRect(button,nullptr,FALSE);
        }
    } else if (message==WM_MOUSELEAVE) {
        if (GetPropW(button,hoverProp)) {
            RemovePropW(button,hoverProp);
            InvalidateRect(button,nullptr,FALSE);
        }
    } else if (message==WM_ENABLE) {
        InvalidateRect(button,nullptr,FALSE);
    } else if (message==WM_NCDESTROY) {
        RemovePropW(button,hoverProp);
        RemoveWindowSubclass(button,hoverProc,id);
    }
    return DefSubclassProc(button,message,wp,lp);
}
}

void trackButtonHover(HWND button) {
    SetWindowSubclass(button,hoverProc,1,0);
}

void drawUiButton(const DRAWITEMSTRUCT& item,const UiTheme& theme,HFONT font,std::wstring_view label,bool primary,
    std::optional<COLORREF> backdrop) {
    auto b=rect(item.rcItem);
    if (!b.valid()) return;
    auto px=[&](int value) { return dpiScale(item.hwndItem,value); };
    auto at=cursor();
    bool hot=(item.itemState&ODS_HOTLIGHT)!=0 || WindowFromPoint({at.x,at.y})==item.hwndItem;
    bool pressed=(item.itemState&ODS_SELECTED)!=0,disabled=(item.itemState&ODS_DISABLED)!=0;
    auto color=theme.field;
    auto labelColor=disabled ? theme.disabled : theme.ink;
    auto border=theme.edge;
    if (primary && !disabled) {
        color=pressed ? theme.pressed : hot ? theme.accentHover : theme.accent;
        labelColor=theme.onAccent;
        border=color;
    } else if (disabled) {
        color=theme.hover;
        border=theme.edge;
    } else if (pressed || hot) {
        color=pressed ? theme.selected : theme.hover;
        border=pressed ? theme.accent : theme.edge;
    }
    Image back(b.w,b.h);
    auto dc=back.dc();
    Box local{0,0,b.w,b.h};
    fillRect(dc,local,backdrop.value_or(theme.surface));
    roundFill(dc,local,px(8),color,border);
    const bool hideFocus=(item.itemState&ODS_NOFOCUSRECT)!=0 ||
        (SendMessageW(GetAncestor(item.hwndItem,GA_ROOT),WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)!=0;
    if ((item.itemState&ODS_FOCUS) && !hideFocus) {
        auto inside=local.pad(-px(2));
        if (inside.valid()) {
            Graphics graphics(dc);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            Pen rim(uiColor(primary ? theme.onAccent : theme.focus));
            roundFill(graphics,inside,static_cast<float>(px(6)),uiColor(color),&rim);
        }
    }
    auto previous=SelectObject(dc,font);
    text(dc,local.pad(-px(5)),label,labelColor,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
    SelectObject(dc,previous);
    BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
}
}
