#include "gif_recording.hpp"
#include "theme.hpp"
#include "gif_encoder.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>

namespace qf {
namespace {
constexpr wchar_t windowClass[]=L"QuickFrame.GifRecording";
constexpr wchar_t borderClass[]=L"QuickFrame.GifBorder";
constexpr UINT timer=1;
constexpr int escHotkeyId=901;

bool excludeFromCapture(HWND window) {
    // Before 2004 Windows blanks the window instead of omitting it.
    OSVERSIONINFOEXW version{};
    version.dwOSVersionInfoSize=sizeof(version);
    version.dwBuildNumber=19041;
    return VerifyVersionInfoW(&version,VER_BUILDNUMBER,VerSetConditionMask(0,VER_BUILDNUMBER,VER_GREATER_EQUAL)) &&
        SetWindowDisplayAffinity(window,WDA_EXCLUDEFROMCAPTURE);
}
}

GifRecording::GifRecording(HWND owner,Box area,int fps,bool cursor,bool light,fs::path temporary,
    fs::path destination,std::wstring completion)
    : owner_(owner),area_(area),cursor_(cursor),light_(light),temporary_(std::move(temporary)),
      destination_(std::move(destination)),completion_(std::move(completion)),
      interval_(std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(1))/fps) {}

GifRecording::~GifRecording() {
    {
        std::scoped_lock lock(mutex_);
        stopAction_=Action::Cancel;
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
    if (escRegistered_ && window_) { UnregisterHotKey(window_,escHotkeyId); escRegistered_=false; }
    if (tips_) DestroyWindow(tips_);
    if (window_) DestroyWindow(window_);
    if (border_) DestroyWindow(border_);
    if (font_) DeleteObject(font_);
    if (!keepFile_) DeleteFileW(temporary_.c_str());
}

bool GifRecording::start() {
    auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc=windowProc;
    wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.lpszClassName=windowClass;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    auto monitor=monitorAt({area_.right()-1,area_.bottom()-1},true);
    window_=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,windowClass,L"QuickFrame GIF 录制",
        WS_POPUP,monitor.x,monitor.y,1,1,owner_,nullptr,instance,this);
    if (!window_) return false;
    font_=uiFont(uiBodySize,FW_SEMIBOLD,dpiAt({area_.right()-1,area_.bottom()-1}),true,L"Consolas");
    toolbarExcluded_=excludeFromCapture(window_);
    if (!showBorder()) return false;
    layoutToolbar();
    addTooltips();
    escRegistered_=RegisterHotKey(window_,escHotkeyId,MOD_NOREPEAT,VK_ESCAPE)!=FALSE;
    since_=Clock::now();
    SetTimer(window_,timer,250,nullptr);
    thread_=std::thread([this] { run(); });
    return true;
}

bool GifRecording::showBorder() {
    auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.lpfnWndProc=borderProc;
    wc.lpszClassName=borderClass;
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    borderWidth_=std::max(3,dpiScale(window_,3));
    auto bounds=clip(area_.pad(borderWidth_),desktop());
    border_=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT,
        borderClass,L"QuickFrame GIF 选区",WS_POPUP,bounds.x,bounds.y,bounds.w,bounds.h,owner_,nullptr,instance,this);
    if (!border_ || !SetLayeredWindowAttributes(border_,0,255,LWA_ALPHA)) return false;
    auto inside=excludeFromCapture(border_) ? clip(area_,bounds.pad(-borderWidth_)) : area_;
    borderInside_=inside.moved({-bounds.x,-bounds.y});
    auto region=CreateRectRgn(0,0,bounds.w,bounds.h);
    if (!region) return false;
    if (borderInside_.valid()) {
        auto hole=borderInside_.win();
        auto cutout=CreateRectRgnIndirect(&hole);
        int type=cutout ? CombineRgn(region,region,cutout,RGN_DIFF) : ERROR;
        if (cutout) DeleteObject(cutout);
        if (type==ERROR) { DeleteObject(region); return false; }
    }
    if (!SetWindowRgn(border_,region,FALSE)) { DeleteObject(region); return false; }
    ShowWindow(border_,SW_SHOWNOACTIVATE);
    UpdateWindow(border_);
    return true;
}

