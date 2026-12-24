#include "app.hpp"
#include "QuickFrameVersion.h"
#include "dialog.hpp"
#include "theme.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <windowsx.h>

using namespace Gdiplus;

namespace qf {
namespace {
constexpr wchar_t windowClass[]=L"QuickFrame.Preferences";
constexpr wchar_t pageClass[]=L"QuickFrame.Preferences.Page";
constexpr const wchar_t* titles[]={L"常规",L"截图",L"贴图",L"快捷键",L"高级"};
constexpr int navId=200,paletteId=300,addColorId=314,resetId=320,searchId=321,closeId=322;
constexpr int appearCardBase=330,iconCardBase=340,searchHitBase=360;
constexpr int footerHeight=52,headerHeight=48;
constexpr int rowHeight=36,fieldHeight=26,pageInset=16;
constexpr int scrollbarGutter=16,scrollbarWidth=6,scrollbarInset=6;
constexpr UINT left=DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS;

struct ThemeRef {
    const UiTheme* current{};
    bool light{true};
};

std::wstring valueOf(HWND control) {
    int length=GetWindowTextLengthW(control);
    std::wstring value(static_cast<size_t>(length)+1,L'\0');
    value.resize(GetWindowTextW(control,value.data(),length+1));
    return value;
}
std::wstring comboValue(HWND control,WPARAM index) {
    auto length=SendMessageW(control,CB_GETLBTEXTLEN,index,0);
    if (length<0) return {};
    std::wstring result(static_cast<size_t>(length)+1,L'\0');
    SendMessageW(control,CB_GETLBTEXT,index,reinterpret_cast<LPARAM>(result.data()));
    result.resize(static_cast<size_t>(length));
    return result;
}
std::optional<fs::path> browsePath(HWND owner,const fs::path& current,bool folder) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) return {};
    FILEOPENDIALOGOPTIONS flags{};
    if (FAILED(dialog->GetOptions(&flags)) ||
        FAILED(dialog->SetOptions(flags|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|(folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST)))) return {};
    dialog->SetTitle(folder ? L"选择快速保存目录" : L"选择可执行文件");
    if (!folder) {
        const COMDLG_FILTERSPEC filters[]={{L"可执行文件",L"*.exe"},{L"所有文件",L"*.*"}};
        dialog->SetFileTypes(static_cast<UINT>(std::size(filters)),filters);
    }
    auto initial=folder ? current : current.parent_path();
    ComPtr<IShellItem> item;
    if (!initial.empty() && SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(),nullptr,IID_PPV_ARGS(&item))))
        dialog->SetFolder(item.Get());
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item))) return {};
    PWSTR path{};
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))) return {};
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> memory(path,CoTaskMemFree);
    return fs::path(path);
}

void drawNavIcon(Graphics& g,int index,Box box,Color color) {
    auto state=g.Save();
    g.TranslateTransform(static_cast<float>(box.x),static_cast<float>(box.y));
    g.ScaleTransform(box.w/20.f,box.h/20.f);
    Pen pen(color,1.65f);
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    SolidBrush dot(color);
    switch (index) {
    case 0: // General gear
        g.DrawEllipse(&pen,6.8f,6.8f,6.4f,6.4f);
        g.DrawLine(&pen,10.f,2.6f,10.f,4.7f);
        g.DrawLine(&pen,10.f,15.3f,10.f,17.4f);
        g.DrawLine(&pen,2.6f,10.f,4.7f,10.f);
        g.DrawLine(&pen,15.3f,10.f,17.4f,10.f);
        g.DrawLine(&pen,4.8f,4.8f,6.3f,6.3f);
        g.DrawLine(&pen,13.7f,13.7f,15.2f,15.2f);
        g.DrawLine(&pen,15.2f,4.8f,13.7f,6.3f);
        g.DrawLine(&pen,6.3f,13.7f,4.8f,15.2f);
        break;
    case 1: { // Capture reticle
        const PointF tl[]={{3.2f,7.2f},{3.2f,3.6f},{6.8f,3.6f}};
        const PointF tr[]={{13.2f,3.6f},{16.8f,3.6f},{16.8f,7.2f}};
        const PointF bl[]={{3.2f,12.8f},{3.2f,16.4f},{6.8f,16.4f}};
        const PointF br[]={{13.2f,16.4f},{16.8f,16.4f},{16.8f,12.8f}};
        g.DrawLines(&pen,tl,3);
        g.DrawLines(&pen,tr,3);
        g.DrawLines(&pen,bl,3);
        g.DrawLines(&pen,br,3);
        g.DrawEllipse(&pen,7.3f,7.3f,5.4f,5.4f);
        break;
    }
    case 2: { // Pin
        const PointF head[]={{7.f,3.8f},{13.f,3.8f},{12.6f,8.2f},{15.2f,11.6f},{4.8f,11.6f},{7.4f,8.2f},{7.f,3.8f}};
        g.DrawLines(&pen,head,7);
        g.DrawLine(&pen,10.f,11.6f,10.f,17.2f);
        break;
    }
    case 3: // Keyboard
        g.DrawRectangle(&pen,2.6f,5.2f,14.8f,9.6f);
        g.DrawLine(&pen,5.5f,8.4f,6.8f,8.4f);
        g.DrawLine(&pen,9.2f,8.4f,10.8f,8.4f);
        g.DrawLine(&pen,13.2f,8.4f,14.5f,8.4f);
        g.DrawLine(&pen,6.6f,11.9f,13.4f,11.9f);
        break;
    case 4: // Sliders
        g.DrawLine(&pen,3.5f,5.8f,16.5f,5.8f);
        g.DrawLine(&pen,3.5f,10.f,16.5f,10.f);
        g.DrawLine(&pen,3.5f,14.2f,16.5f,14.2f);
        g.FillEllipse(&dot,5.8f,4.1f,3.4f,3.4f);
        g.FillEllipse(&dot,11.2f,8.3f,3.4f,3.4f);
        g.FillEllipse(&dot,7.4f,12.5f,3.4f,3.4f);
        break;
    }
    g.Restore(state);
}

void drawRoundedOutline(Graphics& g,Box b,float radius,const Pen& pen) {
    if (!b.valid()) return;
    const float x=static_cast<float>(b.x),y=static_cast<float>(b.y);
    const float w=b.w-1.f,h=b.h-1.f,d=std::min({radius*2.f,w,h});
    if (d<1.f) { g.DrawRectangle(&pen,x,y,w,h); return; }
    GraphicsPath path;
    path.AddArc(x,y,d,d,180,90);
    path.AddArc(x+w-d,y,d,d,270,90);
    path.AddArc(x+w-d,y+h-d,d,d,0,90);
    path.AddArc(x,y+h-d,d,d,90,90);
    path.CloseFigure();
    g.DrawPath(&pen,&path);
}

LRESULT CALLBACK switchProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    if (msg==WM_NCDESTROY) { RemovePropW(hwnd,L"qf.hot"); RemoveWindowSubclass(hwnd,switchProc,id); }
    if (msg==WM_MOUSEMOVE) {
        if (!GetPropW(hwnd,L"qf.hot")) {
            SetPropW(hwnd,L"qf.hot",reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&tracking);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
    } else if (msg==WM_MOUSELEAVE) {
        if (GetPropW(hwnd,L"qf.hot")) {
            RemovePropW(hwnd,L"qf.hot");
            InvalidateRect(hwnd,nullptr,FALSE);
        }
    } else if (msg==WM_ENABLE || msg==WM_SETFOCUS || msg==WM_KILLFOCUS) {
        InvalidateRect(hwnd,nullptr,FALSE);
    }
    if (msg==WM_ERASEBKGND) return 1;
    if (msg!=WM_PAINT && msg!=WM_PRINTCLIENT) return DefSubclassProc(hwnd,msg,wp,lp);
    PAINTSTRUCT state{};
    HDC target=msg==WM_PAINT ? BeginPaint(hwnd,&state) : reinterpret_cast<HDC>(wp);
    RECT rect{};
    GetClientRect(hwnd,&rect);
    Box bounds{0,0,rect.right,rect.bottom};
    if (bounds.valid()) {
        Image back(bounds.w,bounds.h);
        HDC dc=back.dc();
        auto px=[hwnd](int n) { return dpiScale(hwnd,n); };
        const auto& ref=*reinterpret_cast<const ThemeRef*>(data);
        const auto& theme=*ref.current;
        fillRect(dc,bounds,theme.surface);
        const bool on=SendMessageW(hwnd,BM_GETCHECK,0,0)==BST_CHECKED;
        const auto at=cursor();
        const bool hot=WindowFromPoint({at.x,at.y})==hwnd;
        Box track{(bounds.w-px(36))/2,(bounds.h-px(20))/2,px(36),px(20)};
        const COLORREF offTrack=ref.light ? (hot ? RGB(170,180,198) : RGB(196,204,218))
                                          : (hot ? RGB(84,94,116) : RGB(66,74,92));
        auto trackColor=on ? (hot ? theme.accentHover : theme.accent) : offTrack;
        roundFill(dc,track,px(10),trackColor,trackColor);
        int size=px(14),inset=(track.h-size)/2;
        Box thumb{on ? track.right()-size-inset : track.x+inset,track.y+inset,size,size};
        COLORREF thumbFill=on ? theme.onAccent : (ref.light ? RGB(255,255,255) : RGB(224,230,240));
        roundFill(dc,thumb,px(7),thumbFill,thumbFill);
        if (GetFocus()==hwnd && !(SendMessageW(GetAncestor(hwnd,GA_ROOT),WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)) {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            Pen rim(uiColor(theme.focus),std::max(1.2f,px(1)*1.2f));
            drawRoundedOutline(g,track.pad(px(2)),static_cast<float>(px(12)),rim);
        }
        BitBlt(target,0,0,bounds.w,bounds.h,dc,0,0,SRCCOPY);
    }
    if (msg==WM_PAINT) EndPaint(hwnd,&state);
    return 0;
}

LRESULT CALLBACK comboProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    if (msg==WM_NCDESTROY) { RemovePropW(hwnd,L"qf.hot"); RemoveWindowSubclass(hwnd,comboProc,id); }
    if (msg==WM_MOUSEMOVE) {
        if (!GetPropW(hwnd,L"qf.hot")) {
            SetPropW(hwnd,L"qf.hot",reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&tracking);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
    } else if (msg==WM_MOUSELEAVE) {
        if (GetPropW(hwnd,L"qf.hot")) {
            RemovePropW(hwnd,L"qf.hot");
            InvalidateRect(hwnd,nullptr,FALSE);
        }
    }
    if (msg==WM_ERASEBKGND) return 1;
    if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS || msg==CB_SETCURSEL) {
        auto result=DefSubclassProc(hwnd,msg,wp,lp);
        InvalidateRect(hwnd,nullptr,FALSE);
        return result;
    }
    if (msg!=WM_PAINT && msg!=WM_PRINTCLIENT) return DefSubclassProc(hwnd,msg,wp,lp);
    PAINTSTRUCT state{};
    HDC target=msg==WM_PAINT ? BeginPaint(hwnd,&state) : reinterpret_cast<HDC>(wp);
    RECT native{};
    GetClientRect(hwnd,&native);
    auto b=rect(native);
    if (b.valid()) {
        Image back(b.w,b.h);
        HDC dc=back.dc();
        const auto& theme=*reinterpret_cast<const ThemeRef*>(data)->current;
        auto px=[hwnd](int n) { return dpiScale(hwnd,n); };
        const auto at=cursor();
        const bool hot=WindowFromPoint({at.x,at.y})==hwnd;
        fillRect(dc,b,theme.surface);
        roundFill(dc,b,px(8),hot ? theme.hover : theme.field,GetFocus()==hwnd ? theme.focus : theme.edge);
        auto old=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(hwnd,WM_GETFONT,0,0)));
        auto value=comboValue(hwnd,SendMessageW(hwnd,CB_GETCURSEL,0,0));
        text(dc,{px(10),0,b.w-px(36),b.h},value,theme.ink,left);
        SelectObject(dc,old);
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        Pen pen(uiColor(theme.muted),std::max(1.2f,px(1)*1.3f));
        pen.SetLineJoin(LineJoinRound);
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        const float cx=static_cast<float>(b.right()-px(15)),cy=static_cast<float>(center(b).y);
        const float dx=static_cast<float>(px(4)),dy=static_cast<float>(px(2));
        const PointF chevron[]={{cx-dx,cy-dy},{cx,cy+dy},{cx+dx,cy-dy}};
        g.DrawLines(&pen,chevron,3);
        BitBlt(target,0,0,b.w,b.h,dc,0,0,SRCCOPY);
    }
    if (msg==WM_PAINT) EndPaint(hwnd,&state);
    return 0;
}

