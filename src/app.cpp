#include "app.hpp"
#include "QuickFrameVersion.h"
#include "capture.hpp"
#include "dialog.hpp"
#include "gif_encoder.hpp"
#include "gif_recording.hpp"
#include "pin.hpp"
#include "theme.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace qf {
namespace {
constexpr wchar_t hostClass[]=L"QuickFrame.Host";
constexpr wchar_t hudClass[]=L"QuickFrame.Hud";
constexpr ULONG_PTR commandMagic=0x5146524d;
constexpr UINT trayCallback=WM_APP+1, captureEnded=WM_APP+2, textReady=WM_APP+3,
    imageReady=WM_APP+4, cleanupPins=WM_APP+5, gestureComplete=WM_APP+6, statusMessage=WM_APP+7;
constexpr UINT delayTimer=1,pinTimer=2,cornerTimer=3,trayClickTimer=4,hudTimer=5;
enum Tray { CaptureRegion=1, CaptureAll, CaptureMonitor, CaptureActive, CaptureSame, CaptureDelay,
    CaptureCustom, CaptureBoard, CaptureTransparent, Pick, Paste, PasteNew, Open, HistoryList,
    ShowHide, Groups, ClickThrough, ToggleKeys, Preferences, Help, Reveal, Quit,
    AmberIcon, OutlineIcon, CancelGif, CopyGif, SaveGif };
struct UrlResult { Picture image; Pt where; std::wstring fallback; };
struct TextResult { std::wstring text; std::wstring label; std::wstring completion; fs::path output; bool copyOnly{}; Picture source; };
App* hookOwner=nullptr;

HICON createAdaptiveOutlineIcon(HINSTANCE instance,int size,bool lightTaskbar) {
    if (size<12) size=16;
    auto base=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(2),IMAGE_ICON,size,size,LR_SHARED));
    if (!base || !lightTaskbar) return nullptr;
    Image color(size,size);
    color.fill(0);
    if (!DrawIconEx(color.dc(),0,0,base,size,size,0,nullptr,DI_NORMAL)) return nullptr;
    GdiFlush();
    // Preserve the exact handcrafted anti-aliased alpha silhouette of QuickFrame-outline.ico,
    // tinting white strokes to dark graphite for light Windows taskbars.
    constexpr unsigned r=28,g=31,b=38;
    for (size_t i=0;i<color.count();++i) {
        unsigned a=color.pixels()[i]>>24;
        if (!a) continue;
        color.pixels()[i]=(a<<24)|((r*a/255)<<16)|((g*a/255)<<8)|(b*a/255);
    }
    HBITMAP mask=CreateBitmap(size,size,1,1,nullptr);
    if (!mask) return nullptr;
    auto hbmColor=static_cast<HBITMAP>(GetCurrentObject(color.dc(),OBJ_BITMAP));
    ICONINFO info{};
    info.fIcon=TRUE;
    info.hbmMask=mask;
    info.hbmColor=hbmColor;
    HICON icon=CreateIconIndirect(&info);
    DeleteObject(mask);
    return icon;
}

std::wstring titleFor(const fs::path& path) {
    uint64_t hash=14695981039346656037ull;
    for (auto ch:lower(path.lexically_normal().wstring())) { hash^=ch; hash*=1099511628211ull; }
    return L"QuickFrame/" + std::to_wstring(hash);
}
fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR text{};
    if (FAILED(SHGetKnownFolderPath(id,KF_FLAG_DEFAULT,nullptr,&text))) return {};
    fs::path path(text);
    CoTaskMemFree(text);
    return path;
}
fs::path resolvePath(const fs::path& cwd,const std::wstring& input) {
    fs::path path(input);
    return path.is_absolute() || cwd.empty() ? path : (cwd/path).lexically_normal();
}
std::wstring boxText(Box b) {
    return std::to_wstring(b.x)+L" "+std::to_wstring(b.y)+L" "+std::to_wstring(b.w)+L" "+std::to_wstring(b.h);
}
Box parseBox(std::wstring string) {
    std::wistringstream in(std::move(string));
    Box b;
    if (!(in>>b.x>>b.y>>b.w>>b.h) || b.x<-100000 || b.x>100000 || b.y<-100000 || b.y>100000 ||
        b.w>32768 || b.h>32768 || !b.valid()) return {};
    return b;
}
bool launch(const fs::path& program,const fs::path& file) {
    if (program.empty()) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",program.c_str(),
        file.empty() ? nullptr : quote(file.wstring()).c_str(),nullptr,SW_SHOWNORMAL))>32;
}
std::wstring helpText() {
    return L"QuickFrame " QF_VERSION_WIDE L"\n"
           L"F1 截图 · F3 贴图 · Shift+F3 显示或隐藏贴图\n\n"
           L"截图：拖动框选，点一下选中窗口。Enter 复制，Ctrl+T 贴住，Ctrl+S 保存。"
           L"工具条跟随选区。文字标注可直接在截图上输入，按 Ctrl+Enter 完成。\n"
           L"框选后点击红点图标录制 GIF。红框标出录制范围，可直接停止并复制或停止并保存。\n"
           L"按住 Alt 放大，C 取色，空格显示或隐藏工具条。\n\n"
           L"贴图：复制文字、图片或文件后按 F3 贴到屏幕。拖动移动，滚轮缩放，Ctrl+滚轮调透明度，中键重置，右键打开操作菜单。";
}
std::wstring cliHelp() {
    return L"QuickFrame " QF_VERSION_WIDE L"\r\n"
        L"QuickFrame [--data PATH] [--once] COMMAND [--block [SECONDS]]\r\n"
        L"  snip [--full | --active-screen | --active-window | --last | --area X Y W H | --custom]\r\n"
        L"       [--delay SECONDS] [--cursor] [--hold] [--radius PX] [--border] [--shadow | --no-shadow]\r\n"
        L"       [--ratio WIDTH:HEIGHT] [-o clipboard|pin|quick|ocr|barcode|FILE] [--after EDITOR_EXE]\r\n"
        L"  paste [--clipboard | --plain TEXT | --html HTML | --files FILE ...] [--pos X Y]\r\n"
        L"  whiteboard, transparent-whiteboard, show-images, hide-images, toggle-images\r\n"
        L"  create-group [NAME], switch-group [NAME], switch-group-prev, switch-groups, empty-group\r\n"
        L"  pick-color, barcode-scan, barcode-decode FILE, ocr FILE, paste-as-image, paste-as-plain-text\r\n"
        L"  toggle-click-through, no-click-through, history, clear-snip-history, open-preferences, exit\r\n"
        L"  --help, --version\r\n";
}
void console(std::wstring s) {
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    DWORD n=0;
    auto output=GetStdHandle(STD_OUTPUT_HANDLE);
    if (!WriteConsoleW(output,s.c_str(),static_cast<DWORD>(s.size()),&n,nullptr)) {
        auto bytes=utf8(s);
        WriteFile(output,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr);
    }
}
void postStatus(HWND host,std::wstring s) {
    auto message=std::make_unique<std::wstring>(std::move(s));
    if (PostMessageW(host,statusMessage,0,reinterpret_cast<LPARAM>(message.get()))) message.release();
}
}

App::App(HINSTANCE instance,fs::path root,bool isolated)
    : instance_(instance),root_(std::move(root)),isolated_(isolated),hostTitle_(titleFor(root_)) {}