void GifRecording::layoutToolbar() {
    const CaptureButton buttons[]={
        {0,CaptureIcon::RecordTime,L"",66,false,elapsed_},
        {static_cast<int>(Action::Save),CaptureIcon::StopSave,L"停止并保存 GIF"},
        {static_cast<int>(Action::Copy),CaptureIcon::StopCopy,L"停止并复制 GIF"},
        {static_cast<int>(Action::Cancel),CaptureIcon::Close,L"取消录制"}
    };
    auto screen=monitorAt({area_.right()-1,area_.bottom()-1},true);
    toolbar_=placeCaptureToolbar(area_,screen,GetDpiForWindow(window_),buttons);
    auto where=toolbar_.bounds;
    if (!where.valid()) return;
    if (clip(where,area_).valid()) {
        int gap=dpiScale(window_,8);
        for (int x:{area_.right()+gap,area_.x-where.w-gap}) {
            if (x>=screen.x && x+where.w<=screen.right()) { where.x=x; break; }
        }
    }
    const Pt offset{-toolbar_.bounds.x,-toolbar_.bounds.y};
    for (auto& control:toolbar_.controls) {
        control.bounds=control.bounds.moved(offset);
        control.dividerX+=offset.x;
    }
    toolbar_.bounds=toolbar_.bounds.moved(offset);
    hovered_=pressed_=-1;
    SetWindowPos(window_,HWND_TOPMOST,where.x,where.y,where.w,where.h,SWP_NOACTIVATE);
    int diameter=capturePanelRadius(where.h)*2;
    if (auto region=CreateRoundRectRgn(0,0,where.w+1,where.h+1,diameter,diameter)) {
        if (!SetWindowRgn(window_,region,FALSE)) DeleteObject(region);
    }
    if (toolbarExcluded_ || !clip(where,area_).valid()) ShowWindow(window_,SW_SHOWNOACTIVATE);
    InvalidateRect(window_,nullptr,FALSE);
    UpdateWindow(window_);
}

void GifRecording::addTooltips() {
    if (!IsWindowVisible(window_)) return;
    tips_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_NOPREFIX|TTS_ALWAYSTIP,
        CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,window_,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!tips_) return;
    if (!excludeFromCapture(tips_)) { DestroyWindow(tips_); tips_=nullptr; return; }
    SetWindowTheme(tips_,L"",L"");
    SendMessageW(tips_,WM_SETFONT,reinterpret_cast<WPARAM>(font_),FALSE);
    SendMessageW(tips_,TTM_SETTIPBKCOLOR,tooltipSurface,0);
    SendMessageW(tips_,TTM_SETTIPTEXTCOLOR,tooltipInk,0);
    for (const auto& control:toolbar_.controls) {
        if (control.button.hint.empty()) continue;
        TOOLINFOW tip{};
        tip.cbSize=sizeof(tip);
        tip.uFlags=TTF_SUBCLASS|TTF_TRANSPARENT;
        tip.hwnd=window_;
        tip.uId=static_cast<UINT_PTR>(control.button.command);
        tip.rect=control.bounds.win();
        tip.lpszText=const_cast<wchar_t*>(control.button.hint.data());
        SendMessageW(tips_,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tip));
    }
}

void GifRecording::paintToolbar(HDC dc) const {
    fillRect(dc,toolbar_.bounds,hudSurface);
    drawCaptureToolbar(dc,toolbar_,{light_,-1,hovered_,false,false,pulseOn_},font_);
}

void GifRecording::paintBorder(HDC dc) const {
    RECT client{};
    GetClientRect(border_,&client);
    auto bounds=rect(client);
    fillRect(dc,bounds,hudSelectionShadow);
    auto accent=borderInside_.valid() ? borderInside_.pad(borderWidth_-1) : bounds.pad(-1);
    fillRect(dc,clip(accent,bounds),recordingRed);
}

void GifRecording::updateTime() {
    if (!recording() || toolbar_.controls.empty()) return;
    bool changed=false;
    if (++pulseTicks_%2==0) { pulseOn_=!pulseOn_; changed=true; }
    auto seconds=std::chrono::duration_cast<std::chrono::seconds>(Clock::now()-since_).count();
    wchar_t time[32]{};
    swprintf_s(time,L"%02lld:%02lld",static_cast<long long>(seconds/60),static_cast<long long>(seconds%60));
    if (std::wstring_view(elapsed_)!=time) {
        wcscpy_s(elapsed_,time);
        toolbar_.controls.front().button.label=elapsed_;
        changed=true;
    }
    if (!changed) return;
    auto dirty=toolbar_.controls.front().bounds.win();
    InvalidateRect(window_,&dirty,FALSE);
}

void GifRecording::action(Action selected) {
    PostMessageW(owner_,actionMessage,static_cast<WPARAM>(selected),reinterpret_cast<LPARAM>(this));
}

void GifRecording::stop(Action selected) {
    {
        std::scoped_lock lock(mutex_);
        if (stopAction_ && selected!=Action::Cancel) return;
        if (!stopAction_) stoppedAt_=Clock::now();
        stopAction_=selected;
    }
    wake_.notify_one();
    if (escRegistered_ && window_) { UnregisterHotKey(window_,escHotkeyId); escRegistered_=false; }
    KillTimer(window_,timer);
    ShowWindow(border_,SW_HIDE);
    if (tips_) SendMessageW(tips_,TTM_ACTIVATE,FALSE,0);
    ShowWindow(window_,SW_HIDE);
}