LRESULT CALLBACK fieldFocusProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS) InvalidateRect(GetParent(hwnd),nullptr,FALSE);
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,fieldFocusProc,id);
    return DefSubclassProc(hwnd,msg,wp,lp);
}

std::wstring shortcutText(WPARAM key) {
    std::wstring name;
    if (key>=VK_F1 && key<=VK_F24) name=L"F"+std::to_wstring(key-VK_F1+1);
    else if ((key>='A' && key<='Z') || (key>='0' && key<='9')) name=static_cast<wchar_t>(key);
    else switch (key) {
    case VK_RETURN: name=L"Enter"; break;
    case VK_SPACE: name=L"Space"; break;
    case VK_INSERT: name=L"Insert"; break;
    case VK_DELETE: name=L"Delete"; break;
    case VK_BACK: name=L"Backspace"; break;
    case VK_TAB: name=L"Tab"; break;
    case VK_SNAPSHOT: name=L"PrintScreen"; break;
    case VK_OEM_COMMA: name=L","; break;
    case VK_OEM_PERIOD: name=L"."; break;
    }
    if (name.empty()) return {};
    std::wstring binding;
    if (down(VK_CONTROL)) binding+=L"Ctrl+";
    if (down(VK_SHIFT)) binding+=L"Shift+";
    if (down(VK_MENU)) binding+=L"Alt+";
    if (down(VK_LWIN) || down(VK_RWIN)) binding+=L"Win+";
    return binding+name;
}
LRESULT CALLBACK shortcutProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,shortcutProc,id);
    if (msg==WM_GETDLGCODE) {
        if (lp && wp!=VK_ESCAPE && (wp!=VK_TAB || down(VK_CONTROL) || down(VK_MENU) || down(VK_LWIN) || down(VK_RWIN)))
            return DLGC_WANTMESSAGE;
        return 0;
    }
    if (msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN || (msg==WM_KEYUP && wp==VK_SNAPSHOT)) {
        if (auto binding=shortcutText(wp);!binding.empty()) SetWindowTextW(hwnd,binding.c_str());
        return 0;
    }
    if (msg==WM_CHAR || msg==WM_SYSCHAR) return 0;
    return DefSubclassProc(hwnd,msg,wp,lp);
}

struct TrayChoice { const wchar_t* label; const wchar_t* command; };
constexpr TrayChoice trayActions[]={
    {L"打开截图",L"snip"},{L"贴出剪贴板或恢复贴图",L"paste"},{L"截图记录",L"history"},
    {L"复制上一次截图区域",L"snip --last -o clipboard"},{L"延时截图",L"snip --delay 3"},
    {L"切换贴图显示",L"toggle-images"},{L"新贴图",L"paste --new"},{L"打开设置",L"settings"},{L"打开托盘菜单",L""}
};
struct NamedKey { const wchar_t* command; const wchar_t* label; };
constexpr NamedKey globalKeys[]={
    {L"snip",L"打开截图"},{L"paste",L"贴出或恢复贴图"},{L"toggle-images",L"切换贴图显示"},
    {L"toggle-click-through",L"切换贴图穿透"},{L"snip --last -o clipboard",L"复制上一次截图区域"},
    {L"snip --delay 3",L"延时截图"}
};
constexpr NamedKey captureKeys[]={
    {L"copy",L"复制截图"},{L"pin",L"贴到屏幕"},{L"save",L"另存为"},{L"quick",L"快速保存"},
    {L"undo",L"撤销"},{L"redo",L"重做"},{L"refresh",L"重新获取屏幕"},
    {L"ocr",L"提取文字"},{L"print",L"打印"},{L"history-prev",L"上一条截图"},{L"history-next",L"下一条截图"}
};
struct SearchEntry {
    int page;
    const wchar_t* title;
    const wchar_t* keywords;
};
constexpr SearchEntry searchIndex[]={
    {0,L"随 Windows 启动",L"开机 自启 启动 startup windows"},
    {0,L"界面外观（瓷白 / 跟随系统 / 石墨深色）",L"外观 主题 深色 浅色 瓷白 石墨 theme dark light"},
    {0,L"托盘图标（琥珀图钉 / 简笔图钉）",L"托盘 图标 图钉 icon tray"},
    {0,L"托盘单击 / 双击 / 中键动作",L"托盘 点击 单击 双击 中键 tray"},
    {1,L"快速保存位置与自动保存",L"保存 目录 路径 快存 自动保存 quick folder"},
    {1,L"GIF 录制帧率（10 / 15 FPS）",L"gif 录制 帧率 fps 动图"},
    {1,L"截图历史条数与 JPEG 质量",L"历史 条数 jpeg 质量 压缩 quality history"},
    {1,L"放大镜、取色格式与延时截图",L"放大镜 取色 颜色 hex rgb 延时 magnifier delay"},
    {1,L"输出样式（圆角 / 描边 / 阴影）",L"圆角 描边 阴影 导出 样式 radius border shadow"},
    {2,L"重启恢复贴图与透明背景样式",L"贴图 恢复 透明 棋盘 平滑缩放 pin alpha"},
    {2,L"文字贴图字号与底色",L"文字 贴图 字号 字体 底色 text card"},
    {3,L"全局快捷键与截图内快捷键",L"快捷键 热键 f1 f3 ctrl 撤销 重做 shortcut hotkey"},
    {4,L"Win 键拖动截图、屏幕热角与屏蔽程序",L"手势 热角 屏蔽 游戏 忽略 gesture corner ignore"},
    {4,L"OCR 语言、RapidOCR 与外部编辑器",L"ocr 文字识别 rapidocr paddleocr tesseract 外部 编辑器 链接 抓图"},
    {4,L"标注色板与本机数据文件夹",L"色板 颜色 调色板 数据 文件夹 palette data"}
};

