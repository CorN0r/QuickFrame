#include "theme.hpp"

#include <commctrl.h>
#include <oleacc.h>

namespace qf {
namespace {
struct Row {
    MSAAMENUINFO accessible{};
    std::wstring title;
    std::wstring_view label,shortcut;
    bool separator{};
    bool radio{};
    int width{},shortcutWidth{};
};

struct MenuPaint {
    MenuPaint(HWND,Pt position,bool light)
        : theme(uiTheme(light)),dpi(std::max(96u,dpiAt(position))),
          maxWidth(std::clamp(monitorAt(position,true).w-px(20),px(80),px(382))),
          font(uiFont(uiBodySize,FW_NORMAL,dpi)),brush(CreateSolidBrush(theme.surface)) {}
    ~MenuPaint() {
        if (font) DeleteObject(font);
        if (brush) DeleteObject(brush);
    }

    int px(int value) const { return MulDiv(value,dpi,96); }
    static int widthOf(HDC dc,std::wstring_view text) {
        SIZE size{};
        GetTextExtentPoint32W(dc,text.data(),static_cast<int>(text.size()),&size);
        return size.cx;
    }
    void prepare(HMENU menu,HDC dc) {
        MENUINFO style{sizeof(style)};
        style.fMask=MIM_STYLE|MIM_BACKGROUND;
        GetMenuInfo(menu,&style);
        style.dwStyle|=MNS_NOCHECK;
        style.hbrBack=brush;
        SetMenuInfo(menu,&style);
        for (int i=0,count=GetMenuItemCount(menu);i<count;++i) {
            MENUITEMINFOW item{sizeof(item)};
            item.fMask=MIIM_STRING|MIIM_FTYPE|MIIM_SUBMENU;
            if (!GetMenuItemInfoW(menu,i,TRUE,&item)) continue;
            auto& row=rows.emplace_back();
            row.separator=(item.fType&MFT_SEPARATOR)!=0;
            row.radio=(item.fType&MFT_RADIOCHECK)!=0;
            if (item.cch) {
                row.title.resize(item.cch+1);
                item.dwTypeData=row.title.data();
                item.cch=static_cast<UINT>(row.title.size());
                GetMenuItemInfoW(menu,i,TRUE,&item);
                row.title.resize(item.cch);
            }
            auto tab=row.title.find(L'\t');
            row.label=std::wstring_view(row.title).substr(0,tab);
            if (tab!=row.title.npos) row.shortcut=std::wstring_view(row.title).substr(tab+1);
            row.accessible={MSAA_MENU_SIG,static_cast<DWORD>(row.title.size()),row.title.data()};
            row.shortcutWidth=row.shortcut.empty() ? 0 : widthOf(dc,row.shortcut)+px(10);
            row.width=std::clamp(widthOf(dc,row.label)+px(42)+
                (row.shortcutWidth ? row.shortcutWidth+px(8) : 0),std::min(px(138),maxWidth),maxWidth);
            item.fMask=MIIM_FTYPE|MIIM_DATA;
            item.fType|=MFT_OWNERDRAW;
            item.dwItemData=reinterpret_cast<ULONG_PTR>(&row);
            SetMenuItemInfoW(menu,i,TRUE,&item);
            if (item.hSubMenu) prepare(item.hSubMenu,dc);
        }
    }

    void draw(const DRAWITEMSTRUCT& item,const Row& row) const {
        const auto b=rect(item.rcItem);
        auto dc=item.hDC;
        int saved=SaveDC(dc);
        IntersectClipRect(dc,b.x,b.y,b.right(),b.bottom());
        fillRect(dc,b,theme.surface);
        if (row.separator) {
            fillRect(dc,{b.x+px(10),center(b).y,b.w-px(20),px(1)},theme.edge);
        } else {
            const bool disabled=(item.itemState&(ODS_GRAYED|ODS_DISABLED))!=0;
            const bool hot=!disabled && (item.itemState&ODS_SELECTED)!=0;
            auto field=b.pad(-px(2));
            if (hot) roundFill(dc,field,px(6),theme.selected,theme.selected);
            auto y=center(b).y;
            if (item.itemState&ODS_CHECKED) {
                if (row.radio) {
                    roundFill(dc,{b.x+px(8),y-px(3),px(6),px(6)},px(3),theme.accent,theme.accent);
                } else {
                    SetDCPenColor(dc,theme.accent);
                    SelectObject(dc,GetStockObject(DC_PEN));
                    MoveToEx(dc,b.x+px(7),y,nullptr);
                    LineTo(dc,b.x+px(11),y+px(3));
                    LineTo(dc,b.x+px(16),y-px(3));
                }
            }
            SelectObject(dc,font);
            constexpr UINT flags=DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS;
            int right=b.right()-px(15);
            if (row.shortcutWidth) {
                auto width=std::min(row.shortcutWidth,b.w/2);
                int height=px(18);
                Box key{right-width,y-height/2,width,height};
                roundFill(dc,key,px(4),hot ? theme.surface : theme.background,hot ? theme.surface : theme.background);
                text(dc,{key.x+px(2),key.y,key.w-px(4),key.h},row.shortcut,
                    disabled ? theme.disabled : theme.muted,flags|DT_CENTER);
                right=key.x-px(8);
            }
            int x=b.x+px(22);
            text(dc,{x,b.y,std::max(0,right-x),b.h},row.label,disabled ? theme.disabled : theme.ink,flags);
        }
        RestoreDC(dc,saved);
    }

    const UiTheme& theme;
    UINT dpi;
    int maxWidth;
    HFONT font{};
    HBRUSH brush{};
    std::deque<Row> rows;
};

LRESULT CALLBACK menuProc(HWND owner,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    const auto& paint=*reinterpret_cast<const MenuPaint*>(data);
    if (message==WM_MEASUREITEM && lp) {
        auto& item=*reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if (item.CtlType==ODT_MENU && item.itemData) {
            auto& row=*reinterpret_cast<const Row*>(item.itemData);
            item.itemWidth=row.width;
            item.itemHeight=paint.px(row.separator ? 7 : 26);
            return TRUE;
        }
    }
    if (message==WM_DRAWITEM && lp) {
        const auto& item=*reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (item.CtlType==ODT_MENU && item.itemData) {
            paint.draw(item,*reinterpret_cast<const Row*>(item.itemData));
            return TRUE;
        }
    }
    return DefSubclassProc(owner,message,wp,lp);
}
}

int showUiMenu(HMENU menu,HWND owner,Pt position,bool light) {
    if (!menu) return 0;
    MenuPaint paint(owner,position,light);
    std::unique_ptr<std::remove_pointer_t<HMENU>,decltype(&DestroyMenu)> popup(menu,DestroyMenu);
    const auto track=[&] {
        return TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,position.x,position.y,0,owner,nullptr);
    };
    HIGHCONTRASTW contrast{sizeof(contrast)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0) && (contrast.dwFlags&HCF_HIGHCONTRASTON))
        return track();
    auto id=reinterpret_cast<UINT_PTR>(&paint);
    if (!paint.font || !paint.brush || !SetWindowSubclass(owner,menuProc,id,id)) return track();
    struct RemoveSubclass {
        HWND owner;
        UINT_PTR id;
        ~RemoveSubclass() { RemoveWindowSubclass(owner,menuProc,id); }
    } remove{owner,id};
    if (auto dc=GetDC(owner)) {
        auto old=SelectObject(dc,paint.font);
        paint.prepare(menu,dc);
        SelectObject(dc,old);
        ReleaseDC(owner,dc);
    }
    return track();
}
}