GifRecording::Result GifRecording::result() {
    if (thread_.joinable()) thread_.join();
    KillTimer(window_,timer);
    ShowWindow(border_,SW_HIDE);
    std::scoped_lock lock(mutex_);
    return {success_,stopAction_};
}

void GifRecording::run() {
    auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (SUCCEEDED(com)) {
        try {
            success_=[&] {
                DwmFlush();
                auto factor=std::min(1.0,1600.0/std::max(area_.w,area_.h));
                int w=std::max(1,static_cast<int>(area_.w*factor+0.5));
                int h=std::max(1,static_cast<int>(area_.h*factor+0.5));
                auto previous=std::make_unique<Image>(w,h);
                auto current=std::make_unique<Image>(w,h);
                if (!grabInto(*previous,area_,cursor_)) return false;
                const auto started=Clock::now();
                auto captured=started;
                GifEncoder encoder;
                if (!encoder.open(temporary_)) return false;
                // Round both timestamps against the same origin to preserve the total duration.
                using GifDelay=std::chrono::duration<int64_t,std::centi>;
                auto delay=[&](Clock::time_point now) {
                    auto elapsed=std::chrono::round<GifDelay>(now-started);
                    auto previousTime=std::chrono::round<GifDelay>(captured-started);
                    return static_cast<uint64_t>(std::max<int64_t>(0,(elapsed-previousTime).count()));
                };
                auto tick=captured+interval_;
                for (;;) {
                    {
                        std::unique_lock lock(mutex_);
                        if (wake_.wait_until(lock,tick,[this] { return stopAction_.has_value(); })) {
                            if (stopAction_==Action::Cancel) return false;
                            auto duration=delay(stoppedAt_);
                            lock.unlock();
                            return encoder.add(*previous,duration) && encoder.finish();
                        }
                    }
                    if (!grabInto(*current,area_,cursor_)) return false;
                    auto now=Clock::now();
                    if (!std::equal(current->pixels(),current->pixels()+current->count(),previous->pixels())) {
                        if (!encoder.add(*previous,delay(now))) return false;
                        std::swap(previous,current);
                        captured=now;
                    }
                    tick+=interval_;
                    if (tick<=Clock::now()) tick=Clock::now()+interval_;
                }
            }();
        } catch (const std::exception&) {}
        CoUninitialize();
    }
    PostMessageW(owner_,completedMessage,0,reinterpret_cast<LPARAM>(this));
}

LRESULT CALLBACK GifRecording::windowProc(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
    auto* self=reinterpret_cast<GifRecording*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        self=static_cast<GifRecording*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window,msg,wp,lp);
    const Pt point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    switch (msg) {
    case WM_NCDESTROY:
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        self->window_=nullptr;
        break;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_CLOSE:
        self->action(Action::Cancel);
        return 0;
    case WM_HOTKEY:
        if (wp==escHotkeyId) self->action(Action::Cancel);
        return 0;
    case WM_KEYDOWN:
        if (wp==VK_ESCAPE) self->action(Action::Cancel);
        return 0;
    case WM_MOUSEMOVE: {
        auto button=self->toolbar_.hit(point);
        int command=button ? button->button.command : -1;
        if (self->hovered_!=command) {
            self->hovered_=command;
            InvalidateRect(window,nullptr,FALSE);
        }
        TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,window,0};
        TrackMouseEvent(&tracking);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->hovered_=self->pressed_=-1;
        InvalidateRect(window,nullptr,FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if (auto button=self->toolbar_.hit(point)) self->pressed_=button->button.command;
        return 0;
    case WM_LBUTTONUP:
        if (auto button=self->toolbar_.hit(point);
            button && button->button.command>0 && button->button.command==self->pressed_) {
            self->action(static_cast<Action>(button->button.command));
        }
        self->pressed_=-1;
        return 0;
    case WM_TIMER:
        if (wp==timer) self->updateTime();
        return 0;
    case WM_PRINTCLIENT:
        self->paintToolbar(reinterpret_cast<HDC>(wp));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        self->paintToolbar(BeginPaint(window,&paint));
        EndPaint(window,&paint);
        return 0;
    }
    }
    return DefWindowProcW(window,msg,wp,lp);
}

LRESULT CALLBACK GifRecording::borderProc(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
    auto* self=reinterpret_cast<GifRecording*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        self=static_cast<GifRecording*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window,msg,wp,lp);
    switch (msg) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        self->paintBorder(BeginPaint(window,&paint));
        EndPaint(window,&paint);
        return 0;
    }
    case WM_PRINTCLIENT:
        self->paintBorder(reinterpret_cast<HDC>(wp));
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        self->border_=nullptr;
        break;
    }
    return DefWindowProcW(window,msg,wp,lp);
}
}