class Preferences {
    enum class Font { Body, Heading, Title, Caption };
    struct Control { HWND handle; Box bounds; Font font; int dropdown{}; Box field{}; bool hotkey{}; bool globalKey{}; };
    struct SectionHeading { std::wstring title; Box bounds; };
    struct Page {
        Preferences* dialog{};
        HWND window{};
        int next=2,scroll{},thumbOffset{};
        std::vector<Box> cards;
        std::vector<SectionHeading> headings;
        std::vector<int> dividers;
        std::vector<Control> controls;
    };
    struct Scrollbar { Box track{},thumb{}; };
    using Read=std::function<bool(Options&)>;
public:
    Preferences(HWND owner,const fs::path& data,const Options& options,const std::function<bool(Options)>& apply)
        : owner_(owner),data_(data),draft_(options),apply_(apply),light_(options.lightUi()),
          themeRef_{&uiTheme(light_),light_} {}
    ~Preferences();
    bool run();
private:
    static LRESULT CALLBACK windowProc(HWND,UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK pageProc(HWND,UINT,WPARAM,LPARAM);
    const UiTheme& theme() const { return *themeRef_.current; }
    HWND add(HWND parent,std::vector<Control>& controls,const wchar_t* cls,const wchar_t* title,
        DWORD style,Box bounds,int id=0,Font font=Font::Body,DWORD ex=0,int dropdown=0);
    void rebuildBrushes();
    void applyLiveTheme();
    void layout();
    void fonts();
    void arrange(Page& page);
    void showPage(int index);
    void buildPage(Page& page,int index);
    void paintWindow(HDC dc);
    void paintPage(Page& page,HDC dc);
    void drawButton(const DRAWITEMSTRUCT& button);
    void drawAppearanceCard(const DRAWITEMSTRUCT& item,int choice);
    void drawIconCard(const DRAWITEMSTRUCT& item,bool outline);
    void section(Page& page,const wchar_t* title);
    Box row(Page& page,int height=rowHeight,bool divider=true);
    void label(Page& page,const wchar_t* name,Box box,Font font=Font::Body);
    HWND edit(Page& page,const std::wstring& value,Box bounds,DWORD style=0);
    HWND combo(Page& page,Box bounds,std::span<const wchar_t* const> items,int index);
    void toggle(Page& page,const wchar_t* name,bool Options::* field);
    void number(Page& page,const wchar_t* name,int Options::* field,int min,int max,const wchar_t* unit);
    template<typename Value>
    void choice(Page& page,const wchar_t* name,Value Options::* field,std::span<const wchar_t* const> items);
    void trayAction(Page& page,const wchar_t* name,std::wstring Options::* field);
    HWND textField(Page& page,const wchar_t* name,const std::wstring& value,bool browse=false,bool folder=false);
    void stringField(Page& page,const wchar_t* name,std::wstring Options::* field,bool browse=false);
    void hotkeys(Page& page,const wchar_t* title,std::map<std::wstring,std::wstring> Options::* field,
        std::span<const NamedKey> names,bool isGlobal);
    void palette(Page& page);
    void refreshPalette();
    void editColor(int index);
    void colorMenu(HWND button,Pt where);
    void updateSearch();
    void clearSearch();
    void resetDefaults();
    bool hasShortcutConflict(HWND field) const;
    std::wstring shortcutConflictMessage() const;
    void save();
    bool invalid(HWND input,std::wstring message);
    Scrollbar scrollbar(const Page& page) const;
    void scroll(Page& page,int next);
    void revealFocus();
    int px(int n) const { return MulDiv(n,dpi_,96); }
    Box pixels(Box b) const { return {px(b.x),px(b.y),px(b.right())-px(b.x),px(b.bottom())-px(b.y)}; }
    int pageWidth() const { return width_-railWidth_-2*pageInset; }
    int pageHeight() const { return height_-headerHeight-footerHeight; }
    HFONT font(Font role) const { return fonts_[static_cast<size_t>(role)]; }

    HWND owner_,window_{},searchBox_{};
    Box searchField_{};
    fs::path data_;
    Options draft_;
    const std::function<bool(Options)>& apply_;
    bool light_;
    ThemeRef themeRef_;
    HBRUSH railBrush_{},surfaceBrush_{},fieldBrush_{},backgroundBrush_{},errorBrush_{};
    std::array<Page,std::size(titles)> pages_{};
    std::vector<Control> controls_;
    std::vector<HWND> searchButtons_;
    std::vector<int> searchTargets_;
    std::vector<Read> readers_;
    std::map<int,std::function<void()>> actions_;
    std::array<HFONT,4> fonts_{};
    int width_{},height_{},railWidth_{},dpi_=96,active_{},nextId_=1000;
    bool saved_{},closed_{},searching_{};
    std::wstring error_,searchQuery_;
};

Preferences::~Preferences() {
    if (window_) DestroyWindow(window_);
    for (auto font:fonts_) if (font) DeleteObject(font);
    if (railBrush_) DeleteObject(railBrush_);
    if (surfaceBrush_) DeleteObject(surfaceBrush_);
    if (fieldBrush_) DeleteObject(fieldBrush_);
    if (backgroundBrush_) DeleteObject(backgroundBrush_);
    if (errorBrush_) DeleteObject(errorBrush_);
}

void Preferences::rebuildBrushes() {
    if (railBrush_) DeleteObject(railBrush_);
    if (surfaceBrush_) DeleteObject(surfaceBrush_);
    if (fieldBrush_) DeleteObject(fieldBrush_);
    if (backgroundBrush_) DeleteObject(backgroundBrush_);
    if (errorBrush_) DeleteObject(errorBrush_);
    railBrush_=CreateSolidBrush(theme().rail);
    surfaceBrush_=CreateSolidBrush(theme().surface);
    fieldBrush_=CreateSolidBrush(theme().field);
    backgroundBrush_=CreateSolidBrush(theme().background);
    errorBrush_=CreateSolidBrush(theme().errorBg);
}

void Preferences::applyLiveTheme() {
    light_=draft_.lightUi();
    themeRef_={&uiTheme(light_),light_};
    applyWindowTheme(window_,light_);
    rebuildBrushes();
    RedrawWindow(window_,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN|RDW_FRAME);
}

bool Preferences::run() {
    auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.lpfnWndProc=windowProc;
    wc.lpszClassName=windowClass;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    wc.lpfnWndProc=pageProc;
    wc.lpszClassName=pageClass;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    auto work=monitorAt(cursor(),true);
    constexpr DWORD style=WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN;
    constexpr DWORD ex=WS_EX_CONTROLPARENT;
    // Borderless integrated caption (WM_NCCALCSIZE=0) lets the left rail flow seamlessly
    // to the top-left Win11 rounded corner while keeping native title, shadow, and drag.
    window_=CreateWindowExW(ex,windowClass,L"设置",style,work.x+8,work.y+8,8,8,
        owner_,nullptr,instance,this);
    if (!window_) return false;
    applyWindowTheme(window_,light_);
    rebuildBrushes();
    dpi_=static_cast<int>(GetDpiForWindow(window_));
    if (!dpi_) dpi_=96;
    width_=std::clamp(MulDiv(work.w,96,dpi_)-26,420,700);
    height_=std::clamp(MulDiv(work.h,96,dpi_)-52,320,468);
    railWidth_=width_>=580 ? 156 : 122;
    Box bounds{0,0,px(width_),px(height_)};
    SetWindowPos(window_,nullptr,work.x+(work.w-bounds.w)/2,work.y+(work.h-bounds.h)/2,bounds.w,bounds.h,
        SWP_NOZORDER|SWP_FRAMECHANGED);
    fonts();
    // Sidebar search box directly below the brand lockup
    searchField_={12,56,railWidth_-24,26};
    Box searchInside{searchField_.x+8,searchField_.y+5,searchField_.w-16,searchField_.h-10};
    searchBox_=add(window_,controls_,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,searchInside,searchId);
    SendMessageW(searchBox_,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"搜索设置…"));
    SetWindowSubclass(searchBox_,fieldFocusProc,1,0);

    for (int index=0;index<static_cast<int>(std::size(titles));++index) {
        add(window_,controls_,L"BUTTON",titles[index],WS_TABSTOP|BS_OWNERDRAW,
            {10,94+index*36,railWidth_-20,32},navId+index,Font::Heading);
    }
    add(window_,controls_,L"BUTTON",L"关闭",BS_OWNERDRAW,{width_-40,10,28,28},closeId);
    add(window_,controls_,L"BUTTON",L"恢复默认",WS_TABSTOP|BS_PUSHBUTTON,{railWidth_+pageInset,height_-41,82,30},resetId);
    add(window_,controls_,L"BUTTON",L"取消",WS_TABSTOP|BS_PUSHBUTTON,{width_-188,height_-41,72,30},IDCANCEL);
    add(window_,controls_,L"BUTTON",L"保存设置",WS_TABSTOP|BS_OWNERDRAW,
        {width_-108,height_-41,92,30},IDOK,Font::Heading);
    showPage(0);
    layout();
    // Suppress keyboard focus ring until the user actually navigates by keyboard.
    SendMessageW(window_,WM_CHANGEUISTATE,MAKEWPARAM(UIS_SET,UISF_HIDEFOCUS),0);
    auto wasEnabled=IsWindowEnabled(owner_);
    if (wasEnabled) EnableWindow(owner_,FALSE);