App::~App() {
    quitting_=true;
    view_.reset();
    gif_.reset();
    if (gestureHook_) UnhookWindowsHookEx(gestureHook_);
    if (hookOwner==this) hookOwner=nullptr;
    if (host_) {
        clearHotkeys();
        if (trayAdded_) {
            NOTIFYICONDATAW data{};
            data.cbSize=sizeof(data); data.hWnd=host_; data.uID=1;
            Shell_NotifyIconW(NIM_DELETE,&data);
        }
    }
    if (initialized_) writePins();
    elementTasks_.finish();
    tasks_.finish();
    shutdownOcr();
    disk_.finish();
    auto drain=[&](UINT message,auto deleter) {
        MSG pending{};
        while (host_ && PeekMessageW(&pending,host_,message,message,PM_REMOVE))
            deleter(pending.lParam);
    };
    drain(elementMessage,[](LPARAM lp){ delete reinterpret_cast<ElementResult*>(lp); });
    drain(textReady,[](LPARAM lp){ delete reinterpret_cast<TextResult*>(lp); });
    drain(imageReady,[](LPARAM lp){ delete reinterpret_cast<UrlResult*>(lp); });
    drain(statusMessage,[](LPARAM lp){ delete reinterpret_cast<std::wstring*>(lp); });
    drain(gestureComplete,[](LPARAM lp){ delete reinterpret_cast<Box*>(lp); });
    if (hud_) { DestroyWindow(hud_); hud_=nullptr; }
    if (host_) DestroyWindow(host_);
    destroyDynamicIcon();
    pins_.clear();
}
bool App::initialize(bool enableHotkeys) {
    std::error_code error;
    fs::create_directories(root_,error);
    if (error) return false;
    opts.quickFolder=isolated_ ? root_/L"QuickSave" : knownFolder(FOLDERID_Pictures)/L"QuickFrame";
    opts.load(readText(root_/L"settings.ini"));
    opts.quickFolder=resolvePath(root_,opts.quickFolder.wstring());
    lastArea_=parseBox(readText(root_/L"last-area.txt"));
    updateTrayIcon();
    WNDCLASSW wc{};
    wc.hInstance=instance_;
    wc.lpfnWndProc=windowProc;
    wc.lpszClassName=hostClass;
    wc.hIcon=icon_;
    RegisterClassW(&wc);
    registerCapture(instance_);
    registerPin(instance_);
    host_=CreateWindowExW(WS_EX_TOOLWINDOW,hostClass,hostTitle_.c_str(),WS_OVERLAPPED,
        0,0,1,1,nullptr,nullptr,instance_,this);
    if (!host_) return false;
    shellMessage_=RegisterWindowMessageW(L"TaskbarCreated");
    hotkeysForInstance_=enableHotkeys && !once_;
    if (!once_) {
        addTray();
        applyHotkeys(false);
        applyHooks();
    }
    loadHistory();
    if (!once_ && opts.rememberPins) loadPins();
    initialized_=true;
    return true;
}
int App::run() {
    MSG msg{};
    BOOL received;
    while ((received=GetMessageW(&msg,nullptr,0,0))>0) {
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    return received<0 ? 1 : exitCode_;
}
LRESULT CALLBACK App::windowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto* self=reinterpret_cast<App*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        self=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->host_=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
    try { return self->message(msg,wp,lp); }
    catch (const std::exception&) { self->notify(L"操作未完成，请检查文件路径和图像尺寸。"); return 0; }
}
LRESULT App::message(UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==shellMessage_ && shellMessage_) { if (!quitting_ && !once_) addTray(); return 0; }
    switch (msg) {
    case WM_NCDESTROY: SetWindowLongPtrW(host_,GWLP_USERDATA,0); host_=nullptr; return 0;
    case WM_CLOSE:
        if (!quitting_) {
            quitting_=true;
            if (gif_) {
                gif_->stop(GifRecording::Action::Cancel);
                finishCommand(gif_->completion(),false);
                if (once_) exitCode_=1;
            } else if (view_) finishCommand(view_->request().completion,false);
            if (scheduled_) finishCommand(scheduled_->completion,false);
            PostQuitMessage(exitCode_);
        }
        return 0;
    case WM_COPYDATA: {
        auto* copy=reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (!copy || copy->dwData!=commandMagic || copy->cbData>128*1024 ||
            copy->cbData<sizeof(wchar_t) || copy->cbData%sizeof(wchar_t) || !copy->lpData || quitting_) return FALSE;
        auto input=std::wstring_view(static_cast<const wchar_t*>(copy->lpData),copy->cbData/sizeof(wchar_t));
        auto end=input.find(L'\n');
        if (end==input.npos) return FALSE;
        auto location=fs::path(input.substr(0,end));
        input.remove_prefix(end+1);
        end=input.find(L'\n');
        if (end==input.npos || input.back()!=L'\0') return FALSE;
        std::wstring event(input.substr(0,end));
        input.remove_suffix(1);
        auto args=arguments(input.substr(end+1));
        int rc=execute(args,event,location);
        if (rc) finishCommand(event,false);
        return rc==0;
    }
    case WM_HOTKEY:
        if (wp>=1 && wp<=hotkeyCommands_.size() && !ignored()) {
            const auto& command=hotkeyCommands_[wp-1];
            if (command==L"snip --delay 3") { Request job; job.delayMs=opts.delay*1000; start(job); }
            else execute(arguments(command));
        }
        return 0;
    case trayCallback: {
        const UINT mouse=LOWORD(lp);
        if (mouse==WM_RBUTTONUP || mouse==WM_CONTEXTMENU || mouse==NIN_KEYSELECT) showTray(cursor());
        else if (mouse==WM_LBUTTONUP || mouse==NIN_SELECT) {
            if (mouse==WM_LBUTTONUP && !opts.trayDouble.empty() && opts.trayDouble!=opts.trayLeft)
                SetTimer(host_,trayClickTimer,GetDoubleClickTime(),nullptr);
            else execute(arguments(opts.trayLeft));
        } else if (mouse==WM_MBUTTONUP) execute(arguments(opts.trayMiddle));
        else if (mouse==WM_LBUTTONDBLCLK) {
            KillTimer(host_,trayClickTimer);
            execute(arguments(opts.trayDouble));
        } else if (mouse==NIN_BALLOONUSERCLICK && fs::exists(opts.quickFolder)) openFolder(opts.quickFolder);
        return 0;
    }
    case WM_SETTINGCHANGE:
        updateTrayIcon();
        if (opts.appearance==Options::Appearance::System) {
            for (auto& pin:pins_) if (!pin->closed) pin->present();
        }
        return 0;
    case WM_TIMER:
        if (wp==delayTimer) {
            KillTimer(host_,delayTimer);
            if (scheduled_) {
                auto job=std::move(*scheduled_);
                scheduled_.reset();
                foreground_=GetForegroundWindow();
                openView(std::move(job));
            }
        } else if (wp==pinTimer) { KillTimer(host_,pinTimer); writePins(); }
        else if (wp==cornerTimer) hotCorner();
        else if (wp==trayClickTimer) { KillTimer(host_,trayClickTimer); execute(arguments(opts.trayLeft)); }
        else if (wp==hudTimer) { KillTimer(host_,hudTimer); hideHud(); }
        return 0;
    case WM_DISPLAYCHANGE: refreshLayout(); return 0;
    case captureEnded:
        if (view_) view_.reset();
        if (capturePinsHidden_ && !gif_) { capturePinsHidden_=false; updateVisibility(); }
        return 0;
    case GifRecording::completedMessage:
        if (gif_ && gif_.get()==reinterpret_cast<GifRecording*>(lp)) finishGif();
        return 0;
    case GifRecording::actionMessage:
        if (gif_ && gif_.get()==reinterpret_cast<GifRecording*>(lp) && gif_->recording() && !quitting_)
            gif_->stop(static_cast<GifRecording::Action>(wp));
        return 0;
    case elementMessage: {
        std::unique_ptr<ElementResult> result(reinterpret_cast<ElementResult*>(lp));
        if (view_ && result && result->view==view_->window()) view_->accessible(std::move(result->hierarchy),result->sequence);
        return 0;
    }
    case imageReady: {
        std::unique_ptr<UrlResult> result(reinterpret_cast<UrlResult*>(lp));
        if (result->image) pinImage(result->image,result->where);
        else if (!result->fallback.empty()) pasteText(result->fallback,result->where);
        else notify(L"无法读取网页图像。");
        return 0;
    }
    case textReady: {
        hideHud();
        std::unique_ptr<TextResult> result(reinterpret_cast<TextResult*>(lp));
        if (result->text.empty()) {
            notify(result->label==L"文字识别" ? L"未识别到文字。请检查 OCR 引擎或 Windows OCR 语言包。":L"未识别到可读的二维码或条码。");
            finishCommand(result->completion,false);
            if (once_) { exitCode_=1; PostMessageW(host_,WM_CLOSE,0,0); }
        } else {
            bool ok=result->output.empty() ? copyText(host_,result->text) : writeText(result->output,result->text);
            finishCommand(result->completion,ok);
            if (once_) { exitCode_=ok ? 0 : 1; PostMessageW(host_,WM_CLOSE,0,0); }
            else if (!result->copyOnly) {
                showTextResult(host_,result->label,result->text,result->output.empty() && ok,opts.lightUi(),
                    result->source,[this](std::wstring_view text) { pasteText(text,cursor()); });
            }
        }
        return 0;
    }
    case statusMessage: {
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
        if (text) notify(*text);
        return 0;
    }
    case cleanupPins:
        pins_.erase(std::remove_if(pins_.begin(),pins_.end(),[](const auto& p){return p->destroyed;}),pins_.end());
        savePinsSoon();
        return 0;
    case gestureComplete: {
        std::unique_ptr<Box> area(reinterpret_cast<Box*>(lp));
        Request job;
        job.which=Which::Area;
        job.area=*area;
        start(job);
        return 0;
    }
    }
    return DefWindowProcW(host_,msg,wp,lp);
}
void App::addTray() {
    NOTIFYICONDATAW tray{};
    tray.cbSize=sizeof(tray);
    tray.hWnd=host_;
    tray.uID=1;
    tray.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP|NIF_SHOWTIP;
    tray.uCallbackMessage=trayCallback;
    tray.hIcon=icon_;
    wcscpy_s(tray.szTip,L"QuickFrame");
    trayAdded_=Shell_NotifyIconW(NIM_ADD,&tray)!=FALSE;
    if (trayAdded_) { tray.uVersion=NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION,&tray); }
}
void App::destroyDynamicIcon() {
    if (dynamicIcon_ && icon_) DestroyIcon(icon_);
    dynamicIcon_=false;
}
void App::updateTrayIcon() {
    HICON icon=nullptr;
    bool owned=false;
    int size=GetSystemMetrics(SM_CXSMICON);
    if (opts.outlineIcon && systemLightTaskbar()) {
        icon=createAdaptiveOutlineIcon(instance_,size,true);
        owned=icon!=nullptr;
    }
    if (!icon) {
        icon=static_cast<HICON>(LoadImageW(instance_,MAKEINTRESOURCEW(opts.outlineIcon ? 2 : 1),IMAGE_ICON,
            size,GetSystemMetrics(SM_CYSMICON),LR_SHARED));
    }
    if (!icon) return;
    HICON previous=dynamicIcon_ ? icon_ : nullptr;
    icon_=icon;
    dynamicIcon_=owned;
    if (host_) SendMessageW(host_,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(icon_));
    if (trayAdded_) {
        NOTIFYICONDATAW tray{};
        tray.cbSize=sizeof(tray); tray.hWnd=host_; tray.uID=1; tray.uFlags=NIF_ICON; tray.hIcon=icon_;
        if (!Shell_NotifyIconW(NIM_MODIFY,&tray)) addTray();
    }
    if (previous) DestroyIcon(previous);
}
void App::showHud(std::wstring_view message,UINT durationMs) {
    if (once_ || quitting_ || !host_ || message.empty()) return;
    static const ATOM cls=[] {
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpfnWndProc=DefWindowProcW;
        wc.lpszClassName=hudClass;
        return RegisterClassW(&wc);
    }();
    if (!cls) return;
    if (!hud_) {
        hud_=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            MAKEINTATOM(cls),L"",WS_POPUP,0,0,1,1,nullptr,nullptr,instance_,nullptr);
        if (!hud_) return;
    }
    hudText_=message;
    auto at=cursor();
    auto mon=monitorAt(at,true);
    UINT dpi=dpiAt(at);
    auto px=[dpi](int v) { return dpiScale(dpi,v); };
    HFONT font=uiFont(uiBodySize,FW_SEMIBOLD,dpi,true);
    Image measure(1,1);
    auto old=SelectObject(measure.dc(),font);
    SIZE sz{};
    GetTextExtentPoint32W(measure.dc(),hudText_.c_str(),static_cast<int>(hudText_.size()),&sz);
    SelectObject(measure.dc(),old);
    int padX=px(18),h=px(34),w=std::clamp(static_cast<int>(sz.cx)+padX*2,px(96),std::max(px(120),mon.w-px(48)));
    int shadowPad=px(8);
    int sw=w+shadowPad*2,sh=h+shadowPad*2;
    Image surface(sw,sh);
    surface.fill(0);
    {
        auto bmp=surface.bitmap();
        Gdiplus::Graphics g(bmp.get());
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        const bool light=opts.lightUi();
        Box pill{shadowPad,shadowPad,w,h};
        float radius=h*0.5f;
        roundFill(g,pill.moved({0,px(3)}).pad(px(1)),radius,Gdiplus::Color(48,10,14,24));
        roundFill(g,pill.moved({0,px(1)}),radius,Gdiplus::Color(64,10,14,24));
        Gdiplus::Color fill=light ? Gdiplus::Color(236,24,28,38) : Gdiplus::Color(242,240,243,250);
        Gdiplus::Pen rim(light ? Gdiplus::Color(48,255,255,255) : Gdiplus::Color(40,15,23,42),1.f);
        roundFill(g,pill,radius,fill,&rim);
        // Premultiply RGB for UpdateLayeredWindow after text draw
        Gdiplus::StringFormat fmt;
        fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::Font gdipFont(L"Microsoft YaHei UI",static_cast<float>(px(uiBodySize)),Gdiplus::FontStyleBold,Gdiplus::UnitPixel);
        Gdiplus::SolidBrush textBrush(light ? Gdiplus::Color(255,248,250,252) : Gdiplus::Color(255,22,25,34));
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.DrawString(hudText_.c_str(),-1,&gdipFont,
            Gdiplus::RectF(static_cast<float>(pill.x+px(10)),static_cast<float>(pill.y),
                static_cast<float>(pill.w-px(20)),static_cast<float>(pill.h)),&fmt,&textBrush);
    }
    DeleteObject(font);
    GdiFlush();
    for (size_t i=0;i<surface.count();++i) {
        Pixel& p=surface.pixels()[i];
        unsigned a=p>>24;
        if (a && a<255) {
            unsigned r=(((p>>16)&255)*a+127)/255;
            unsigned gr=(((p>>8)&255)*a+127)/255;
            unsigned b=((p&255)*a+127)/255;
            p=(a<<24)|(r<<16)|(gr<<8)|b;
        }
    }
    POINT dest{mon.x+(mon.w-sw)/2,mon.bottom()-sh-px(28)};
    POINT src{0,0};
    SIZE winSize{sw,sh};
    BLENDFUNCTION bf{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    UpdateLayeredWindow(hud_,nullptr,&dest,&winSize,surface.dc(),&src,0,&bf,ULW_ALPHA);
    ShowWindow(hud_,SW_SHOWNOACTIVATE);
    SetTimer(host_,hudTimer,durationMs,nullptr);
}
void App::hideHud() {
    if (host_) KillTimer(host_,hudTimer);
    if (hud_) ShowWindow(hud_,SW_HIDE);
}
void App::notify(std::wstring_view value) {
    if (!once_ && host_) {
        showHud(value,1800);
        return;
    }
    if (!trayAdded_) return;
    NOTIFYICONDATAW tray{};
    tray.cbSize=sizeof(tray); tray.hWnd=host_; tray.uID=1; tray.uFlags=NIF_INFO;
    tray.dwInfoFlags=NIIF_INFO|NIIF_NOSOUND;
    wcscpy_s(tray.szInfoTitle,L"QuickFrame");
    wcsncpy_s(tray.szInfo,value.data(),std::min(value.size(),std::size(tray.szInfo)-1));
    Shell_NotifyIconW(NIM_MODIFY,&tray);
}
Box App::activeBox() const {
    HWND fg=foreground_ ? foreground_ : GetForegroundWindow();
    return windowBox(fg);
}
void App::start(Request job) {
    if (quitting_) return;
    if (gif_) {
        notify(L"请先完成当前 GIF 录制。");
        finishCommand(job.completion,false);
        return;
    }
    if (view_) {
        if (view_->window()) SetForegroundWindow(view_->window());
        finishCommand(job.completion,false);
        return;
    }
    foreground_=GetForegroundWindow();
    if (job.delayMs) {
        if (scheduled_) finishCommand(scheduled_->completion,false);
        auto delay=job.delayMs;
        job.delayMs=0;
        scheduled_=std::move(job);
        if (!SetTimer(host_,delayTimer,delay,nullptr)) {
            finishCommand(scheduled_->completion,false);
            scheduled_.reset();
        }
    } else openView(std::move(job));
}
void App::openView(Request job) {
    auto area=desktop();
    if (job.which==Which::Full) job.area=area;
    if (job.which==Which::Monitor) job.area=monitorAt(cursor());
    if (job.which==Which::Active) job.area=activeBox();
    if (job.which==Which::Last) job.area=lastArea_;
    auto requested=job.area;
    job.area=clip(job.area,area);
    job.cursor=job.cursor || opts.cursor;
    if (job.which!=Which::Interactive && job.which!=Which::Whiteboard && job.which!=Which::Transparent &&
        job.which!=Which::Replay && !job.area.valid()) {
        notify(requested.valid() ? L"选区不在显示器范围内。" : L"没有可用的窗口或上次选区。");
        finishCommand(job.completion,false);
        if (once_) { exitCode_=1; PostMessageW(host_,WM_CLOSE,0,0); }
        return;
    }
    if (opts.hidePins && !job.pin && !pins_.empty()) {
        capturePinsHidden_=true;
        for (auto& pin:pins_) pin->visibility(false);
        DwmFlush();
    }
    if (job.area.valid() && job.send!=Send::Review && !job.holds && !job.pin) {
        auto picture=grab(job.area,job.cursor);
        if (picture && job.send!=Send::Ocr && job.send!=Send::Code)
            picture=decorate(picture,job.radius>=0 ? job.radius : opts.radius,
                job.border||opts.border,job.overrideShadow ? job.shadow : opts.shadow);
        deliver(job,picture,job.area,job.send);
        return;
    }
    auto completion=job.completion;
    try {
        view_=std::make_unique<Capture>(*this,std::move(job));
        if (view_->show()) return;
    } catch (const std::exception&) {}
    notify(L"无法获取屏幕，请确认当前 Windows 桌面可用。");
    finishCommand(completion,false);
    if (once_) { exitCode_=1; PostMessageW(host_,WM_CLOSE,0,0); }
    PostMessageW(host_,captureEnded,0,0);
}
void App::finishCapture(bool ok) {
    if (view_) {
        ShowWindow(view_->window(),SW_HIDE);
        finishCommand(view_->request().completion,ok);
    }
    PostMessageW(host_,captureEnded,0,0);
    if (once_) { exitCode_=ok ? 0 : 1; PostMessageW(host_,WM_CLOSE,0,0); }
}
bool App::startGif(const Request& job,Box area) {
    area=clip(area,desktop());
    if (!area.valid() || !view_ || gif_ || quitting_) return false;
    auto directory=root_/L"Recordings";
    std::error_code error;
    fs::create_directories(directory,error);
    if (error) { notify(L"无法创建 GIF 录制文件夹。"); return false; }
    auto destination=lower(job.path.extension().wstring())==L".gif" ? job.path : fs::path{};
    auto recording=std::make_unique<GifRecording>(host_,area,opts.gifFps(),job.cursor,opts.lightUi(),
        directory/(L"QuickFrame-"+uniqueName()+L".gif"),
        std::move(destination),job.completion);
    ShowWindow(view_->window(),SW_HIDE);
    if (foreground_ && IsWindow(foreground_)) SetForegroundWindow(foreground_);
    bool started=false;
    try { started=recording->start(); }
    catch (const std::system_error&) {}
    if (!started) {
        recording.reset();
        ShowWindow(view_->window(),SW_SHOW);
        SetForegroundWindow(view_->window());
        notify(L"无法开始 GIF 录制。");
        return false;
    }
    gif_=std::move(recording);
    if (scheduled_) {
        KillTimer(host_,delayTimer);
        finishCommand(scheduled_->completion,false);
        scheduled_.reset();
    }
    PostMessageW(host_,captureEnded,0,0);
    return true;
}
void App::finishGif() {
    using Action=GifRecording::Action;
    auto result=gif_->result();
    if (quitting_) return;
    if (capturePinsHidden_ && !view_) { capturePinsHidden_=false; updateVisibility(); }
    if (result.action==Action::Cancel || !result.success) {
        if (result.action!=Action::Cancel) notify(L"GIF 录制失败。");
        dismissGif(false);
        return;
    }
    // The completed file also backs pasting and recovery after a failed export.
    gif_->preserveFile();
    if (result.action==Action::Copy) {
        bool copied=copyFile(host_,gif_->temporary());
        notify(copied ? L"GIF 已复制。" : L"无法写入剪贴板，GIF 已保留在数据文件夹的 Recordings 中。");
        dismissGif(copied);
        return;
    }
    auto path=gif_->destination();
    if (path.empty()) {
        auto selected=saveDialog(host_,L"QuickFrame-"+stamp()+L".gif",true);
        if (quitting_) return;
        if (selected) path=std::move(*selected);
    }
    bool saved=!path.empty() && publishGif(gif_->temporary(),path);
    notify(saved ? L"GIF 已保存。" : L"GIF 已保留在数据文件夹的 Recordings 中。");
    dismissGif(saved);
}
void App::dismissGif(bool exported) {
    if (exported) storeLast(gif_->area());
    finishCommand(gif_->completion(),exported);
    gif_.reset();
    if (capturePinsHidden_ && !view_) { capturePinsHidden_=false; updateVisibility(); }
    if (once_) { exitCode_=exported ? 0 : 1; PostMessageW(host_,WM_CLOSE,0,0); }
}
void App::deliver(Request job,Picture image,Box area,Send output) {
    if (view_) { ShowWindow(view_->window(),SW_HIDE); PostMessageW(host_,captureEnded,0,0); }
    else if (capturePinsHidden_) { capturePinsHidden_=false; updateVisibility(); }
    bool ok=!!image, async=false;
    if (job.pin && (output==Send::Apply || output==Send::PinCrop || output==Send::PinThumb)) {
        if (image) job.pin->applyCrop(image,output==Send::PinThumb);
        else if (output==Send::Apply) { job.pin->appearanceChanged(); savePinsSoon(); }
        ok=output==Send::Apply || !!image;
    } else if (image) {
        switch (output) {
        case Send::Clipboard: {
            fs::path file;
            if (opts.copyAsFile) {
                file=root_/L"Clipboard"/(L"QuickFrame-"+uniqueName()+L".png");
                if (!saveImage(*image,file,opts.quality)) file.clear();
            }
            ok=copyImage(host_,*image,file);
            break;
        }
        case Send::Pin: pinImage(image,{area.x,area.y}); break;
        case Send::File:
        case Send::Quick: {
            fs::path file=output==Send::Quick ? opts.quickFolder/(L"QuickFrame-"+uniqueName()+L".png") : job.path;
            ok=!file.empty() && saveImage(*image,file,opts.quality);
            if (ok && !job.after.empty()) ok=launch(job.after,file);
            if (ok && output==Send::Quick) notify(L"已快速保存");
            break;
        }
        case Send::Ocr:
        case Send::Code: {
            auto root=root_;
            auto language=opts.ocrLanguage;
            auto program=opts.ocrProgram;
            auto host=host_;
            auto completion=job.completion;
            bool copyOnly=job.recognizeOnly;
            if (!copyOnly) showHud(output==Send::Ocr ? L"正在识别文字…" : L"正在识别二维码 / 条码…",10000);
            tasks_.post([image,root,language,program,host,completion,copyOnly,output,path=job.path] {
                std::wstring result;
                try {
                    result=output==Send::Ocr ? recognizeText(*image,language,program,root) : recognizeCode(*image);
                } catch (const std::exception&) {}
                auto message=std::make_unique<TextResult>(TextResult{std::move(result),
                    output==Send::Ocr ? L"文字识别" : L"二维码 / 条码",completion,path,copyOnly,image});
                if (PostMessageW(host,textReady,0,reinterpret_cast<LPARAM>(message.get()))) message.release();
            });
            async=true;
            break;
        }
        case Send::Print: ok=printImage(host_,*image); break;
        case Send::Share:
        case Send::Editor: {
            auto file=root_/L"Export"/(L"QuickFrame-"+uniqueName()+L".png");
            ok=saveImage(*image,file,opts.quality);
            if (ok && output==Send::Share) ok=shareImage(host_,file);
            else if (ok) {
                if (!job.after.empty()) ok=launch(job.after,file);
                else if (!opts.externalEditor.empty()) ok=launch(opts.externalEditor,file);
                else ok=reinterpret_cast<INT_PTR>(ShellExecuteW(host_,L"open",file.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
            }
            break;
        }
        default: break;
        }
        if (ok && area.valid() && !job.pin) {
            storeLast(area);
            latest_=image->count()<=1024ull*1024 ? image : Picture{};
            record(image,area);
            if (opts.autosave && output!=Send::Quick && output!=Send::File) {
                auto file=opts.quickFolder/(L"QuickFrame-"+uniqueName()+L".png");
                disk_.post([image,file,quality=opts.quality,host=host_] {
                    if (!saveImage(*image,file,quality)) postStatus(host,L"自动保存失败。");
                });
            }
        }
    }
    if (!ok) notify(L"操作未完成，图像、剪贴板或输出路径不可用。");
    if (!async) {
        finishCommand(job.completion,ok);
        if (once_) { exitCode_=ok ? 0 : 1; PostMessageW(host_,WM_CLOSE,0,0); }
    }
}
void App::useResult(Picture picture,Send action,HWND owner) {
    Request job;
    if (action==Send::File) {
        auto path=saveDialog(owner,L"QuickFrame-"+stamp()+L".png");
        if (!path) return;
        job.path=*path;
    }
    deliver(job,std::move(picture),{},action);
}
void App::pick(Pixel p,bool rgb) {
    auto value=colorText(p,rgb);
    if (copyText(host_,value)) notify(value+L" 已复制");
}
void App::record(Picture picture,Box region) {
    if (opts.historyLimit<=0) return;
    auto filename=uniqueName()+L"_"+std::to_wstring(region.x)+L"_"+std::to_wstring(region.y)+
        L"_"+std::to_wstring(region.w)+L"_"+std::to_wstring(region.h)+L".png";
    auto path=root_/L"History"/filename;
    history_.push_back({path,region});
    std::vector<fs::path> prune;
    while (history_.size()>static_cast<size_t>(opts.historyLimit)) {
        prune.push_back(history_.front().path);
        history_.erase(history_.begin());
    }
    disk_.post([picture,path,prune=std::move(prune),host=host_] {
        if (!saveImage(*picture,path)) { postStatus(host,L"截图已输出，历史记录写入失败。"); return; }
        std::error_code error;
        for (const auto& file:prune) fs::remove(file,error);
    });
}
void App::loadHistory() {
    std::error_code error;
    auto folder=root_/L"History";
    for (fs::directory_iterator i(folder,error),end; !error && i!=end; i.increment(error)) {
        if (!i->is_regular_file(error) || lower(i->path().extension().wstring())!=L".png") continue;
        auto tag=i->path().stem().wstring();
        auto at=tag.find(L'_');
        if (at==tag.npos) continue;
        std::wstring raw=tag.substr(at+1);
        std::replace(raw.begin(),raw.end(),L'_',L' ');
        auto area=parseBox(raw);
        if (area.valid()) history_.push_back({i->path(),area});
    }
    std::sort(history_.begin(),history_.end(),[](const History& a,const History& b){return a.path<b.path;});
    if (history_.size()>static_cast<size_t>(opts.historyLimit))
        history_.erase(history_.begin(),history_.end()-opts.historyLimit);
}
void App::clearHistory() {
    history_.clear();
    latest_.reset();
    disk_.post([folder=root_/L"History"] {
        std::error_code error;
        for (fs::directory_iterator i(folder,error),end;!error && i!=end;i.increment(error))
            if (i->is_regular_file(error) && lower(i->path().extension().wstring())==L".png") fs::remove(i->path(),error);
    });
}
void App::storeLast(Box area) {
    lastArea_=area;
    auto target=root_/L"last-area.txt";
    disk_.post([target,area] { writeText(target,boxText(area)); });
}
void App::pinImage(Picture image,Pt position) {
    if (!image) return;
    auto pin=std::make_unique<Pin>(*this);
    pin->image=std::move(image);
    pin->location=position;
    showPin(std::move(pin));
}
void App::showPin(std::unique_ptr<Pin> pin) {
    pin->setSelected(solo_);
    if (!pin->show(true)) { notify(L"无法打开贴图窗口。"); return; }
    hidden_=false;
    pins_.push_back(std::move(pin));
    savePinsSoon();
}
void App::pasteFile(const fs::path& file,Pt position) {
    std::error_code error;
    if (fs::is_regular_file(file,error)) if (auto picture=decode(file)) { pinImage(picture,position); return; }
    pasteText(file.wstring(),position);
}
void App::pasteText(std::wstring_view value,Pt position) {
    if (value.empty()) return;
    auto pin=std::make_unique<Pin>(*this);
    pin->location=position;
    pin->original=value;
    pin->color=parseColor(value);
    showPin(std::move(pin));
}
void App::pasteUrl(std::wstring url,Pt where,std::wstring fallback) {
    if (!opts.fetchImages) {
        if (!fallback.empty()) pasteText(fallback,where);
        return;
    }
    tasks_.post([host=host_,url=std::move(url),where,fallback=std::move(fallback)] {
        Picture image;
        try { image=fetchImage(url); } catch (const std::exception&) {}
        auto data=std::make_unique<UrlResult>(UrlResult{image,where,fallback});
        if (PostMessageW(host,imageReady,0,reinterpret_cast<LPARAM>(data.get()))) data.release();
    });
}
void App::paste(bool restore,std::optional<Pt> at) {
    auto input=readClipboard(host_);
    const bool fetchFromClipboard=opts.fetchImages && !input.imageUrl.empty();
    const bool hasClipboard=input.image || !input.files.empty() || !input.text.empty() || fetchFromClipboard;
    const bool alreadyPasted=input.sequence && input.sequence==pastedClipboardSequence_;
    if (restore && (!hasClipboard || alreadyPasted)) {
        auto it=std::find_if(pins_.rbegin(),pins_.rend(),[&](const auto& p) {
            return p->closed && !p->destroyed && p->group==activeGroup_;
        });
        if (it!=pins_.rend()) {
            (*it)->closed=false;
            hidden_=false;
            updateVisibility();
            savePinsSoon();
            return;
        }
    }
    Pt point=at.value_or(cursor());
    const auto pinCount=pins_.size();
    if (input.image) pinImage(input.image,point);
    else if (!input.files.empty()) for (const auto& file:input.files) { pasteFile(file,point); point=point+Pt{24,24}; }
    else if (fetchFromClipboard) {
        pasteUrl(std::move(input.imageUrl),point,std::move(input.text));
        pastedClipboardSequence_=input.sequence;
        return;
    } else if (!input.text.empty()) {
        auto cleaned=trim(input.text);
        std::error_code error;
        if (cleaned.size()<512 && fs::is_regular_file(fs::path(cleaned),error)) pasteFile(fs::path(cleaned),point);
        else pasteText(input.text,point);
    } else if (latest_) pinImage(latest_,point);
    else if (!history_.empty()) {
        if (auto picture=decode(history_.back().path)) pinImage(picture,point);
        else notify(L"剪贴板没有图像、文字或文件。");
    } else notify(L"剪贴板没有图像、文字或文件。");
    if (hasClipboard && pins_.size()>pinCount) pastedClipboardSequence_=input.sequence;
}
void App::updateVisibility() {
    for (auto& pin:pins_) pin->visibility(!hidden_ && !capturePinsHidden_ && !pin->closed &&
        !pin->destroyed && pin->group==activeGroup_ && (!solo_ || pin->isSelected()));
}
void App::closePins(Pin* pin,bool destroy) {
    bool multi=pin->isSelected();
    for (auto& p:pins_) if (p.get()==pin || (multi && p->isSelected() && p->group==activeGroup_)) {
        p->closed=true; p->visibility(false); p->setSelected(false);
        if (destroy) {
            p->destroyed=true;
            auto file=root_/L"Pins"/(p->id+L".png");
            auto thumb=root_/L"Pins"/(p->id+L".thumb.png");
            disk_.post([file,thumb] { std::error_code error; fs::remove(file,error); fs::remove(thumb,error); });
        }
    }
    int count=0;
    for (auto it=pins_.rbegin();it!=pins_.rend();++it) {
        auto& p=**it;
        if (!p.closed || p.destroyed || p.group!=activeGroup_) continue;
        if (++count<=opts.recoverLimit) continue;
        p.destroyed=true;
        auto file=root_/L"Pins"/(p.id+L".png");
        auto thumb=root_/L"Pins"/(p.id+L".thumb.png");
        disk_.post([file,thumb] { std::error_code error; fs::remove(file,error); fs::remove(thumb,error); });
    }
    PostMessageW(host_,cleanupPins,0,0);
}
void App::savePinsSoon() { if (host_ && opts.rememberPins && !once_) SetTimer(host_,pinTimer,250,nullptr); }
void App::pinsChanged() { updateVisibility(); savePinsSoon(); }
void App::toggleClick(Pt p,bool reset) {
    if (!reset) {
        for (auto it=pins_.rbegin();it!=pins_.rend();++it) {
            if (!(*it)->closed && (*it)->group==activeGroup_ && (*it)->geometry().has(p)) {
                (*it)->clickThrough(!(*it)->transparent);
                return;
            }
        }
    }
    for (auto& pin:pins_) if (pin->transparent) pin->clickThrough(false);
}
void App::refreshLayout() {
    if (gif_ && gif_->recording()) gif_->stop(GifRecording::Action::Save);
    else if (view_) finishCapture(false);
    for (auto& pin:pins_) if (!pin->closed) pin->present();
}
void App::loadPins() {
    auto metadata=readText(root_/L"pins.txt");
    if (metadata.empty()) return;
    std::wistringstream input(metadata);
    int version,count;
    if (!(input>>version>>count>>std::quoted(activeGroup_)) || version!=1 || count<1 || count>128) return;
    groups_.clear();
    for (int i=0;i<count;++i) {
        std::wstring name;
        if (!(input>>std::quoted(name))) return;
        groups_.push_back(std::move(name));
    }
    if (std::find(groups_.begin(),groups_.end(),activeGroup_)==groups_.end()) activeGroup_=groups_.front();
    for (int i=0;i<160;++i) {
        auto p=std::make_unique<Pin>(*this);
        unsigned color=0;
        bool hasColor=false,hasThumb=false;
        if (!(input>>p->id>>std::quoted(p->group)>>p->location.x>>p->location.y>>p->zoom>>p->opacity>>
            p->background>>p->topmost>>p->transparent>>p->thumb>>p->gray>>p->negative>>p->closed>>
            hasColor>>color>>hasThumb>>std::quoted(p->original))) break;
        if (p->id.empty() || p->id.find_first_not_of(L"0123456789-")!=p->id.npos || !std::isfinite(p->zoom)) continue;
        p->zoom=std::clamp(p->zoom,0.03,12.0);
        p->location.x=std::clamp(p->location.x,-100000,100000);
        p->location.y=std::clamp(p->location.y,-100000,100000);
        p->background=std::clamp(p->background,0,3);
        p->opacity=std::clamp(p->opacity,32,255);
        if (hasColor) p->color=color;
        p->image=decode(root_/L"Pins"/(p->id+L".png"));
        if (!p->image) continue;
        p->dirty=false;
        if (hasThumb) p->thumbnailImage=decode(root_/L"Pins"/(p->id+L".thumb.png"));
        pins_.push_back(std::move(p));
    }
    updateVisibility();
}
void App::writePins() {
    if (!opts.rememberPins || once_) return;
    auto folder=root_/L"Pins";
    std::wostringstream out;
    out<<L"1 "<<groups_.size()<<L" "<<std::quoted(activeGroup_)<<L"\n";
    for (const auto& group:groups_) out<<std::quoted(group)<<L"\n";
    std::vector<std::pair<fs::path,Picture>> changed;
    for (auto& p:pins_) {
        if (p->destroyed || !p->image) continue;
        out<<p->id<<L" "<<std::quoted(p->group)<<L" "<<p->location.x<<L" "<<p->location.y<<L" "<<p->zoom<<L" "
           <<p->opacity<<L" "<<p->background<<L" "<<p->topmost<<L" "<<p->transparent<<L" "<<p->thumb<<L" "
           <<p->gray<<L" "<<p->negative<<L" "<<p->closed<<L" "<<p->color.has_value()<<L" "<<p->color.value_or(0)
           <<L" "<<static_cast<bool>(p->thumbnailImage)<<L" "<<std::quoted(p->original)<<L"\n";
        if (p->dirty) {
            auto base=p->annotations.marks().empty() ? p->image : p->annotations.render(*p->image,p->image->bounds(),p->image->bounds());
            changed.emplace_back(folder/(p->id+L".png"),base);
            if (p->thumbnailImage) changed.emplace_back(folder/(p->id+L".thumb.png"),p->thumbnailImage);
            p->dirty=false;
        }
    }
    disk_.post([file=root_/L"pins.txt",meta=out.str(),pictures=std::move(changed),host=host_] {
        for (const auto& [path,image]:pictures) {
            if (image && !saveImage(*image,path)) { postStatus(host,L"贴图状态写入失败。"); return; }
        }
        if (!writeText(file,meta)) postStatus(host,L"贴图状态写入失败。");
    });
}
void App::finishCommand(const std::wstring& event,bool ok) const {
    if (event.empty() || !event.starts_with(L"Local\\QuickFrame.Command.") || event.size()>170) return;
    auto name=event+(ok ? L".ok" : L".fail");
    HANDLE completed=OpenEventW(EVENT_MODIFY_STATE,FALSE,name.c_str());
    if (completed) { SetEvent(completed); CloseHandle(completed); }
}
void App::clearHotkeys() {
    for (size_t i=0;i<hotkeyCommands_.size();++i) UnregisterHotKey(host_,static_cast<int>(i+1));
    hotkeyCommands_.clear();
}
void App::applyHotkeys(bool report) {
    clearHotkeys();
    if (!allowHotkeys_ || !hotkeysForInstance_) return;
    std::wstring collisions;
    for (const auto& [command,text]:opts.global) {
        auto binding=parseKey(text);
        if (!binding.vk) continue;
        int id=static_cast<int>(hotkeyCommands_.size()+1);
        if (RegisterHotKey(host_,id,binding.modifiers|MOD_NOREPEAT,binding.vk)) hotkeyCommands_.push_back(command);
        else collisions+=L" "+text;
    }
    if (!collisions.empty() && report) notify(L"这些快捷键已被其他程序占用："+collisions);
}
bool App::ignored() const {
    if (opts.ignoreApps.empty()) return false;
    DWORD pid=0;
    GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if (!process) return false;
    std::wstring exe(32768,L'\0');
    DWORD length=static_cast<DWORD>(exe.size());
    bool ok=QueryFullProcessImageNameW(process,0,exe.data(),&length)!=FALSE;
    CloseHandle(process);
    if (!ok) return false;
    exe=lower(exe.substr(0,length));
    auto name=fs::path(exe).filename().wstring();
    std::wistringstream list(lower(opts.ignoreApps));
    std::wstring item;
    while (std::getline(list,item,L';')) {
        item=trim(item);
        if (!item.empty() && (name==item || exe.find(item)!=exe.npos)) return true;
    }
    return false;
}
LRESULT CALLBACK App::mouseHook(int code,WPARAM wp,LPARAM lp) {
    auto* app=hookOwner;
    if (code>=0 && app && !app->view_ && !app->editingOptions_) {
        auto* mouse=reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
        Pt position{mouse->pt.x,mouse->pt.y};
        if (wp==WM_LBUTTONDOWN && !(mouse->flags&LLMHF_INJECTED) &&
            ((GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000)) {
            app->gestureStart_=position;
            app->gestureDown_=true;
            return 1;
        }
        if (wp==WM_LBUTTONUP && app->gestureDown_) {
            app->gestureDown_=false;
            auto area=std::make_unique<Box>(between(app->gestureStart_,position));
            if (area->w>3 && area->h>3 &&
                PostMessageW(app->host_,gestureComplete,0,reinterpret_cast<LPARAM>(area.get()))) area.release();
            return 1;
        }
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}
void App::applyHooks() {
    hookOwner=this;
    if (opts.gesture && !gestureHook_) gestureHook_=SetWindowsHookExW(WH_MOUSE_LL,mouseHook,instance_,0);
    else if (!opts.gesture && gestureHook_) { UnhookWindowsHookEx(gestureHook_); gestureHook_=nullptr; }
    if (opts.hotCorner) SetTimer(host_,cornerTimer,160,nullptr);
    else KillTimer(host_,cornerTimer);
}
void App::hotCorner() {
    if (!opts.hotCorner || view_ || scheduled_ || editingOptions_) return;
    auto p=cursor();
    auto screen=monitorAt(p);
    bool at=p.y<=screen.y+1 && (opts.hotCorner==3 ? p.x>=screen.right()-2 : p.x<=screen.x+1);
    if (!at) { cornerArmed_=true; return; }
    if (!cornerArmed_) return;
    cornerArmed_=false;
    if (opts.hotCorner==2) start();
    else { hidden_=!hidden_; updateVisibility(); }
}
void App::launchStartup() {
    if (isolated_) return;
    HKEY run{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",0,KEY_SET_VALUE,&run)!=ERROR_SUCCESS) return;
    if (!opts.openOnStart) RegDeleteValueW(run,L"QuickFrame");
    else {
        wchar_t file[32768]{};
        if (GetModuleFileNameW(nullptr,file,static_cast<DWORD>(std::size(file)))) {
            auto value=quote(file);
            RegSetValueExW(run,L"QuickFrame",0,REG_SZ,reinterpret_cast<const BYTE*>(value.c_str()),
                static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));
        }
    }
    RegCloseKey(run);
}
void App::configure() {
    if (editingOptions_ || quitting_) return;
    editingOptions_=true;
    clearHotkeys();
    bool applied=false;
    try {
        applied=editOptions(host_,root_,opts,[this](Options updated) {
            if (quitting_) return false;
            updated.quickFolder=resolvePath(root_,updated.quickFolder.wstring());
            if (!writeText(root_/L"settings.ini",updated.serialize())) return false;
            const bool startupChanged=opts.openOnStart!=updated.openOnStart;
            opts=std::move(updated);
            if (startupChanged) launchStartup();
            updateTrayIcon();
            applyHooks();
            savePinsSoon();
            return true;
        });
    } catch (const std::exception&) {
        notify(L"无法打开设置。");
    }
    editingOptions_=false;
    if (!quitting_) applyHotkeys(applied);
}
void App::saveOptions() {
    if (!writeText(root_/L"settings.ini",opts.serialize())) notify(L"无法写入设置。");
}
void App::snipCustom(Request request) {
    auto p=cursor();
    auto val=prompt(host_,L"自定义截图",L"输入 X Y 宽 高 等待秒数，可省略等待时间。",
        boxText(lastArea_.valid() ? lastArea_ : Box{p.x,p.y,640,480})+L" 0",opts.lightUi());
    if (!val) {
        finishCommand(request.completion,false);
        if (once_) { exitCode_=1; PostMessageW(host_,WM_CLOSE,0,0); }
        return;
    }
    auto area=parseBox(*val);
    if (!area.valid()) {
        notify(L"输入有效的坐标和尺寸。");
        finishCommand(request.completion,false);
        if (once_) { exitCode_=1; PostMessageW(host_,WM_CLOSE,0,0); }
        return;
    }
    double secs=request.delayMs/1000.0;
    std::wistringstream input(*val);
    int skip;
    input>>skip>>skip>>skip>>skip>>secs;
    request.which=Which::Area;
    request.area=area;
    request.delayMs=static_cast<DWORD>(std::clamp(secs,0.0,120.0)*1000);
    start(request);
}
void App::showHistory() {
    HMENU menu=CreatePopupMenu();
    AppendMenuW(menu,MF_STRING,1,L"回放最近截图");
    AppendMenuW(menu,MF_STRING,2,L"打开历史文件夹");
    AppendMenuW(menu,MF_STRING,3,L"清空记录…");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    int available=static_cast<int>(history_.size());
    for (int i=available-1;i>=std::max(0,available-24);--i) {
        const auto& item=history_[i];
        auto name=item.path.stem().wstring();
        auto label=name.substr(0,15)+L"    "+std::to_wstring(item.area.w)+L" × "+std::to_wstring(item.area.h);
        AppendMenuW(menu,MF_STRING,100+static_cast<UINT>(i),label.c_str());
    }
    if (!available) AppendMenuW(menu,MF_STRING|MF_GRAYED,10,L"暂无截图记录");
    auto pos=cursor();
    SetForegroundWindow(host_);
    int selected=showUiMenu(menu,host_,pos,opts.lightUi());
    PostMessageW(host_,WM_NULL,0,0);
    if (selected==1 && available) { Request job; job.which=Which::Replay; start(job); }
    else if (selected==2 && fs::exists(root_/L"History")) openFolder(root_/L"History");
    else if (selected==3 && confirm(host_,L"截图记录",L"清除 QuickFrame 的全部截图历史？",L"清空记录",opts.lightUi()))
        clearHistory();
    else if (selected>=100 && selected-100<available) {
        auto path=history_[selected-100].path;
        if (auto pic=decode(path)) pinImage(pic,pos);
        else if (selected==99+available && latest_) pinImage(latest_,pos);
        else notify(L"该历史图像不可用。");
    }
}
void App::changeGroup(std::wstring name) {
    name=trim(name);
    if (name.empty() || name.size()>80 || name.find_first_of(L"\r\n\t")!=name.npos) return;
    if (std::find(groups_.begin(),groups_.end(),name)==groups_.end()) {
        if (groups_.size()>=128) return;
        groups_.push_back(name);
    }
    if (name!=activeGroup_) previousGroup_=activeGroup_;
    activeGroup_=std::move(name);
    hidden_=solo_=false;
    for (auto& p:pins_) p->setSelected(false);
    pinsChanged();
}
void App::closeGroup(bool destroy) {
    auto group=activeGroup_;
    for (auto& p:pins_) if (p->group==group && !p->destroyed) closePins(p.get(),destroy);
}
void App::setPinGroup(Pin* pin) {
    auto name=prompt(pin->window(),L"移动贴图",L"输入已有贴图组名，或输入新组名。",pin->group,opts.lightUi());
    if (!name) return;
    auto group=trim(*name);
    if (group.empty() || group.size()>80 || group.find_first_of(L"\r\n\t")!=group.npos) return;
    if (std::find(groups_.begin(),groups_.end(),group)==groups_.end()) {
        if (groups_.size()>=128) return;
        groups_.push_back(group);
    }
    for (auto& p:pins_) if (p.get()==pin || (pin->isSelected() && p->isSelected() && p->group==activeGroup_)) p->group=group;
    pinsChanged();
}
void App::showGroups() {
    HMENU menu=CreatePopupMenu();
    AppendMenuW(menu,MF_STRING,1,L"新建贴图组…");
    AppendMenuW(menu,MF_STRING,2,L"重命名当前组…");
    AppendMenuW(menu,MF_STRING,3,L"按名称排序");
    AppendMenuW(menu,MF_STRING,4,L"切回上一个组");
    AppendMenuW(menu,MF_STRING,5,L"清空当前组…");
    AppendMenuW(menu,MF_STRING|(groups_.size()==1 ? MF_GRAYED : 0),6,L"删除当前组…");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    for (size_t i=0;i<groups_.size();++i) {
        const auto& name=groups_[i];
        auto count=std::count_if(pins_.begin(),pins_.end(),[&](const auto& p){return p->group==name && !p->closed;});
        auto label=name+L"  ("+std::to_wstring(count)+L")";
        AppendMenuW(menu,MF_STRING|(name==activeGroup_ ? MF_CHECKED : 0),100+i,label.c_str());
    }
    auto p=cursor();
    SetForegroundWindow(host_);
    int selected=showUiMenu(menu,host_,p,opts.lightUi());
    PostMessageW(host_,WM_NULL,0,0);
    if (selected>=100 && static_cast<size_t>(selected-100)<groups_.size()) changeGroup(groups_[selected-100]);
    else if (selected==1) {
        if (auto value=prompt(host_,L"新建贴图组",L"贴图组名称",L"",opts.lightUi())) changeGroup(*value);
    }
    else if (selected==2) {
        if (auto value=prompt(host_,L"重命名贴图组",L"新名称",activeGroup_,opts.lightUi())) {
            auto name=trim(*value);
            if (name.empty() || name.size()>80 || name.find_first_of(L"\r\n\t")!=name.npos ||
                std::find(groups_.begin(),groups_.end(),name)!=groups_.end()) return;
            for (auto& group:groups_) if (group==activeGroup_) group=name;
            for (auto& pin:pins_) if (pin->group==activeGroup_) pin->group=name;
            if (previousGroup_==activeGroup_) previousGroup_=name;
            activeGroup_=name;
            savePinsSoon();
        }
    } else if (selected==3) {
        std::sort(groups_.begin(),groups_.end()); savePinsSoon();
    } else if (selected==4) changeGroup(previousGroup_);
    else if ((selected==5 || selected==6) && confirm(host_,L"贴图组",L"永久移除此组的贴图？",
        selected==5 ? L"清空此组" : L"删除此组",opts.lightUi())) {
        closeGroup(true);
        if (selected==6 && groups_.size()>1) {
            std::erase(groups_,activeGroup_);
            activeGroup_=groups_.front();
            previousGroup_=activeGroup_;
            pinsChanged();
        }
    }
}
void App::openImage() {
    if (auto file=openDialog(host_)) pasteFile(*file,cursor());
}
void App::printHelp() { showHelp(host_,L"QuickFrame 帮助",helpText(),opts.lightUi()); }
void App::showTray(Pt where) {
    HMENU menu=CreatePopupMenu();
    auto add=[&](int command,const wchar_t* label,bool flag=false) {
        AppendMenuW(menu,MF_STRING|(flag ? MF_CHECKED : 0),command,label);
    };
    auto addShortcut=[&](int command,std::wstring label,const wchar_t* action,bool checked=false) {
        auto key=opts.global.find(action);
        if (hotkeysForInstance_ && allowHotkeys_ && key!=opts.global.end() && !key->second.empty()) {
            label+=L'\t';
            label+=key->second;
        }
        add(command,label.c_str(),checked);
    };
    if (gif_ && gif_->recording()) {
        add(SaveGif,L"停止并保存 GIF…");
        add(CopyGif,L"停止并复制 GIF");
        add(CancelGif,L"取消 GIF 录制");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    }
    addShortcut(CaptureRegion,L"截图工作台",L"snip");
    HMENU more=CreatePopupMenu();
    AppendMenuW(more,MF_STRING,CaptureAll,L"所有显示器");
    AppendMenuW(more,MF_STRING,CaptureMonitor,L"鼠标所在显示器");
    AppendMenuW(more,MF_STRING,CaptureActive,L"活动窗口");
    AppendMenuW(more,MF_STRING,CaptureSame,L"重复上一次选区");
    AppendMenuW(more,MF_STRING,CaptureDelay,L"延时截图");
    AppendMenuW(more,MF_STRING,CaptureCustom,L"自定义尺寸…");
    AppendMenuW(more,MF_STRING,CaptureBoard,L"白板");
    AppendMenuW(more,MF_STRING,CaptureTransparent,L"透明白板");
    AppendMenuW(more,MF_STRING,Pick,L"屏幕取色");
    AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(more),L"捕获方式");
    addShortcut(Paste,L"贴出剪贴板或恢复贴图",L"paste");
    add(PasteNew,L"新贴图（读取剪贴板）");
    add(Open,L"打开图像文件…");
    add(HistoryList,L"截图记录");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    addShortcut(ShowHide,L"隐藏贴图",L"toggle-images",hidden_);
    auto group=L"贴图组 · "+activeGroup_;
    add(Groups,group.c_str());
    addShortcut(ClickThrough,L"切换鼠标穿透",L"toggle-click-through");
    add(ToggleKeys,L"启用全局快捷键",allowHotkeys_);
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(Preferences,L"设置…");
    auto icons=CreatePopupMenu();
    AppendMenuW(icons,MF_STRING,AmberIcon,L"琥珀图钉");
    AppendMenuW(icons,MF_STRING,OutlineIcon,L"简笔图钉");
    CheckMenuRadioItem(icons,AmberIcon,OutlineIcon,opts.outlineIcon ? OutlineIcon : AmberIcon,MF_BYCOMMAND);
    AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(icons),L"托盘图标");
    add(Reveal,L"打开数据文件夹");
    add(Help,L"快捷操作说明");
    add(Quit,L"退出");
    HWND old=GetForegroundWindow();
    SetForegroundWindow(host_);
    int id=showUiMenu(menu,host_,where,opts.lightUi());
    PostMessageW(host_,WM_NULL,0,0);
    if (old && old!=host_) SetForegroundWindow(old);
    Request job;
    switch (id) {
    case CaptureRegion: start(); break;
    case CaptureAll: job.which=Which::Full; start(job); break;
    case CaptureMonitor: job.which=Which::Monitor; start(job); break;
    case CaptureActive: job.which=Which::Active; start(job); break;
    case CaptureSame: job.which=Which::Last; start(job); break;
    case CaptureDelay: job.delayMs=static_cast<DWORD>(opts.delay*1000); start(job); break;
    case CaptureCustom: snipCustom(); break;
    case CaptureBoard: job.which=Which::Whiteboard; start(job); break;
    case CaptureTransparent: job.which=Which::Transparent; start(job); break;
    case Pick: job.send=Send::Color; job.holds=true; start(job); break;
    case Paste: paste(true); break;
    case PasteNew: paste(false); break;
    case Open: openImage(); break;
    case HistoryList: showHistory(); break;
    case ShowHide: hidden_=!hidden_; updateVisibility(); break;
    case Groups: showGroups(); break;
    case ClickThrough: toggleClick(where,false); break;
    case ToggleKeys: allowHotkeys_=!allowHotkeys_; applyHotkeys(true); break;
    case Preferences: configure(); break;
    case AmberIcon:
    case OutlineIcon:
        opts.outlineIcon=id==OutlineIcon;
        updateTrayIcon();
        saveOptions();
        break;
    case CancelGif:
    case CopyGif:
    case SaveGif:
        if (gif_) {
            using Action=GifRecording::Action;
            auto action=id==CancelGif ? Action::Cancel : id==CopyGif ? Action::Copy : Action::Save;
            PostMessageW(host_,GifRecording::actionMessage,static_cast<WPARAM>(action),reinterpret_cast<LPARAM>(gif_.get()));
        }
        break;
    case Reveal: openFolder(root_); break;
    case Help: printHelp(); break;
    case Quit: PostMessageW(host_,WM_CLOSE,0,0); break;
    }
}

int App::execute(const std::vector<std::wstring>& args,const std::wstring& completion,const fs::path& cwd) {
    if (args.empty()) { showTray(cursor()); finishCommand(completion,true); return 0; }
    auto name=lower(args.front());
    auto simple=[&](bool ok=true) {
        finishCommand(completion,ok);
        if (once_) { exitCode_=ok ? 0 : 1; PostMessageW(host_,WM_CLOSE,0,0); }
        return ok ? 0 : 1;
    };
    if (name==L"snip" || name==L"whiteboard" || name==L"transparent-whiteboard" ||
        name==L"pick-color" || name==L"barcode-scan") {
        Request job;
        job.completion=completion;
        bool custom=false;
        if (name==L"whiteboard") job.which=Which::Whiteboard;
        if (name==L"transparent-whiteboard") job.which=Which::Transparent;
        if (name==L"pick-color") { job.send=Send::Color; job.holds=true; }
        if (name==L"barcode-scan") { job.which=Which::Full; job.send=Send::Code; job.recognizeOnly=true; }
        for (size_t i=1;i<args.size();++i) {
            const auto& arg=args[i];
            if (arg==L"--full") job.which=Which::Full;
            else if (arg==L"--active-screen") job.which=Which::Monitor;
            else if (arg==L"--active-window") job.which=Which::Active;
            else if (arg==L"--last") job.which=Which::Last;
            else if (arg==L"--hold") job.holds=true;
            else if (arg==L"--cursor") job.cursor=true;
            else if (arg==L"--border") job.border=true;
            else if (arg==L"--shadow" || arg==L"--no-shadow") { job.shadow=arg==L"--shadow"; job.overrideShadow=true; }
            else if (arg==L"--custom") custom=true;
            else if (arg==L"--delay" && i+1<args.size()) {
                auto delay=number(args[++i],0,120);
                if (!delay) return simple(false);
                job.delayMs=static_cast<DWORD>(*delay*1000);
            } else if (arg==L"--area" && i+4<args.size()) {
                auto raw=args[i+1]+L" "+args[i+2]+L" "+args[i+3]+L" "+args[i+4];
                job.area=parseBox(raw);
                if (!job.area.valid()) return simple(false);
                job.which=Which::Area;
                i+=4;
            } else if (arg==L"--ratio" && i+1<args.size()) {
                auto raw=args[++i];
                auto colon=raw.find(L':');
                if (colon==raw.npos) job.ratio=number(raw,0.01,128).value_or(0);
                else {
                    auto width=number(raw.substr(0,colon),0.01,2000),height=number(raw.substr(colon+1),0.01,2000);
                    if (width && height) job.ratio=std::clamp(*width / *height,0.01,128.0);
                }
                if (!job.ratio) return simple(false);
            } else if (arg==L"--radius" && i+1<args.size()) {
                job.radius=integer(args[++i],0,1024).value_or(-1);
                if (job.radius<0) return simple(false);
            } else if (arg==L"--after" && i+1<args.size()) job.after=resolvePath(cwd,args[++i]).wstring();
            else if ((arg==L"-o" || arg==L"--output") && i+1<args.size()) {
                auto raw=args[++i];
                auto output=lower(raw);
                if (output==L"clipboard") job.send=Send::Clipboard;
                else if (output==L"pin") job.send=Send::Pin;
                else if (output==L"quick" || output==L"quick-save") job.send=Send::Quick;
                else if (output==L"ocr" || output==L"barcode") {
                    job.send=output==L"ocr" ? Send::Ocr : Send::Code;
                    job.recognizeOnly=true;
                } else {
                    job.send=Send::File;
                    job.path=resolvePath(cwd,raw);
                }
            } else return simple(false);
        }
        if (custom) snipCustom(std::move(job));
        else start(std::move(job));
        return 0;
    }
    if (name==L"paste") {
        Pt pos=cursor();
        std::optional<std::pair<std::wstring,std::wstring>> value;
        std::vector<fs::path> files;
        bool restore=true;
        for (size_t i=1;i<args.size();++i) {
            auto item=args[i];
            if (item==L"--new" || item==L"--clipboard") restore=false;
            else if (item==L"--pos" && i+2<args.size()) {
                auto x=integer(args[i+1],-100000,100000),y=integer(args[i+2],-100000,100000);
                if (!x || !y) return simple(false);
                pos={*x,*y};
                i+=2;
            } else if ((item==L"--plain" || item==L"--html" || item==L"--url") && i+1<args.size()) value={{item,args[++i]}};
            else if (item==L"--files") {
                while (i+1<args.size() && !args[i+1].starts_with(L"--")) files.push_back(resolvePath(cwd,args[++i]));
                if (files.empty()) return simple(false);
            } else return simple(false);
        }
        if (value) {
            if (value->first==L"--url") pasteUrl(value->second,pos,value->second);
            else if (value->first==L"--html") {
                auto url=htmlImageUrl(value->second),text=stripHtml(value->second);
                if (!url.empty() && opts.fetchImages) pasteUrl(url,pos,text);
                else pasteText(text,pos);
            } else pasteText(value->second,pos);
        } else if (!files.empty()) for (const auto& file:files) { pasteFile(file,pos); pos=pos+Pt{24,24}; }
        else paste(restore,pos);
        return simple();
    }
    if (name==L"ocr" || name==L"barcode-decode") {
        if (args.size()!=2 && !(args.size()==4 && args[2]==L"--result")) return simple(false);
        auto image=decode(resolvePath(cwd,args[1]));
        if (!image) return simple(false);
        Request job;
        job.completion=completion;
        job.recognizeOnly=true;
        if (args.size()==4) job.path=resolvePath(cwd,args[3]);
        deliver(job,image,{},name==L"ocr" ? Send::Ocr : Send::Code);
        return 0;
    }
    if (name==L"paste-as-image" || name==L"paste-as-plain-text") {
        auto data=readClipboard(host_);
        bool ok=false;
        if (name==L"paste-as-plain-text" && !data.text.empty()) ok=copyText(host_,data.text);
        if (name==L"paste-as-image") {
            auto image=data.image;
            if (!image && !data.files.empty()) image=decode(data.files.front());
            if (!image && !data.text.empty()) {
                auto dpi=GetDpiForWindow(GetForegroundWindow());
                image=textCard(data.text,parseColor(data.text),opts.textPinStyle(dpi ? dpi : GetDpiForSystem()));
            }
            if (image) ok=copyImage(host_,*image);
        }
        if (ok) {
            INPUT keys[4]{};
            for (auto& key:keys) key.type=INPUT_KEYBOARD;
            keys[0].ki.wVk=VK_CONTROL; keys[1].ki.wVk='V'; keys[2].ki.wVk='V'; keys[3].ki.wVk=VK_CONTROL;
            keys[2].ki.dwFlags=keys[3].ki.dwFlags=KEYEVENTF_KEYUP;
            ok=SendInput(4,keys,sizeof(INPUT))==4;
        }
        return simple(ok);
    }
    if (name==L"show-images" || name==L"hide-images" || name==L"toggle-images") {
        hidden_=name==L"hide-images" || (name==L"toggle-images" && !hidden_); updateVisibility();
    } else if (name==L"toggle-click-through" || name==L"no-click-through") toggleClick(cursor(),name==L"no-click-through");
    else if (name==L"show-tray-menu") showTray(cursor());
    else if (name==L"open-preferences" || name==L"settings") configure();
    else if (name==L"history") showHistory();
    else if (name==L"show-group-manager" || name==L"switch-groups") showGroups();
    else if (name==L"docs") printHelp();
    else if (name==L"clear-snip-history") clearHistory();
    else if (name==L"create-group") {
        if (args.size()>1) changeGroup(args[1]);
        else if (auto value=prompt(host_,L"新建贴图组",L"贴图组名称",L"",opts.lightUi())) changeGroup(*value);
    } else if (name==L"switch-group") {
        if (args.size()>1) {
            if (std::find(groups_.begin(),groups_.end(),args[1])==groups_.end()) return simple(false);
            changeGroup(args[1]);
        } else {
            auto it=std::find(groups_.begin(),groups_.end(),activeGroup_);
            if (it!=groups_.end()) ++it;
            changeGroup(it==groups_.end() ? groups_.front() : *it);
        }
    } else if (name==L"switch-group-prev") changeGroup(previousGroup_);
    else if (name==L"empty-group") closeGroup(true);
    else if (name==L"disable-hotkeys" || name==L"enable-hotkeys" || name==L"toggle-hotkeys") {
        allowHotkeys_=name==L"enable-hotkeys" || (name==L"toggle-hotkeys" && !allowHotkeys_);
        applyHotkeys(true);
    } else if (name==L"disable-hot-corners" || name==L"enable-hot-corners" || name==L"toggle-hot-corners") {
        opts.hotCorner=(name==L"enable-hot-corners" || (name==L"toggle-hot-corners" && !opts.hotCorner)) ? 1 : 0;
        applyHooks();
    } else if (name==L"exit") {
        PostMessageW(host_,WM_CLOSE,0,0);
    } else if (name==L"external" && args.size()>=2) {
        auto program=resolvePath(cwd,args[1]);
        std::wstring parameters;
        for (size_t i=2;i<args.size();++i) parameters+=quote(args[i])+L" ";
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(host_,L"open",program.c_str(),parameters.c_str(),
                cwd.empty() ? nullptr : cwd.c_str(),SW_SHOWNORMAL))<=32) return simple(false);
    } else return simple(false);
    return simple();
}
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR command,int) {
    using namespace qf;
    auto input=arguments(command ? command : L"");
    auto cwd=fs::current_path();
    fs::path root=knownFolder(FOLDERID_LocalAppData)/L"QuickFrame";
    bool isolated=false,once=false,hotkeys=true,block=false;
    DWORD wait=INFINITE;
    std::vector<std::wstring> args;
    for (size_t i=0;i<input.size();++i) {
        if (input[i]==L"--data" && i+1<input.size() && args.empty()) { root=resolvePath(cwd,input[++i]); isolated=true; }
        else if (input[i]==L"--once" && args.empty()) once=true;
        else if (input[i]==L"--no-hotkeys" && args.empty()) hotkeys=false;
        else if (input[i]==L"--block") {
            block=true;
            if (i+1<input.size()) if (auto seconds=number(input[i+1],0,3600)) {
                wait=static_cast<DWORD>(*seconds*1000);
                ++i;
            }
        } else args.push_back(input[i]);
    }
    if (!args.empty() && (args.front()==L"--help" || args.front()==L"--version")) {
        auto message=args.front()==L"--version" ? L"QuickFrame " QF_VERSION_WIDE L"\r\n" : cliHelp();
        console(message);
        return 0;
    }
    auto title=titleFor(root);
    auto mutexName=L"Local\\"+title;
    std::replace(mutexName.begin()+6,mutexName.end(),L'/',L'.');
    HANDLE instanceMutex=CreateMutexW(nullptr,FALSE,mutexName.c_str());
    if (!instanceMutex) return 1;
    bool existing=GetLastError()==ERROR_ALREADY_EXISTS;
    HWND other=FindWindowW(hostClass,title.c_str());
    for (int i=0;existing && !other && i<100;++i) {
        Sleep(20);
        other=FindWindowW(hostClass,title.c_str());
    }
    if (other) {
        auto event=block ? L"Local\\QuickFrame.Command."+uniqueName() : L"";
        HANDLE signals[2]{};
        if (block) {
            signals[0]=CreateEventW(nullptr,TRUE,FALSE,(event+L".ok").c_str());
            signals[1]=CreateEventW(nullptr,TRUE,FALSE,(event+L".fail").c_str());
        }
        auto text=cwd.wstring()+L"\n"+event+L"\n";
        for (const auto& arg:args) text+=quote(arg)+L" ";
        COPYDATASTRUCT data{commandMagic,static_cast<DWORD>((text.size()+1)*sizeof(wchar_t)),text.data()};
        DWORD_PTR result=0;
        auto sent=SendMessageTimeoutW(other,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&data),
            SMTO_ABORTIFHUNG|SMTO_BLOCK,7000,&result);
        int status=sent && result ? 0 : 1;
        if (!status && block && signals[0] && signals[1]) {
            auto done=WaitForMultipleObjects(2,signals,FALSE,wait);
            status=done==WAIT_OBJECT_0 ? 0 : done==WAIT_TIMEOUT ? 2 : 1;
        }
        for (auto signal:signals) if (signal) CloseHandle(signal);
        CloseHandle(instanceMutex);
        return status;
    }
    if (existing) { CloseHandle(instanceMutex); return 1; }
    auto ole=OleInitialize(nullptr);
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    Gdiplus::GdiplusStartupInput gdip;
    ULONG_PTR token=0;
    if (Gdiplus::GdiplusStartup(&token,&gdip,nullptr)!=Gdiplus::Ok) {
        if (SUCCEEDED(ole)) OleUninitialize();
        CloseHandle(instanceMutex);
        return 1;
    }
    int status=1;
    try {
        App app(instance,root,isolated);
        if (once) app.once();
        if (app.initialize(hotkeys)) {
            status=args.empty() ? 0 : app.execute(args,{},cwd);
            if (!status) status=app.run();
        }
    } catch (const std::exception&) { status=1; }
    shutdownShare();
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(ole)) OleUninitialize();
    CloseHandle(instanceMutex);
    return status;
}