    const BOOL disableTransitions=TRUE;
    DwmSetWindowAttribute(window_,DWMWA_TRANSITIONS_FORCEDISABLED,&disableTransitions,sizeof(disableTransitions));
    BOOL cloak=TRUE;
    const bool cloaked=SUCCEEDED(DwmSetWindowAttribute(window_,DWMWA_CLOAK,&cloak,sizeof(cloak)));
    ShowWindow(window_,SW_SHOW);
    RedrawWindow(window_,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN|RDW_FRAME);
    if (cloaked) {
        GdiFlush();
        DwmFlush();
        cloak=FALSE;
        DwmSetWindowAttribute(window_,DWMWA_CLOAK,&cloak,sizeof(cloak));
    }
    SetForegroundWindow(window_);
    SetFocus(GetDlgItem(window_,navId));
    MSG message{};
    int received=1;
    while (!closed_ && (received=GetMessageW(&message,nullptr,0,0))>0) {
        auto& page=pages_[active_];
        if (message.message==WM_LBUTTONDOWN)
            SendMessageW(window_,WM_CHANGEUISTATE,MAKEWPARAM(UIS_SET,UISF_HIDEFOCUS),0);
        else if (message.message==WM_KEYDOWN && (message.wParam==VK_TAB || (message.wParam>=VK_LEFT && message.wParam<=VK_DOWN)))
            SendMessageW(window_,WM_CHANGEUISTATE,MAKEWPARAM(UIS_CLEAR,UISF_HIDEFOCUS),0);
        if (message.message==WM_MOUSEWHEEL && !searching_ &&
            (message.hwnd==page.window || IsChild(page.window,message.hwnd))) {
            SendMessageW(page.window,WM_MOUSEWHEEL,message.wParam,message.lParam);
        } else if (IsDialogMessageW(window_,&message)) revealFocus();
        else {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (wasEnabled && IsWindow(owner_)) EnableWindow(owner_,TRUE);
    if (!received) PostQuitMessage(static_cast<int>(message.wParam));
    return saved_;
}

HWND Preferences::add(HWND parent,std::vector<Control>& controls,const wchar_t* cls,const wchar_t* title,
    DWORD style,Box bounds,int id,Font role,DWORD ex,int dropdown) {
    auto b=pixels(bounds);
    const bool button=std::wstring_view(cls)==L"BUTTON";
    if (button && (style&BS_TYPEMASK)==BS_PUSHBUTTON) style|=BS_OWNERDRAW;
    auto handle=CreateWindowExW(ex,cls,title,WS_CHILD|WS_VISIBLE|style,b.x,b.y,b.w,dropdown ? px(dropdown) : b.h,parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    if (!handle) throw std::runtime_error("Could not create the settings control");
    controls.push_back({handle,bounds,role,dropdown});
    SendMessageW(handle,WM_SETFONT,reinterpret_cast<WPARAM>(font(role)),FALSE);
    if (button && (style&BS_TYPEMASK)==BS_OWNERDRAW) trackButtonHover(handle);
    return handle;
}

void Preferences::fonts() {
    auto previous=fonts_;
    fonts_={uiFont(uiBodySize,FW_NORMAL,dpi_),uiFont(uiHeadingSize,FW_SEMIBOLD,dpi_),
        uiFont(uiTitleSize,FW_SEMIBOLD,dpi_),uiFont(11,FW_NORMAL,dpi_)};
    for (auto& c:controls_) SendMessageW(c.handle,WM_SETFONT,reinterpret_cast<WPARAM>(font(c.font)),FALSE);
    for (auto& page:pages_) for (auto& c:page.controls) {
        SendMessageW(c.handle,WM_SETFONT,reinterpret_cast<WPARAM>(font(c.font)),FALSE);
        if (c.dropdown) SendMessageW(c.handle,CB_SETITEMHEIGHT,0,px(24));
        if (c.field.valid()) SendMessageW(c.handle,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(px(3),px(3)));
    }
    for (auto btn:searchButtons_) SendMessageW(btn,WM_SETFONT,reinterpret_cast<WPARAM>(font(Font::Body)),FALSE);
    for (auto font:previous) if (font) DeleteObject(font);
}

void Preferences::layout() {
    for (auto c:controls_) {
        auto b=pixels(c.bounds);
        SetWindowPos(c.handle,nullptr,b.x,b.y,b.w,b.h,SWP_NOZORDER|SWP_NOACTIVATE);
    }
    for (auto& page:pages_) if (page.window) {
        auto b=pixels({railWidth_+pageInset,headerHeight,pageWidth()+scrollbarGutter,pageHeight()});
        SetWindowPos(page.window,nullptr,b.x,b.y,b.w,b.h,SWP_NOZORDER|SWP_NOACTIVATE);
        arrange(page);
    }
    for (size_t i=0;i<searchButtons_.size();++i) {
        auto b=pixels({railWidth_+pageInset,headerHeight+6+static_cast<int>(i)*36,pageWidth(),32});
        SetWindowPos(searchButtons_[i],nullptr,b.x,b.y,b.w,b.h,SWP_NOZORDER|SWP_NOACTIVATE);
    }
    InvalidateRect(window_,nullptr,FALSE);
}

void Preferences::arrange(Page& page) {
    for (auto c:page.controls) {
        auto bounds=pixels(c.bounds.moved({0,-page.scroll}));
        SetWindowPos(c.handle,nullptr,bounds.x,bounds.y,bounds.w,c.dropdown ? px(c.dropdown) : bounds.h,
            SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW);
    }
    RedrawWindow(page.window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

void Preferences::showPage(int index) {
    if (searching_) clearSearch();
    if (auto previous=pages_[active_].window) {
        if (GetCapture()==previous) ReleaseCapture();
        ShowWindow(previous,SW_HIDE);
    }
    active_=index;
    auto& page=pages_[index];
    if (!page.window) {
        page.dialog=this;
        page.window=CreateWindowExW(WS_EX_CONTROLPARENT,pageClass,L"",
            WS_CHILD|WS_CLIPCHILDREN,0,0,0,0,window_,nullptr,GetModuleHandleW(nullptr),&page);
        if (!page.window) throw std::runtime_error("Could not create the settings page");
        buildPage(page,index);
    }
    layout();
    ShowWindow(page.window,SW_SHOW);
    for (int n=0;n<static_cast<int>(std::size(titles));++n)
        InvalidateRect(GetDlgItem(window_,navId+n),nullptr,FALSE);
}

Preferences::Scrollbar Preferences::scrollbar(const Page& page) const {
    const int range=page.next-pageHeight();
    if (range<=0) return {};
    const auto track=pixels({pageWidth()+(scrollbarGutter-scrollbarWidth)/2,scrollbarInset,
        scrollbarWidth,pageHeight()-2*scrollbarInset});
    const int height=std::max(px(20),MulDiv(track.h,pageHeight(),page.next));
    const int top=track.y+MulDiv(track.h-height,page.scroll,range);
    return {track,{track.x,top,track.w,height}};
}

void Preferences::scroll(Page& page,int next) {
    int offset=std::clamp(next,0,std::max(0,page.next-pageHeight()));
    if (offset==page.scroll) return;
    page.scroll=offset;
    arrange(page);
}

void Preferences::revealFocus() {
    if (searching_) return;
    auto& page=pages_[active_];
    auto focus=GetFocus();
    auto item=std::find_if(page.controls.begin(),page.controls.end(),[focus](const Control& c) { return c.handle==focus; });
    if (item==page.controls.end()) return;
    if (item->bounds.y<page.scroll) scroll(page,item->bounds.y-8);
    else if (item->bounds.bottom()>page.scroll+pageHeight()) scroll(page,item->bounds.bottom()-pageHeight()+8);
}

    // External section header above each card (macOS / Linear grouped list hierarchy)
void Preferences::section(Page& page,const wchar_t* title) {
    page.next+=page.cards.empty() ? 4 : 16;
    page.headings.push_back({title,{4,page.next,pageWidth()-8,18}});
    page.next+=22;
    page.cards.push_back({0,page.next,pageWidth(),8});
    page.next+=4;
}

Box Preferences::row(Page& page,int height,bool divider) {
    auto& card=page.cards.back();
    if (divider && page.next>card.y+6) page.dividers.push_back(page.next);
    Box b{pageInset,page.next+2,pageWidth()-2*pageInset,height-3};
    page.next+=height;
    card.h=page.next-card.y+4;
    return b;
}

void Preferences::label(Page& page,const wchar_t* name,Box box,Font role) {
    add(page.window,page.controls,L"STATIC",name,SS_CENTERIMAGE|SS_NOPREFIX|SS_ENDELLIPSIS,box,0,role);
}

HWND Preferences::edit(Page& page,const std::wstring& value,Box bounds,DWORD style) {
    auto inside=Box{bounds.x+6,bounds.y+4,bounds.w-12,bounds.h-8};
    auto field=add(page.window,page.controls,L"EDIT",value.c_str(),WS_TABSTOP|ES_AUTOHSCROLL|style,inside,nextId_++);
    page.controls.back().field=bounds;
    SendMessageW(field,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(px(3),px(3)));
    SetWindowSubclass(field,fieldFocusProc,1,0);
    return field;
}

HWND Preferences::combo(Page& page,Box bounds,std::span<const wchar_t* const> items,int index) {
    auto box=add(page.window,page.controls,WC_COMBOBOXW,L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS|CBS_OWNERDRAWFIXED,
        bounds,nextId_++,Font::Body,0,235);
    for (const auto item:items) SendMessageW(box,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item));
    SendMessageW(box,CB_SETCURSEL,index,0);
    SetWindowSubclass(box,comboProc,1,reinterpret_cast<DWORD_PTR>(&themeRef_));
    return box;
}

void Preferences::toggle(Page& page,const wchar_t* name,bool Options::* field) {
    auto b=row(page);
    label(page,name,{b.x,b.y,b.w-52,b.h});
    // Scope interactive hover & click strictly to the switch pill on the right,
    // while keeping the label as the accessible control title.
    auto control=add(page.window,page.controls,L"BUTTON",name,WS_TABSTOP|BS_AUTOCHECKBOX,
        {b.right()-42,b.y+(b.h-26)/2,42,26},nextId_++);
    SendMessageW(control,BM_SETCHECK,draft_.*field ? BST_CHECKED : BST_UNCHECKED,0);
    SetWindowSubclass(control,switchProc,1,reinterpret_cast<DWORD_PTR>(&themeRef_));
    readers_.push_back([control,field](Options& values) {
        values.*field=SendMessageW(control,BM_GETCHECK,0,0)==BST_CHECKED;
        return true;
    });
}

void Preferences::number(Page& page,const wchar_t* name,int Options::* field,int min,int max,const wchar_t* unit) {
    auto b=row(page);
    label(page,name,{b.x,b.y,b.w-122,b.h});
    auto input=edit(page,std::to_wstring(draft_.*field),
        {b.right()-112,b.y+(b.h-fieldHeight)/2,72,fieldHeight},ES_NUMBER|ES_RIGHT);
    SendMessageW(input,EM_SETLIMITTEXT,6,0);
    label(page,unit,{b.right()-32,b.y,32,b.h});
    readers_.push_back([this,input,field,name,min,max](Options& values) {
        auto value=integer(trim(valueOf(input)),min,max);
        if (!value)
            return invalid(input,std::wstring(name)+L"应为 "+std::to_wstring(min)+L" 至 "+std::to_wstring(max)+L" 的整数");
        values.*field=*value;
        return true;
    });
}

template<typename Value>
void Preferences::choice(Page& page,const wchar_t* name,Value Options::* field,std::span<const wchar_t* const> items) {
    auto b=row(page);
    auto w=std::min(212,b.w/2);
    label(page,name,{b.x,b.y,b.w-w-8,b.h});
    auto input=combo(page,{b.right()-w,b.y+(b.h-fieldHeight)/2,w,fieldHeight},items,static_cast<int>(draft_.*field));
    readers_.push_back([input,field](Options& values) {
        auto index=SendMessageW(input,CB_GETCURSEL,0,0);
        if (index!=CB_ERR) values.*field=static_cast<Value>(index);
        return true;
    });
}

void Preferences::trayAction(Page& page,const wchar_t* name,std::wstring Options::* field) {
    std::array<const wchar_t*,std::size(trayActions)> labels{};
    const auto& actual=draft_.*field;
    int index=-1;
    for (size_t i=0;i<labels.size();++i) {
        labels[i]=trayActions[i].label;
        if (actual==trayActions[i].command) index=static_cast<int>(i);
    }
    auto b=row(page);
    auto w=std::min(212,b.w*3/5);
    label(page,name,{b.x,b.y,b.w-w-8,b.h});
    auto input=combo(page,{b.right()-w,b.y+(b.h-fieldHeight)/2,w,fieldHeight},labels,index);
    if (index<0) {
        auto custom=L"自定义 · "+actual;
        auto added=SendMessageW(input,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(custom.c_str()));
        SendMessageW(input,CB_SETCURSEL,added,0);
    }
    readers_.push_back([input,field](Options& values) {
        auto index=SendMessageW(input,CB_GETCURSEL,0,0);
        if (index>=0 && static_cast<size_t>(index)<std::size(trayActions))
            values.*field=trayActions[index].command;
        return true;
    });
}

HWND Preferences::textField(Page& page,const wchar_t* name,const std::wstring& value,bool browse,bool folder) {
    auto b=row(page,58);
    label(page,name,{b.x,b.y+1,b.w,21});
    auto input=edit(page,value,{b.x,b.y+24,b.w-(browse ? 76 : 0),fieldHeight});
    if (browse) {
        int command=nextId_++;
        add(page.window,page.controls,L"BUTTON",L"浏览…",WS_TABSTOP|BS_PUSHBUTTON,
            {b.right()-68,b.y+24,68,fieldHeight},command);
        actions_[command]=[this,input,folder] {
            if (auto path=browsePath(window_,fs::path(valueOf(input)),folder)) SetWindowTextW(input,path->c_str());
        };
    }
    return input;
}

void Preferences::stringField(Page& page,const wchar_t* name,std::wstring Options::* field,bool browse) {
    auto input=textField(page,name,draft_.*field,browse);
    readers_.push_back([input,field](Options& values) {
        values.*field=trim(valueOf(input));
        return true;
    });
}

void Preferences::hotkeys(Page& page,const wchar_t* title,std::map<std::wstring,std::wstring> Options::* field,
    std::span<const NamedKey> names,bool isGlobal) {
    section(page,title);
    auto addKey=[&](const std::wstring& command,const wchar_t* caption,const std::wstring& binding) {
        auto b=row(page);
        int w=std::min(166,b.w/2-15);
        label(page,caption,{b.x,b.y,b.w-w-66,b.h});
        int controlY=b.y+(b.h-fieldHeight)/2;
        auto input=edit(page,binding,{b.right()-w-60,controlY,w,fieldHeight},ES_READONLY);
        page.controls.back().hotkey=true;
        page.controls.back().globalKey=isGlobal;
        SendMessageW(input,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"未设置"));
        SetWindowSubclass(input,shortcutProc,1,0);
        int commandId=nextId_++;
        add(page.window,page.controls,L"BUTTON",L"清除",WS_TABSTOP|BS_PUSHBUTTON,
            {b.right()-52,controlY,52,fieldHeight},commandId);
        actions_[commandId]=[this,input] {
            SetWindowTextW(input,L"");
            error_=shortcutConflictMessage();
            InvalidateRect(pages_[3].window,nullptr,FALSE);
            InvalidateRect(window_,nullptr,FALSE);
        };
        readers_.push_back([input,field,command](Options& values) {
            (values.*field)[command]=valueOf(input);
            return true;
        });
    };
    const auto& bindings=draft_.*field;
    for (auto key:names) {
        auto entry=bindings.find(key.command);
        if (entry!=bindings.end()) addKey(entry->first,key.label,entry->second);
    }
    for (const auto& [command,binding]:bindings) {
        if (std::none_of(names.begin(),names.end(),[&](auto key) { return command==key.command; }))
            addKey(command,command.c_str(),binding);
    }
}

bool Preferences::hasShortcutConflict(HWND field) const {
    auto val=lower(trim(valueOf(field)));
    if (val.empty() || !pages_[3].window) return false;
    bool scope=false;
    for (const auto& c:pages_[3].controls) if (c.handle==field) { scope=c.globalKey; break; }
    int count=0;
    for (const auto& c:pages_[3].controls) {
        if (!c.hotkey || c.globalKey!=scope) continue;
        if (lower(trim(valueOf(c.handle)))==val) ++count;
    }
    return count>1;
}

std::wstring Preferences::shortcutConflictMessage() const {
    if (!pages_[3].window) return {};
    for (const auto& c:pages_[3].controls) {
        if (c.hotkey && hasShortcutConflict(c.handle))
            return L"检测到重复快捷键："+trim(valueOf(c.handle))+L"，请修改后再保存。";
    }
    return {};
}

void Preferences::palette(Page& page) {
    section(page,L"标注色板");
    auto hint=row(page,26,false);
    label(page,L"点击更换颜色，右键调整顺序或删除。",hint);
    int columns=std::clamp(hint.w/32,1,14);
    for (int i=0;i<14;) {
        auto b=row(page,32,false);
        for (int column=0;column<columns && i<14;++column,++i) {
            add(page.window,page.controls,L"BUTTON",L"标注颜色",WS_TABSTOP|BS_OWNERDRAW,
                {b.x+32*column,b.y+1,26,26},paletteId+i);
        }
    }
    auto b=row(page,38);
    add(page.window,page.controls,L"BUTTON",L"添加颜色",WS_TABSTOP|BS_PUSHBUTTON,
        {b.x,b.y+4,94,fieldHeight},addColorId);
    refreshPalette();
}

void Preferences::refreshPalette() {
    auto window=pages_[4].window;
    if (!window) return;
    for (int i=0;i<14;++i) {
        auto button=GetDlgItem(window,paletteId+i);
        if (static_cast<size_t>(i)<draft_.palette.size()) {
            auto name=L"标注颜色 "+colorText(draft_.palette[i],false);
            SetWindowTextW(button,name.c_str());
            ShowWindow(button,SW_SHOW);
            InvalidateRect(button,nullptr,FALSE);
        } else ShowWindow(button,SW_HIDE);
    }
    EnableWindow(GetDlgItem(window,addColorId),draft_.palette.size()<14);
}

void Preferences::editColor(int index) {
    auto at=static_cast<size_t>(index);
    if (at>draft_.palette.size() || at>=14) return;
    auto old=at<draft_.palette.size() ? draft_.palette[at] : solid(20,128,111);
    auto color=colorDialog(window_,old,light_);
    if (!color) return;
    if (at==draft_.palette.size()) draft_.palette.push_back(*color);
    else draft_.palette[at]=*color;
    refreshPalette();
}

void Preferences::colorMenu(HWND button,Pt where) {
    auto at=static_cast<size_t>(GetDlgCtrlID(button)-paletteId);
    if (at>=draft_.palette.size()) return;
    if (where.x==-1 && where.y==-1) where=center(windowBox(button,true));
    auto menu=CreatePopupMenu();
    AppendMenuW(menu,MF_STRING|(at ? 0 : MF_GRAYED),1,L"向左移动");
    AppendMenuW(menu,MF_STRING|(at+1<draft_.palette.size() ? 0 : MF_GRAYED),2,L"向右移动");
    AppendMenuW(menu,MF_STRING|(draft_.palette.size()>1 ? 0 : MF_GRAYED),3,L"删除颜色");
    int command=showUiMenu(menu,window_,where,light_);
    if (command==1 && at) std::swap(draft_.palette[at],draft_.palette[at-1]);
    if (command==2 && at+1<draft_.palette.size()) std::swap(draft_.palette[at],draft_.palette[at+1]);
    if (command==3 && draft_.palette.size()>1) draft_.palette.erase(draft_.palette.begin()+at);
    if (command) refreshPalette();
}

void Preferences::clearSearch() {
    searching_=false;
    searchQuery_.clear();
    for (auto btn:searchButtons_) DestroyWindow(btn);
    searchButtons_.clear();
    searchTargets_.clear();
    if (searchBox_ && GetWindowTextLengthW(searchBox_)>0) SetWindowTextW(searchBox_,L"");
}

void Preferences::updateSearch() {
    auto q=lower(trim(valueOf(searchBox_)));
    if (q==searchQuery_) return;
    searchQuery_=q;
    for (auto btn:searchButtons_) DestroyWindow(btn);
    searchButtons_.clear();
    searchTargets_.clear();
    if (q.empty()) {
        searching_=false;
        if (auto w=pages_[active_].window) ShowWindow(w,SW_SHOW);
        InvalidateRect(window_,nullptr,FALSE);
        return;
    }
    searching_=true;
    if (auto w=pages_[active_].window) ShowWindow(w,SW_HIDE);
    int idx=0;
    for (const auto& entry:searchIndex) {
        if (idx>=8) break;
        std::wstring hay=lower(std::wstring(entry.title)+L" "+entry.keywords+L" "+titles[entry.page]);
        if (hay.find(q)==hay.npos) continue;
        std::wstring caption=std::wstring(entry.title)+L"   ·   "+titles[entry.page];
        auto b=pixels({railWidth_+pageInset,headerHeight+6+idx*36,pageWidth(),32});
        auto btn=CreateWindowExW(0,L"BUTTON",caption.c_str(),WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
            b.x,b.y,b.w,b.h,window_,reinterpret_cast<HMENU>(static_cast<INT_PTR>(searchHitBase+idx)),
            GetModuleHandleW(nullptr),nullptr);
        if (btn) {
            SendMessageW(btn,WM_SETFONT,reinterpret_cast<WPARAM>(font(Font::Body)),FALSE);
            trackButtonHover(btn);
            searchButtons_.push_back(btn);
            searchTargets_.push_back(entry.page);
            ++idx;
        }
    }
    InvalidateRect(window_,nullptr,FALSE);
}

void Preferences::resetDefaults() {
    if (!confirm(window_,L"恢复默认设置",L"将各项偏好恢复为出厂默认值（点击「保存设置」后生效）？",L"恢复默认",light_)) return;
    auto folder=draft_.quickFolder;
    draft_=Options{};
    draft_.quickFolder=folder;
    readers_.clear();
    actions_.clear();
    for (auto& page:pages_) {
        if (page.window) { DestroyWindow(page.window); page={}; }
    }
    applyLiveTheme();
    showPage(active_);
}

void Preferences::buildPage(Page& page,int index) {
    constexpr const wchar_t* colors[]={L"十六进制",L"RGB"};
    constexpr const wchar_t* gifFrameRates[]={L"10 FPS（默认）",L"15 FPS"};
    constexpr const wchar_t* backgrounds[]={L"透明，空白处穿透",L"透明，空白处可点击",L"深色棋盘格",L"浅色棋盘格"};
    constexpr const wchar_t* textPinBackgrounds[]={L"浅色",L"深色",L"跟随界面"};
    constexpr const wchar_t* corners[]={L"关闭",L"左上角切换贴图",L"左上角截图",L"右上角切换贴图"};
    switch (index) {
    case 0: {
        section(page,L"界面外观与托盘图标");
        auto appearRow=row(page,70,false);
        const int gap=10;
        const int cardW=(appearRow.w-2*gap)/3;
        constexpr const wchar_t* themeNames[]={L"瓷白",L"跟随系统",L"石墨深色"};
        for (int i=0;i<3;++i) {
            add(page.window,page.controls,L"BUTTON",themeNames[i],WS_TABSTOP|BS_OWNERDRAW,
                {appearRow.x+i*(cardW+gap),appearRow.y+1,cardW,64},appearCardBase+i,Font::Body);
        }
        auto iconRow=row(page,48,true);
        const int iconW=(iconRow.w-gap)/2;
        add(page.window,page.controls,L"BUTTON",L"琥珀图钉",WS_TABSTOP|BS_OWNERDRAW,
            {iconRow.x,iconRow.y+3,iconW,38},iconCardBase,Font::Body);
        add(page.window,page.controls,L"BUTTON",L"简笔图钉",WS_TABSTOP|BS_OWNERDRAW,
            {iconRow.x+iconW+gap,iconRow.y+3,iconW,38},iconCardBase+1,Font::Body);

        section(page,L"启动与托盘操作");
        toggle(page,L"随 Windows 启动",&Options::openOnStart);
        trayAction(page,L"单击",&Options::trayLeft);
        trayAction(page,L"双击",&Options::trayDouble);
        trayAction(page,L"中键点击",&Options::trayMiddle);
        break;
    }
    case 1: {
        section(page,L"保存与历史");
        auto folder=textField(page,L"快速保存位置",draft_.quickFolder.wstring(),true,true);
        readers_.push_back([this,folder](Options& values) {
            auto path=trim(valueOf(folder));
            if (path.empty()) return invalid(folder,L"请选择快速保存位置");
            values.quickFolder=path;
            return true;
        });
        toggle(page,L"处理截图后自动保存",&Options::autosave);
        toggle(page,L"复制截图时附带文件",&Options::copyAsFile);
        number(page,L"截图历史条数",&Options::historyLimit,0,240,L"条");
        number(page,L"JPEG 质量",&Options::quality,1,100,L"%");
        section(page,L"截图行为");
        number(page,L"延时截图",&Options::delay,0,120,L"秒");
        choice(page,L"GIF 录制帧率",&Options::gifFrameRate,gifFrameRates);
        toggle(page,L"截图包含鼠标指针",&Options::cursor);
        toggle(page,L"截图时隐藏贴图",&Options::hidePins);
        toggle(page,L"失去焦点时取消截图",&Options::cancelOnBlur);
        toggle(page,L"显示放大镜",&Options::showMagnifier);
        number(page,L"放大镜取样范围",&Options::magnifierZoom,5,23,L"像素");
        choice(page,L"取色格式",&Options::colorFormat,colors);
        section(page,L"输出样式");
        number(page,L"截图圆角",&Options::radius,0,1024,L"像素");
        toggle(page,L"添加描边",&Options::border);
        toggle(page,L"添加阴影",&Options::shadow);
        break;
    }
    case 2:
        section(page,L"贴图与恢复");
        toggle(page,L"重启后恢复贴图",&Options::rememberPins);
        number(page,L"保留最近关闭的贴图",&Options::recoverLimit,0,24,L"张");
        toggle(page,L"平滑缩放图片",&Options::smooth);
        choice(page,L"透明图像背景",&Options::background,backgrounds);
        section(page,L"文字贴图");
        number(page,L"字号（随显示缩放）",&Options::textPinFontSize,minTextCardFontSize,maxTextCardFontSize,L"px");
        choice(page,L"底色",&Options::textPinBackground,textPinBackgrounds);
        break;
    case 3:
        hotkeys(page,L"全局快捷键",&Options::global,globalKeys,true);
        hotkeys(page,L"截图内快捷键",&Options::shortcuts,captureKeys,false);
        break;
    case 4: {
        section(page,L"快捷操作");
        toggle(page,L"按住 Win 键拖动截图",&Options::gesture);
        choice(page,L"屏幕热角",&Options::hotCorner,corners);
        stringField(page,L"禁用全局快捷键的程序，用分号分隔",&Options::ignoreApps);
        section(page,L"OCR 与外部程序");
        stringField(page,L"OCR 语言（留空自动；如 zh / en / ja / ko）",&Options::ocrLanguage);
        stringField(page,L"OCR 程序路径（支持 RapidOCR-json / Tesseract，留空自动探测）",&Options::ocrProgram,true);
        stringField(page,L"外部图像编辑器",&Options::externalEditor,true);
        toggle(page,L"允许从链接获取图片",&Options::fetchImages);
        palette(page);
        section(page,L"本机数据");
        auto b=row(page,42,false);
        int command=nextId_++;
        add(page.window,page.controls,L"BUTTON",L"打开数据文件夹",WS_TABSTOP|BS_PUSHBUTTON,
            {b.x,b.y+8,134,fieldHeight},command);
        actions_[command]=[this] { openFolder(data_); };
        break;
    }
    }
    page.next+=10;
}

void Preferences::paintWindow(HDC target) {
    RECT client{};
    GetClientRect(window_,&client);
    auto size=rect(client);
    if (!size.valid()) return;
    Image back(size.w,size.h);
    auto dc=back.dc();
    const auto& th=theme();
    fillRect(dc,size,th.background);
    fillRect(dc,pixels({0,0,railWidth_,height_}),th.rail);
    fillRect(dc,pixels({railWidth_,0,1,height_}),th.edge);
    fillRect(dc,pixels({railWidth_+1,height_-footerHeight,width_-railWidth_-1,footerHeight}),th.surface);
    fillRect(dc,pixels({railWidth_+1,height_-footerHeight,width_-railWidth_-1,1}),th.edge);

    // QuickFrame icon, name and version in the left rail.
    const bool wideRail=railWidth_>=140;
    const int iconSize=px(wideRail ? 28 : 22);
    auto icon=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,iconSize,iconSize,LR_SHARED));
    if (icon) DrawIconEx(dc,px(13),px(wideRail ? 14 : 16),icon,iconSize,iconSize,0,nullptr,DI_NORMAL);
    int brandX=wideRail ? 48 : 40;
    auto old=SelectObject(dc,font(Font::Heading));
    text(dc,pixels({brandX,12,railWidth_-brandX-6,18}),L"QuickFrame",th.ink,left);
    SelectObject(dc,font(Font::Caption));
    text(dc,pixels({brandX,30,railWidth_-brandX-6,14}),L"v" QF_VERSION_WIDE,th.muted,left);

    // Search field shell
    roundFill(dc,pixels(searchField_),px(8),th.field,GetFocus()==searchBox_ ? th.focus : th.edge);

    // Clean page title without redundant crowded subtitle
    SelectObject(dc,font(Font::Title));
    text(dc,pixels({railWidth_+pageInset,12,pageWidth(),28}),searching_ ? L"搜索结果" : titles[active_],th.ink,left);
    if (searching_) {
        SelectObject(dc,font(Font::Caption));
        std::wstring sub=searchButtons_.empty() ? L"未找到匹配项，试试「GIF」「圆角」「OCR」" : L"点击结果直接跳转对应设置页";
        text(dc,pixels({railWidth_+pageInset+88,18,pageWidth()-88,18}),sub,th.muted,left);
    }

    if (!error_.empty()) {
        SelectObject(dc,font(Font::Body));
        text(dc,pixels({railWidth_+pageInset+90,height_-footerHeight+8,width_-railWidth_-290,36}),error_,
            th.error,DT_LEFT|DT_NOPREFIX|DT_WORDBREAK);
    }
    SelectObject(dc,old);
    BitBlt(target,0,0,size.w,size.h,dc,0,0,SRCCOPY);
}

void Preferences::paintPage(Page& page,HDC target) {
    RECT client{};
    GetClientRect(page.window,&client);
    auto size=rect(client);
    if (!size.valid()) return;
    Image back(size.w,size.h);
    auto dc=back.dc();
    const auto& th=theme();
    fillRect(dc,size,th.background);

    // Section headings above cards
    auto old=SelectObject(dc,font(Font::Heading));
    for (const auto& h:page.headings) {
        auto hb=h.bounds.moved({0,-page.scroll});
        if (hb.bottom()>0 && hb.y<pageHeight()) text(dc,pixels(hb),h.title,th.muted,left);
    }
    SelectObject(dc,old);

    // Grouped cards
    for (auto box:page.cards) {
        box=box.moved({0,-page.scroll});
        if (box.bottom()>0 && box.y<pageHeight()) roundFill(dc,pixels(box),px(12),th.surface,th.edge);
    }

    // Hairline inset row dividers inside cards
    {
        Graphics g(dc);
        SolidBrush line(uiColor(th.edge,light_ ? 145 : 115));
        const int lineH=std::max(1,dpi_/192);
        for (int divY:page.dividers) {
            int y=divY-page.scroll;
            if (y>0 && y<pageHeight())
                g.FillRectangle(&line,px(pageInset),px(y),px(pageWidth()-2*pageInset),lineH);
        }
    }

    auto focused=GetFocus();
    for (const auto& control:page.controls) {
        if (!control.field.valid()) continue;
        auto field=control.field.moved({0,-page.scroll});
        if (field.bottom()>0 && field.y<pageHeight()) {
            const bool conflict=control.hotkey && hasShortcutConflict(control.handle);
            const COLORREF fill=conflict ? th.errorBg : th.field;
            const COLORREF border=conflict ? th.error : (focused==control.handle ? th.focus : th.edge);
            roundFill(dc,pixels(field),px(8),fill,border);
        }
    }
    const auto bar=scrollbar(page);
    if (bar.track.valid()) {
        roundFill(dc,bar.track,px(3),th.hover,th.hover);
        roundFill(dc,bar.thumb,px(3),th.muted,th.muted);
    }
    BitBlt(target,0,0,size.w,size.h,dc,0,0,SRCCOPY);
}

void Preferences::drawAppearanceCard(const DRAWITEMSTRUCT& item,int choice) {
    auto b=rect(item.rcItem);
    if (!b.valid()) return;
    Image back(b.w,b.h);
    auto dc=back.dc();
    Box local{0,0,b.w,b.h};
    const auto& th=theme();
    const bool selected=static_cast<int>(draft_.appearance)==choice;
    const auto at=cursor();
    const bool hot=!selected && WindowFromPoint({at.x,at.y})==item.hwndItem;
    fillRect(dc,local,th.surface);
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        Pen rim(uiColor(selected ? th.accent : th.edge),selected ? static_cast<float>(std::max(1,px(1)))*1.5f : 1.f);
        COLORREF cardFill=selected ? (light_ ? RGB(244,248,255) : RGB(33,40,56)) : hot ? th.hover : th.background;
        roundFill(g,local.pad(-1),static_cast<float>(px(9)),uiColor(cardFill),&rim);

        // Rounded miniature window preview clipped cleanly inside card
        Box thumb{px(7),px(6),b.w-px(14),b.h-px(26)};
        if (thumb.valid()) {
            const float tr=static_cast<float>(px(5));
            GraphicsPath clipPath;
            const float tx=static_cast<float>(thumb.x),ty=static_cast<float>(thumb.y);
            const float tw=thumb.w-1.f,thh=thumb.h-1.f,td=std::min({tr*2.f,tw,thh});
            clipPath.AddArc(tx,ty,td,td,180,90);
            clipPath.AddArc(tx+tw-td,ty,td,td,270,90);
            clipPath.AddArc(tx+tw-td,ty+thh-td,td,td,0,90);
            clipPath.AddArc(tx,ty+thh-td,td,td,90,90);
            clipPath.CloseFigure();
            auto saved=g.Save();
            g.SetClip(&clipPath,CombineModeIntersect);
            auto paintMini=[&](Box region,bool isLight) {
                const auto& pt=uiTheme(isLight);
                SolidBrush bg(uiColor(pt.background)),rail(uiColor(pt.rail)),card(uiColor(pt.surface)),
                    acc(uiColor(pt.accent,185)),edgeB(uiColor(pt.edge,140));
                g.FillRectangle(&bg,region.x,region.y,region.w,region.h);
                int rw=std::max(px(14),region.w/3);
                g.FillRectangle(&rail,region.x,region.y,rw,region.h);
                g.FillRectangle(&edgeB,region.x+rw,region.y,1,region.h);
                g.FillRectangle(&acc,region.x+px(3),region.y+px(6),std::max(3,rw-px(6)),std::max(2,px(3)));
                int cx=region.x+rw+px(4),cw=std::max(4,region.w-rw-px(8));
                roundFill(g,{cx,region.y+px(4),cw,std::max(4,region.h/2-px(5))},static_cast<float>(px(2)),uiColor(pt.surface));
                roundFill(g,{cx,region.y+region.h/2+px(2),cw,std::max(4,region.h/2-px(6))},static_cast<float>(px(2)),uiColor(pt.surface));
            };
            if (choice==1) {
                paintMini({thumb.x,thumb.y,thumb.w/2,thumb.h},true);
                paintMini({thumb.x+thumb.w/2,thumb.y,thumb.w-thumb.w/2,thumb.h},false);
            } else {
                paintMini(thumb,choice==0);
            }
            g.Restore(saved);
            Pen thumbRim(uiColor(th.edge));
            g.DrawPath(&thumbRim,&clipPath);
        }
    }
    auto old=SelectObject(dc,font(selected ? Font::Heading : Font::Body));
    constexpr const wchar_t* labels[]={L"瓷白",L"跟随系统",L"石墨深色"};
    text(dc,{px(6),b.h-px(19),b.w-px(12),px(17)},labels[choice],selected ? th.accent : th.ink,
        DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    SelectObject(dc,old);
    BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
}

void Preferences::drawIconCard(const DRAWITEMSTRUCT& item,bool outline) {
    auto b=rect(item.rcItem);
    if (!b.valid()) return;
    Image back(b.w,b.h);
    auto dc=back.dc();
    Box local{0,0,b.w,b.h};
    const auto& th=theme();
    const bool selected=draft_.outlineIcon==outline;
    const auto at=cursor();
    const bool hot=!selected && WindowFromPoint({at.x,at.y})==item.hwndItem;
    fillRect(dc,local,th.surface);
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        Pen rim(uiColor(selected ? th.accent : th.edge),selected ? static_cast<float>(std::max(1,px(1)))*1.5f : 1.f);
        COLORREF cardFill=selected ? (light_ ? RGB(244,248,255) : RGB(33,40,56)) : hot ? th.hover : th.background;
        roundFill(g,local.pad(-1),static_cast<float>(px(9)),uiColor(cardFill),&rim);
        Box tile{px(8),(b.h-px(26))/2,px(26),px(26)};
        roundFill(g,tile,static_cast<float>(px(6)),Color(255,28,31,38));
    }
    int isz=px(18);
    auto icon=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(outline ? 2 : 1),
        IMAGE_ICON,isz,isz,LR_SHARED));
    if (icon) DrawIconEx(dc,px(12),(b.h-isz)/2,icon,isz,isz,0,nullptr,DI_NORMAL);
    auto old=SelectObject(dc,font(selected ? Font::Heading : Font::Body));
    text(dc,{px(42),px(3),b.w-px(48),px(17)},outline ? L"简笔图钉" : L"琥珀图钉",selected ? th.accent : th.ink,left);
    SelectObject(dc,font(Font::Caption));
    text(dc,{px(42),px(20),b.w-px(48),px(14)},outline ? L"单色自适应任务栏" : L"暖色立体图钉",th.muted,left);
    SelectObject(dc,old);
    BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
}

void Preferences::drawButton(const DRAWITEMSTRUCT& item) {
    auto b=rect(item.rcItem);
    if (!b.valid()) return;
    const auto& th=theme();
    bool pressed=(item.itemState&ODS_SELECTED)!=0;
    auto id=static_cast<int>(item.CtlID);
    if (item.CtlType==ODT_COMBOBOX) {
        bool value=(item.itemState&ODS_COMBOBOXEDIT)!=0;
        fillRect(item.hDC,b,pressed && !value ? th.selected : th.field);
        auto old=SelectObject(item.hDC,font(Font::Body));
        text(item.hDC,{b.x+px(7),b.y,b.w-px(11),b.h},comboValue(item.hwndItem,item.itemID),th.ink,left);
        SelectObject(item.hDC,old);
        return;
    }
    if (id>=appearCardBase && id<appearCardBase+3) {
        drawAppearanceCard(item,id-appearCardBase);
        return;
    }
    if (id==iconCardBase || id==iconCardBase+1) {
        drawIconCard(item,id==iconCardBase+1);
        return;
    }
    if (id>=searchHitBase && id<searchHitBase+16) {
        Image back(b.w,b.h);
        auto dc=back.dc();
        Box local{0,0,b.w,b.h};
        fillRect(dc,local,th.background);
        auto at=cursor();
        bool hot=WindowFromPoint({at.x,at.y})==item.hwndItem;
        roundFill(dc,local,px(9),hot || pressed ? th.selected : th.surface,hot ? th.accent : th.edge);
        auto old=SelectObject(dc,font(Font::Body));
        text(dc,{px(12),0,b.w-px(24),b.h},valueOf(item.hwndItem),hot ? th.accent : th.ink,left);
        SelectObject(dc,old);
        BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
        return;
    }
    if (id>=navId && id<navId+static_cast<int>(std::size(titles))) {
        Image back(b.w,b.h);
        auto dc=back.dc();
        Box local{0,0,b.w,b.h};
        fillRect(dc,local,th.rail);
        int idx=id-navId;
        bool current=!searching_ && idx==active_;
        auto at=cursor();
        const bool hot=!current && WindowFromPoint({at.x,at.y})==item.hwndItem;
        auto fill=current || pressed ? th.selected : hot ? th.hover : th.rail;
        const bool hideFocus=(item.itemState&ODS_NOFOCUSRECT)!=0 ||
            (SendMessageW(window_,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)!=0;
        {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            roundFill(g,local,static_cast<float>(px(8)),uiColor(fill));
            if (current) {
                Box pill{px(2),px(7),std::max(2,px(3)),b.h-px(14)};
                roundFill(g,pill,static_cast<float>(px(2)),uiColor(th.accent));
            }
            if ((item.itemState&ODS_FOCUS) && !hideFocus) {
                Pen rim(uiColor(th.focus),1.f);
                drawRoundedOutline(g,local.pad(-px(1)),static_cast<float>(px(7)),rim);
            }
            int isz=px(15);
            drawNavIcon(g,idx,{px(12),(b.h-isz)/2,isz,isz},uiColor(current ? th.accent : th.muted));
        }
        auto old=SelectObject(dc,font(Font::Heading));
        text(dc,{px(33),0,b.w-px(40),b.h},titles[idx],current ? th.accent : th.ink,left);
        SelectObject(dc,old);
        BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
        return;
    }
    if (id==closeId) {
        Image back(b.w,b.h);
        auto dc=back.dc();
        Box local{0,0,b.w,b.h};
        fillRect(dc,local,th.background);
        auto at=cursor();
        bool hot=WindowFromPoint({at.x,at.y})==item.hwndItem;
        {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            if (hot || pressed) {
                Color bg=pressed ? Color(255,186,42,50) : Color(255,214,54,62);
                roundFill(g,local,static_cast<float>(px(6)),bg);
            }
            Color stroke=(hot || pressed) ? Color(255,255,255,255) : uiColor(th.muted);
            Pen pen(stroke,std::max(1.35f,px(1)*1.4f));
            pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            float cx=b.w*0.5f,cy=b.h*0.5f,arm=px(4)*1.1f;
            g.DrawLine(&pen,cx-arm,cy-arm,cx+arm,cy+arm);
            g.DrawLine(&pen,cx+arm,cy-arm,cx-arm,cy+arm);
        }
        BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
        return;
    }
    if (id==IDOK) {
        drawUiButton(item,th,font(Font::Heading),L"保存设置",true,th.surface);
        return;
    }
    if (id>=paletteId && id<addColorId && static_cast<size_t>(id-paletteId)<draft_.palette.size()) {
        Image back(b.w,b.h);
        auto dc=back.dc();
        Box local{0,0,b.w,b.h};
        auto color=draft_.palette[id-paletteId];
        fillRect(dc,local,th.surface);
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        auto circle=local.pad(-px(2));
        Pen rim(uiColor(th.edge));
        SolidBrush fill(Color(255,(color>>16)&255,(color>>8)&255,color&255));
        g.FillEllipse(&fill,circle.x,circle.y,circle.w,circle.h);
        g.DrawEllipse(&rim,circle.x,circle.y,circle.w-1,circle.h-1);
        const bool hideFocus=(item.itemState&ODS_NOFOCUSRECT)!=0 ||
            (SendMessageW(window_,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)!=0;
        if ((item.itemState&ODS_FOCUS) && !hideFocus) {
            Pen focus(uiColor(th.focus));
            g.DrawEllipse(&focus,1,1,b.w-3,b.h-3);
        }
        BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
        return;
    }
    drawUiButton(item,th,font(Font::Body),valueOf(item.hwndItem),false,th.surface);
}

bool Preferences::invalid(HWND input,std::wstring message) {
    error_=std::move(message);
    for (int i=0;i<static_cast<int>(pages_.size());++i) {
        if (GetParent(input)!=pages_[i].window) continue;
        if (i!=active_ || searching_) showPage(i);
        break;
    }
    SetFocus(input);
    SendMessageW(input,EM_SETSEL,0,-1);
    revealFocus();
    InvalidateRect(window_,nullptr,FALSE);
    return false;
}

void Preferences::save() {
    if (auto conflict=shortcutConflictMessage(); !conflict.empty()) {
        error_=conflict;
        if (active_!=3 || searching_) showPage(3);
        InvalidateRect(window_,nullptr,FALSE);
        return;
    }
    auto updated=draft_;
    for (auto& read:readers_) if (!read(updated)) return;
    updated.refreshShortcutKeys();
    if (!apply_(std::move(updated))) {
        error_=L"写入设置失败。请检查数据文件夹的写入权限。";
        InvalidateRect(window_,nullptr,FALSE);
        return;
    }
    saved_=closed_=true;
    ShowWindow(window_,SW_HIDE);
}

LRESULT CALLBACK Preferences::windowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_NCCREATE)
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* self=reinterpret_cast<Preferences*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
    try {
        switch (msg) {
        case WM_NCCALCSIZE:
            if (wp) return 0;
            break;
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd,&pt);
            if (pt.y<self->px(headerHeight) && pt.x<self->px(self->width_-44)) return HTCAPTION;
            if (pt.x<self->px(self->railWidth_) && pt.y>self->px(94+static_cast<int>(std::size(titles))*36)) return HTCAPTION;
            return HTCLIENT;
        }
        case WM_CLOSE: self->closed_=true; ShowWindow(hwnd,SW_HIDE); return 0;
        case DM_GETDEFID: return MAKELONG(IDOK,DC_HASDEFID);
        case DM_SETDEFID: return TRUE;
        case WM_ERASEBKGND: return 1;
        case WM_CTLCOLOREDIT: {
            auto dc=reinterpret_cast<HDC>(wp);
            SetTextColor(dc,self->theme().ink);
            SetBkColor(dc,self->theme().field);
            return reinterpret_cast<LRESULT>(self->fieldBrush_);
        }
        case WM_CTLCOLORBTN: {
            auto id=GetDlgCtrlID(reinterpret_cast<HWND>(lp));
            const bool navigation=id>=navId && id<navId+static_cast<int>(std::size(titles));
            if (id==closeId || (id>=searchHitBase && id<searchHitBase+16)) return reinterpret_cast<LRESULT>(self->backgroundBrush_);
            return reinterpret_cast<LRESULT>(navigation ? self->railBrush_ : self->surfaceBrush_);
        }
        case WM_COMMAND: {
            auto id=LOWORD(wp);
            auto code=HIWORD(wp);
            if (id==searchId && code==EN_CHANGE) {
                self->updateSearch();
                return 0;
            }
            if (code!=BN_CLICKED) break;
            if (id==IDOK) self->save();
            else if (id==IDCANCEL || id==closeId) SendMessageW(hwnd,WM_CLOSE,0,0);
            else if (id==resetId) self->resetDefaults();
            else if (id>=navId && id<navId+static_cast<int>(std::size(titles))) self->showPage(id-navId);
            else if (id>=appearCardBase && id<appearCardBase+3) {
                self->draft_.appearance=static_cast<Options::Appearance>(id-appearCardBase);
                self->applyLiveTheme();
            } else if (id==iconCardBase || id==iconCardBase+1) {
                self->draft_.outlineIcon=(id==iconCardBase+1);
                if (auto w=self->pages_[0].window) InvalidateRect(w,nullptr,FALSE);
                RedrawWindow(self->pages_[0].window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
            } else if (id>=searchHitBase && static_cast<size_t>(id-searchHitBase)<self->searchTargets_.size()) {
                int target=self->searchTargets_[id-searchHitBase];
                self->showPage(target);
            } else if (id>=paletteId && id<=addColorId)
                self->editColor(id==addColorId ? static_cast<int>(self->draft_.palette.size()) : id-paletteId);
            else if (auto action=self->actions_.find(id);action!=self->actions_.end()) action->second();
            return 0;
        }
        case WM_DPICHANGED: {
            self->dpi_=LOWORD(wp);
            auto bounds=rect(*reinterpret_cast<RECT*>(lp));
            SetWindowPos(hwnd,nullptr,bounds.x,bounds.y,bounds.w,bounds.h,SWP_NOZORDER|SWP_NOACTIVATE);
            self->fonts();
            self->layout();
            return 0;
        }
        case WM_DRAWITEM:
            if (lp) self->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_PRINTCLIENT: self->paintWindow(reinterpret_cast<HDC>(wp)); return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            self->paintWindow(BeginPaint(hwnd,&paint));
            EndPaint(hwnd,&paint);
            return 0;
        }
        }
    } catch (const std::exception&) {
        self->error_=L"未能完成设置操作。";
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

LRESULT CALLBACK Preferences::pageProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_NCCREATE)
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* page=reinterpret_cast<Page*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (!page) return DefWindowProcW(hwnd,msg,wp,lp);
    auto& dialog=*page->dialog;
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_CTLCOLORBTN: return reinterpret_cast<LRESULT>(dialog.surfaceBrush_);
    case WM_PRINTCLIENT: dialog.paintPage(*page,reinterpret_cast<HDC>(wp)); return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        dialog.paintPage(*page,BeginPaint(hwnd,&paint));
        EndPaint(hwnd,&paint);
        return 0;
    }
    case WM_MEASUREITEM: {
        auto* item=reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if (!item || item->CtlType!=ODT_COMBOBOX) break;
        item->itemHeight=dialog.px(24);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        auto dc=reinterpret_cast<HDC>(wp);
        auto ctl=reinterpret_cast<HWND>(lp);
        const auto& th=dialog.theme();
        SetTextColor(dc,th.ink);
        wchar_t name[16]{};
        GetClassNameW(ctl,name,static_cast<int>(std::size(name)));
        if (msg==WM_CTLCOLORSTATIC && std::wstring_view(name)!=L"Edit") {
            SetBkColor(dc,th.surface);
            return reinterpret_cast<LRESULT>(dialog.surfaceBrush_);
        }
        if (std::wstring_view(name)==L"Edit" && dialog.hasShortcutConflict(ctl)) {
            SetTextColor(dc,th.error);
            SetBkColor(dc,th.errorBg);
            return reinterpret_cast<LRESULT>(dialog.errorBrush_);
        }
        SetBkColor(dc,th.field);
        return reinterpret_cast<LRESULT>(dialog.fieldBrush_);
    }
    case WM_COMMAND:
        if (HIWORD(wp)==EN_CHANGE && page==&dialog.pages_[3]) {
            dialog.error_=dialog.shortcutConflictMessage();
            InvalidateRect(hwnd,nullptr,FALSE);
            InvalidateRect(dialog.window_,nullptr,FALSE);
        }
        return SendMessageW(dialog.window_,msg,wp,lp);
    case WM_DRAWITEM:
        return SendMessageW(dialog.window_,msg,wp,lp);
    case WM_CONTEXTMENU:
        if (auto button=reinterpret_cast<HWND>(wp);GetDlgCtrlID(button)>=paletteId &&
            GetDlgCtrlID(button)<addColorId) {
            dialog.colorMenu(button,{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            return 0;
        }
        break;
    case WM_MOUSEWHEEL:
        dialog.scroll(*page,page->scroll-GET_WHEEL_DELTA_WPARAM(wp)*rowHeight*2/WHEEL_DELTA);
        return 0;
    case WM_LBUTTONDOWN: {
        const auto bar=dialog.scrollbar(*page);
        if (!bar.track.valid() || GET_X_LPARAM(lp)<dialog.px(dialog.pageWidth())) break;
        const int y=GET_Y_LPARAM(lp);
        if (y>=bar.thumb.y && y<bar.thumb.bottom()) {
            page->thumbOffset=y-bar.thumb.y;
            SetCapture(hwnd);
        } else {
            const int direction=y<bar.thumb.y ? -1 : 1;
            dialog.scroll(*page,page->scroll+direction*dialog.pageHeight());
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (GetCapture()==hwnd) {
            const auto bar=dialog.scrollbar(*page);
            const int travel=bar.track.h-bar.thumb.h;
            if (travel>0) {
                const int top=std::clamp(GET_Y_LPARAM(lp)-bar.track.y-page->thumbOffset,0,travel);
                dialog.scroll(*page,MulDiv(top,page->next-dialog.pageHeight(),travel));
            }
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (GetCapture()==hwnd) {
            ReleaseCapture();
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}

bool editOptions(HWND owner,const fs::path& dataFolder,const Options& options,const std::function<bool(Options)>& apply) {
    return Preferences(owner,dataFolder,options,apply).run();
}
}
