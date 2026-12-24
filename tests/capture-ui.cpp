#include "../src/app.hpp"
#include "../src/capture_toolbar.hpp"
#include "../src/dialog.hpp"
#include "../src/gif_encoder.hpp"
#include "../src/pin.hpp"
#include "../src/theme.hpp"

#include <dwmapi.h>
#include <iostream>
#include <stdexcept>

using namespace qf;

namespace {
void check(bool condition,const char* name) {
    if (!condition) throw std::runtime_error(name);
}
bool encloses(Box parent,Box child) {
    return child.valid() && clip(parent,child).w==child.w && clip(parent,child).h==child.h;
}
void checkPlacement() {
    constexpr CaptureButton sample[]={{1,CaptureIcon::Rectangle,L"Shape"},
        {2,CaptureIcon::Undo,L"Undo",29,true},{3,CaptureIcon::Copy,L"Copy",29,true}};
    const Box monitor{-1600,0,1600,900};
    const Box selected{-440,220,220,180};
    for (UINT dpi:{96u,120u,144u,192u}) {
        auto primary=placeCaptureToolbar(selected,monitor,dpi,sample,true);
        auto options=placeToolOptions(primary.bounds,monitor,dpi,sample);
        check(primary.bounds.h==MulDiv(captureToolbarHeight,dpi,96) &&
            options.bounds.h==MulDiv(captureOptionsHeight,dpi,96),"compact toolbar heights respect monitor DPI");
        check(encloses(monitor,primary.bounds) && encloses(monitor,options.bounds) &&
            primary.bounds.bottom()<options.bounds.y,"compact rows fit without overlap at common scaling levels");
    }
    auto below=placeCaptureToolbar(selected,monitor,144,sample);
    check(below.bounds.y>selected.bottom() && below.bounds.right()==selected.right(),"toolbar below and right-aligned");
    for (const auto& control:below.controls) {
        check(encloses(below.bounds,control.bounds) && below.hit(center(control.bounds))==&control,"button placement and hit testing");
    }
    const Box nearBottom{-580,640,440,250};
    auto above=placeCaptureToolbar(nearBottom,monitor,144,sample);
    check(above.bounds.bottom()<nearBottom.y && encloses(monitor,above.bounds),"toolbar flips near monitor bottom");
    auto stacked=placeCaptureToolbar(nearBottom,monitor,144,sample,true);
    auto options=placeToolOptions(stacked.bounds,monitor,144,sample);
    check(stacked.bounds.bottom()<options.bounds.y && options.bounds.bottom()<nearBottom.y &&
        encloses(monitor,options.bounds),"both toolbar rows fit above a bottom-edge selection");
    auto full=placeCaptureToolbar(monitor,monitor,192,sample);
    check(encloses(monitor,full.bounds),"full-screen toolbar remains reachable");
    const Box narrow{100,40,180,200};
    auto compact=placeCaptureToolbar(narrow,narrow,288,sample);
    check(encloses(narrow,compact.bounds),"narrow high-DPI toolbar remains on screen");
    for (const auto& control:compact.controls) check(encloses(compact.bounds,control.bounds),"narrow toolbar buttons remain inside");
    auto badge=placeSizeBadge({-1570,0,90,30},monitor,160,30,8);
    check(encloses(monitor,badge),"size badge stays visible at the top edge");
}

HWND findOnThread(const wchar_t* className,bool visibleOnly=false) {
    struct Search { const wchar_t* name; bool visibleOnly; HWND window{}; } search{className,visibleOnly};
    EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM param)->BOOL {
        wchar_t name[48]{};
        GetClassNameW(window,name,48);
        auto& match=*reinterpret_cast<Search*>(param);
        if (std::wstring_view(name)!=match.name || (match.visibleOnly && !IsWindowVisible(window))) return TRUE;
        match.window=window;
        return FALSE;
    },reinterpret_cast<LPARAM>(&search));
    return search.window;
}
HWND findCapture() {
    return findOnThread(L"QuickFrame.Frame");
}
std::unique_ptr<Image> render(HWND view,Pixel backdrop=0) {
    RECT client{};
    GetClientRect(view,&client);
    auto image=std::make_unique<Image>(client.right,client.bottom);
    image->fill(backdrop);
    SendMessageW(view,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(image->dc()),PRF_CLIENT);
    image->opaque();
    return image;
}
void mouse(HWND view,UINT message,Pt p) {
    SendMessageW(view,message,0,MAKELPARAM(p.x,p.y));
}
void click(HWND view,Pt p) {
    mouse(view,WM_MOUSEMOVE,p);
    mouse(view,WM_LBUTTONDOWN,p);
    mouse(view,WM_LBUTTONUP,p);
}
void drag(HWND view,Pt from,Pt to) {
    mouse(view,WM_MOUSEMOVE,from);
    mouse(view,WM_LBUTTONDOWN,from);
    mouse(view,WM_MOUSEMOVE,to);
    mouse(view,WM_LBUTTONUP,to);
}
std::optional<Box> colorRow(const Image& image,int y,Pixel color) {
    if (y<0 || y>=image.height()) return {};
    int left=image.width(), right=-1;
    for (int x=0;x<image.width();++x) if (image.at(x,y)==color) {
        left=std::min(left,x);
        right=x;
    }
    if (right<left) return {};
    return Box{left,y,right-left+1,1};
}
bool hasColor(const Image& image,Box area,Pixel color) {
    for (int y=area.y;y<area.bottom();++y) for (int x=area.x;x<area.right();++x) {
        if (image.at(x,y)==color) return true;
    }
    return false;
}
void checkLiveDrag(HWND view,Box area,const char* message,Pixel textColor=0) {
    Image visible(area.w,area.h);
    auto dc=GetDC(view);
    bool copied=dc && BitBlt(visible.dc(),0,0,area.w,area.h,dc,area.x,area.y,SRCCOPY);
    if (dc) ReleaseDC(view,dc);
    check(copied,"read the actual incrementally painted capture surface");
    visible.opaque();
    auto expected=render(view);
    const auto focus=uiPixel(hudAccent);
    for (int y=0;y<area.h;++y) for (int x=0;x<area.w;++x) {
        auto onScreen=visible.at(x,y), fresh=expected->at(area.x+x,area.y+y);
        check((onScreen==focus)==(fresh==focus) && (!textColor || (onScreen==textColor)==(fresh==textColor)),message);
    }
}
std::wstring fieldValue(HWND field) {
    std::wstring value(GetWindowTextLengthW(field)+1,L'\0');
    int length=GetWindowTextW(field,value.data(),static_cast<int>(value.size()));
    return value.substr(0,length);
}
void typeText(HWND editor,std::wstring_view value) {
    for (auto ch:value) SendMessageW(editor,WM_CHAR,ch,1);
}
void visitDialog(const std::function<void()>& show,const std::function<void(HWND)>& inspect) {
    struct Visit {
        const std::function<void(HWND)>& inspect;
        bool seen{};
        std::string failure;
    } visit{inspect};
    static thread_local Visit* active;
    active=&visit;
    auto timer=SetTimer(nullptr,0,25,[](HWND,UINT,UINT_PTR id,DWORD) {
        auto window=findOnThread(L"QuickFrame.Dialog");
        if (!window || !IsWindowVisible(window)) return;
        KillTimer(nullptr,id);
        active->seen=true;
        try { active->inspect(window); }
        catch (const std::exception& error) { active->failure=error.what(); }
        SendMessageW(window,WM_CLOSE,0,0);
    });
    check(timer!=0,"start the dialog test timer");
    show();
    KillTimer(nullptr,timer);
    active=nullptr;
    check(visit.seen,"show the QuickFrame dialog");
    check(visit.failure.empty(),visit.failure.c_str());
}

void controlKey(HWND window,WPARAM key);

void checkDialogs(const fs::path& preview,bool clipboardRestricted) {
    Microsoft::WRL::ComPtr<IDataObject> before;
    if (!clipboardRestricted) OleGetClipboard(&before);
    auto result=[](bool light) {
        return [light] {
            showTextResult(nullptr,L"文字识别",L"QuickFrame\n截图、标注与贴图\n文字可以直接编辑",false,light);
        };
    };
    visitDialog(result(false),[&](HWND window) {
        auto edit=GetDlgItem(window,100);
        auto copy=GetDlgItem(window,IDOK),close=GetDlgItem(window,IDCANCEL);
        check(edit && fieldValue(edit)==L"QuickFrame\r\n截图、标注与贴图\r\n文字可以直接编辑",
            "OCR result preserves multiline Chinese text");
        DWORD first{},last{};
        SendMessageW(edit,EM_GETSEL,reinterpret_cast<WPARAM>(&first),reinterpret_cast<LPARAM>(&last));
        check(first==last && fieldValue(copy)==L"复制文字" && fieldValue(close)==L"关闭",
            "OCR result has action-specific buttons and opens with no selection");
        // Verify smart zero-selection Ctrl+C copies full OCR text without selecting all
        controlKey(edit,'C');
        check(clipboardRestricted || readClipboard(window).text==L"QuickFrame\r\n截图、标注与贴图\r\n文字可以直接编辑",
            "zero-selection Ctrl+C copies the full OCR text");
        auto pixels=render(window);
        check(PrintWindow(window,pixels->dc(),PW_CLIENTONLY)!=FALSE,"paint the native OCR window");
        pixels->opaque();
        check(pixels->at(1,1)==uiPixel(graphiteTheme.surface) &&
            hasColor(*pixels,pixels->bounds(),uiPixel(graphiteTheme.accent)),
            "OCR window uses the dark toolbar palette");
        check((GetWindowLongPtrW(edit,GWL_STYLE)&WS_VSCROLL)==0,"short OCR results have no system scrollbar");
        SetWindowTextW(edit,L"QuickFrame OCR 更新");
        SendMessageW(copy,BM_CLICK,0,0);
        bool copied=clipboardRestricted || readClipboard(window).text==L"QuickFrame OCR 更新";
        if (!clipboardRestricted) OleSetClipboard(before.Get());
        check(IsWindowVisible(window) && fieldValue(edit)==L"QuickFrame OCR 更新","copy keeps the editable OCR result open");
        check(copied,"copy writes the updated OCR text");
        // Verify CJK space cleanup toggle
        SetWindowTextW(edit,L"截 图 、 标 注 与 贴 图");
        SendMessageW(GetDlgItem(window,102),BM_CLICK,0,0);
        check(fieldValue(edit)==L"截图、标注与贴图","CJK space cleanup removes spurious Windows OCR spaces");
        std::wstring many;
        for (int i=1;i<=90;++i) many+=L"识别结果 "+std::to_wstring(i)+L"\r\n";
        SetWindowTextW(edit,many.c_str());
        RECT rc{};
        GetClientRect(window,&rc);
        auto px=[window](int v) { return dpiScale(window,v); };
        auto rail=Pt{rc.right-px(25),rc.bottom-px(96)};
        click(window,rail);
        check(SendMessageW(edit,EM_GETFIRSTVISIBLELINE,0,0)>60,"the themed scroll rail reaches the end of a long result");
        UINT lines{};
        if (SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0) && lines) {
            auto start=SendMessageW(edit,EM_GETFIRSTVISIBLELINE,0,0);
            SendMessageW(edit,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
            check(SendMessageW(edit,EM_GETFIRSTVISIBLELINE,0,0)<start,"the wheel scrolls the long result");
        }
    });
    if (!clipboardRestricted) OleSetClipboard(before.Get());
    auto sampleCrop=textCard(L"QuickFrame\n截图、标注与贴图\n文字可以直接编辑",{},TextCardStyle{18,144,false});
    visitDialog([&] {
        showTextResult(nullptr,L"文字识别",L"QuickFrame\n截图、标注与贴图\n文字可以直接编辑",true,true,
            sampleCrop,[](std::wstring_view){});
    },[&](HWND window) {
        auto pixels=render(window);
        check(PrintWindow(window,pixels->dc(),PW_CLIENTONLY)!=FALSE,"paint the porcelain OCR window");
        pixels->opaque();
        check(pixels->at(1,1)==uiPixel(porcelainTheme.surface),"OCR uses the porcelain palette");
        check(saveImage(*pixels,preview),"save the porcelain OCR window preview");
    });
    std::optional<std::wstring> entered;
    visitDialog([&] { entered=prompt(nullptr,L"新建贴图组",L"贴图组名称",L"",true); },[](HWND window) {
        SetWindowTextW(GetDlgItem(window,100),L"测试组");
        SendMessageW(GetDlgItem(window,IDOK),BM_CLICK,0,0);
    });
    check(entered && *entered==L"测试组","the themed input dialog returns the edited value");
    bool confirmed=true;
    visitDialog([&] { confirmed=confirm(nullptr,L"移除贴图",L"永久移除选中的贴图？",L"移除",false); },[](HWND window) {
        check(LOWORD(SendMessageW(window,DM_GETDEFID,0,0))==IDCANCEL &&
            fieldValue(GetDlgItem(window,IDOK))==L"移除","confirmation defaults to Cancel and names the action");
    });
    check(!confirmed,"closing the confirmation is safe");
    std::optional<Pixel> color;
    visitDialog([&] { color=colorDialog(nullptr,solid(18,106,94),false); },[](HWND window) {
        SetWindowTextW(GetDlgItem(window,100),L"#FF660080");
        SendMessageW(GetDlgItem(window,IDOK),BM_CLICK,0,0);
    });
    check(color==0x80ff6600u,"the styled color dialog still supports transparency");
    Options saved,reloaded;
    saved.palette={color.value()};
    reloaded.load(saved.serialize());
    check(saved.palette==reloaded.palette,"palette transparency survives a settings round trip");
}

void controlKey(HWND window,WPARAM key) {
    // Let USER synchronize the thread's physical key state before setting synthetic modifiers.
    MSG pending{};
    PeekMessageW(&pending,nullptr,0,0,PM_NOREMOVE);
    BYTE previous[256]{}, keys[256]{};
    check(!!GetKeyboardState(previous),"read test keyboard state");
    std::copy_n(previous,256,keys);
    for (int modifier:{VK_MENU,VK_LMENU,VK_RMENU,VK_SHIFT,VK_LSHIFT,VK_RSHIFT,VK_LWIN,VK_RWIN})
        keys[modifier]=0;
    keys[VK_CONTROL]=keys[VK_LCONTROL]=0x80;
    keys[VK_RCONTROL]=0;
    check(!!SetKeyboardState(keys),"set Control for the isolated test thread");
    check(down(VK_CONTROL),"read the synthetic Control state before dispatch");
    MSG input{};
    input.hwnd=window;
    input.message=WM_KEYDOWN;
    input.wParam=key;
    input.lParam=1;
    DispatchMessageW(&input);
    SetKeyboardState(previous);
}

HWND settingsControl(HWND root,std::wstring_view cls,std::wstring_view text={}) {
    struct Find { std::wstring_view cls,text; HWND result{}; } find{cls,text};
    EnumChildWindows(root,[](HWND window,LPARAM param)->BOOL {
        auto& state=*reinterpret_cast<Find*>(param);
        wchar_t name[48]{};
        GetClassNameW(window,name,static_cast<int>(std::size(name)));
        if (!IsWindowVisible(window) || name!=state.cls || (!state.text.empty() && fieldValue(window)!=state.text)) return TRUE;
        state.result=window;
        return FALSE;
    },reinterpret_cast<LPARAM>(&find));
    return find.result;
}

void checkSettingsScrollbar(HWND window,const UiTheme& theme) {
    const auto last=settingsControl(window,L"Static",L"下一条截图");
    check(last!=nullptr,"the shortcuts page contains the last capture shortcut");
    const auto page=GetParent(last);
    const auto viewport=windowBox(page);
    const int x=viewport.w-dpiScale(page,8),top=dpiScale(page,16);
    Image preview(viewport.w,viewport.h);
    check(PrintWindow(page,preview.dc(),PW_CLIENTONLY)!=FALSE,"paint the shortcuts page");
    check(GetPixel(preview.dc(),x,top)==theme.muted &&
        GetPixel(preview.dc(),x,viewport.h-top)==theme.hover,"the settings thumb and track use the active theme");

    const int initialY=windowBox(last).y;
    check(initialY>=viewport.bottom(),"the last shortcut starts below the scrollable viewport");
    SendMessageW(page,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),0);
    check(windowBox(last).y<initialY,"the mouse wheel scrolls the shortcuts page");
    SendMessageW(page,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);

    drag(page,{x,top},{x,viewport.h});
    const auto scrolled=windowBox(last);
    check(encloses(viewport,scrolled),"dragging the settings thumb reaches the last shortcut");
    click(page,{x,top});
    check(windowBox(last).y>scrolled.y,"clicking the settings track pages toward the top");
    SendMessageW(page,WM_MOUSEWHEEL,MAKEWPARAM(0,10*WHEEL_DELTA),0);
    check(windowBox(last).y==initialY,"the shortcuts page scrolls back to the top");
}

void checkSettingsButtonErase(HWND button,COLORREF expected) {
    RECT client{};
    check(GetClientRect(button,&client)!=FALSE,"locate a settings button to check its initial background");
    Image surface(client.right,client.bottom);
    SendMessageW(button,WM_ERASEBKGND,reinterpret_cast<WPARAM>(surface.dc()),0);
    check(GetPixel(surface.dc(),0,0)==expected,"settings buttons erase using the theme background");
}

void settingsPreview(HWND window,const fs::path& path) {
    RECT rc{};
    GetClientRect(window,&rc);
    check(rc.right<=dpiScale(window,700) && rc.bottom<=dpiScale(window,468),"settings opens at the compact default size");
    check(fieldValue(window)==L"设置","settings title bar avoids duplicating QuickFrame");
    Image preview(rc.right,rc.bottom);
    check(PrintWindow(window,preview.dc(),PW_CLIENTONLY)!=FALSE,"paint the native settings window");
    preview.opaque();
    check(hasColor(preview,preview.bounds(),uiPixel(porcelainTheme.accent)),
        "the settings preview shows solid high-contrast porcelain CTA and accent controls");
    if (preview.at(1,1)==uiPixel(graphiteTheme.rail)) {
        for (int y=0;y<preview.height();++y) {
            int whiteRun=0;
            for (int x=preview.width()/4;x<preview.width();++x) {
                whiteRun=preview.at(x,y)==solid(255,255,255) ? whiteRun+1 : 0;
                check(whiteRun<dpiScale(window,55),"dark settings labels do not have white native backgrounds");
            }
        }
    }
    check(saveImage(preview,path),"save the settings preview");
}

struct SettingsCheck {
    static inline thread_local SettingsCheck* running{};
    fs::path target,preview;
    bool cancel{},checked{},light=true;
    std::string failure;
    HWND opening{};
    bool paintedWindow{},paintedPage{};

    static bool cloaked(HWND window) {
        DWORD flags{};
        return SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&flags,sizeof(flags))) &&
            (flags&DWM_CLOAKED_APP);
    }

    static LRESULT CALLBACK initialPaint(int code,WPARAM wp,LPARAM lp) {
        if (code>=0 && running) {
            auto& test=*running;
            const auto& message=*reinterpret_cast<const CWPRETSTRUCT*>(lp);
            if (message.message==WM_SHOWWINDOW && message.wParam &&
                message.hwnd==findOnThread(L"QuickFrame.Preferences") && cloaked(message.hwnd)) {
                test.opening=message.hwnd;
            } else if (message.message==WM_PAINT && test.opening && cloaked(test.opening)) {
                if (message.hwnd==test.opening) test.paintedWindow=true;
                if (GetParent(message.hwnd)==test.opening) {
                    wchar_t cls[40]{};
                    GetClassNameW(message.hwnd,cls,static_cast<int>(std::size(cls)));
                    if (std::wstring_view(cls)==L"QuickFrame.Preferences.Page") test.paintedPage=true;
                }
            }
        }
        return CallNextHookEx(nullptr,code,wp,lp);
    }

    static void CALLBACK timer(HWND,UINT,UINT_PTR id,DWORD) {
        auto window=findOnThread(L"QuickFrame.Preferences");
        if (!window || !IsWindowVisible(window)) return;
        KillTimer(nullptr,id);
        auto& test=*running;
        try {
            test.interact(window);
            test.checked=true;
        } catch (const std::exception& error) {
            test.failure=error.what();
            SendMessageW(window,WM_CLOSE,0,0);
        }
    }
    void interact(HWND window) const {
        check(opening==window && paintedWindow && paintedPage && !cloaked(window),
            "settings paints its window and page before revealing them");
        auto startup=settingsControl(window,L"Button",L"随 Windows 启动");
        auto general=settingsControl(window,L"Button",L"常规");
        auto capture=settingsControl(window,L"Button",L"截图");
        auto pins=settingsControl(window,L"Button",L"贴图");
        auto shortcuts=settingsControl(window,L"Button",L"快捷键");
        check(startup && general && capture && pins && shortcuts,"the tray opens categorized settings");
        const auto& theme=uiTheme(light);
        for (auto navigation:{general,capture,pins,shortcuts,settingsControl(window,L"Button",L"高级")})
            checkSettingsButtonErase(navigation,theme.rail);
        checkSettingsButtonErase(GetDlgItem(window,IDCANCEL),theme.surface);
        checkSettingsButtonErase(GetDlgItem(window,IDOK),theme.surface);
        LOGFONTW bodyFont{};
        auto font=reinterpret_cast<HFONT>(SendMessageW(startup,WM_GETFONT,0,0));
        check(GetObjectW(font,sizeof(bodyFont),&bodyFont)>0 &&
            -bodyFont.lfHeight==dpiScale(window,uiBodySize),"settings uses the compact body font at the active DPI");
        check(SendMessageW(startup,BM_GETCHECK,0,0)==BST_UNCHECKED,"existing startup setting loads into its switch");
        if (cancel) {
            SendMessageW(shortcuts,BM_CLICK,0,0);
            checkSettingsScrollbar(window,theme);
            SendMessageW(general,BM_CLICK,0,0);
            SendMessageW(startup,BM_CLICK,0,0);
            SendMessageW(window,WM_COMMAND,IDCANCEL,0);
            return;
        }
        settingsPreview(window,preview);
        SendMessageW(capture,BM_CLICK,0,0);
        auto history=settingsControl(window,L"Edit",L"37");
        auto folder=settingsControl(window,L"Edit",target.c_str());
        check(history && folder,"legacy screenshot settings load into fields");
        auto rate=settingsControl(window,L"ComboBox",L"10 FPS（默认）");
        check(rate && SendMessageW(rate,CB_GETCOUNT,0,0)==2 &&
            SendMessageW(rate,CB_FINDSTRINGEXACT,static_cast<WPARAM>(-1),reinterpret_cast<LPARAM>(L"15 FPS"))==1,
            "GIF recording offers 10 FPS by default and 15 FPS as an option");
        SendMessageW(rate,CB_SETCURSEL,1,0);
        SendMessageW(history,WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"999"));
        SendMessageW(window,WM_COMMAND,IDOK,0);
        check(IsWindowVisible(window) && GetFocus()==history,"invalid values keep settings open at the field");
        SetWindowTextW(history,L"48");
        auto newFolder=target.parent_path()/L"快速保存";
        SetWindowTextW(folder,newFolder.c_str());
        SendMessageW(pins,BM_CLICK,0,0);
        auto size=settingsControl(window,L"Edit",L"16");
        auto paper=settingsControl(window,L"ComboBox",L"浅色");
        check(size && paper && SendMessageW(paper,CB_GETCOUNT,0,0)==3,
            "the pin settings offer a font size and three backgrounds");
        SetWindowTextW(size,L"20");
        SendMessageW(paper,CB_SETCURSEL,static_cast<int>(Options::TextPinBackground::Dark),0);
        SendMessageW(shortcuts,BM_CLICK,0,0);
        checkSettingsScrollbar(window,theme);
        auto hotkey=settingsControl(window,L"Edit",L"F1");
        check(hotkey!=nullptr,"global shortcut can be recorded without editing the config file");
        SetFocus(hotkey);
        controlKey(hotkey,VK_F8);
        const auto recorded=fieldValue(hotkey);
        if (recorded!=L"Ctrl+F8")
            throw std::runtime_error("the key recorder captured "+utf8(recorded)+" instead of Ctrl+F8");
        auto paste=settingsControl(window,L"Edit",L"F3");
        auto clear=GetWindow(paste,GW_HWNDNEXT);
        check(clear && fieldValue(clear)==L"清除","shortcuts can be disabled with one click");
        SendMessageW(clear,BM_CLICK,0,0);
        check(fieldValue(paste).empty(),"Clear removes the shortcut");
        SendMessageW(window,WM_COMMAND,IDOK,0);
    }
    void run(App& app) {
        light=app.opts.lightUi();
        running=this;
        const auto hook=SetWindowsHookExW(WH_CALLWNDPROCRET,initialPaint,nullptr,GetCurrentThreadId());
        check(hook!=nullptr,"observe the initial settings paint");
        auto id=SetTimer(nullptr,0,40,timer);
        check(id!=0,"run the settings dialog interaction");
        app.execute({L"open-preferences"});
        KillTimer(nullptr,id);
        UnhookWindowsHookEx(hook);
        running=nullptr;
        check(failure.empty(),failure.c_str());
        check(checked,"the settings dialog was exercised");
    }
};

void checkSettings(const fs::path& profile,const fs::path& preview) {
    auto data=profile/L"settings";
    auto file=data/L"settings.ini";
    auto originalFolder=data/L"Legacy quick save";
    std::wstring legacy=L"quick-folder="+originalFolder.wstring()+L"\r\nhistory=37\r\nrecover=4\r\n"
        L"follow-theme=0\r\ntray-icon=outline\r\ntray-left=snip --last -o clipboard\r\npalette=#134567;#89ABCD\r\n"
        L"global.create-group Notes=Alt+F9\r\nocr-language=zh-Hans\r\n";
    check(writeText(file,legacy),"create a legacy-format settings profile");
    App app(GetModuleHandleW(nullptr),data,true);
    check(app.initialize(false),"load the old settings profile");
    check(app.opts.appearance==Options::Appearance::Porcelain && app.opts.lightUi(),
        "legacy profiles open with porcelain even if Windows uses a dark theme");
    check(app.opts.textPinFontSize==defaultTextCardFontSize &&
        app.opts.textPinBackground==Options::TextPinBackground::Light,"old profiles use the default text pin style");
    app.opts.appearance=Options::Appearance::Graphite;
    SettingsCheck cancel{originalFolder,preview,true};
    cancel.run(app);
    check(readText(file)==legacy && !app.opts.openOnStart,"Cancel discards edits without rewriting settings");
    app.opts.appearance=Options::Appearance::Porcelain;
    SettingsCheck save{originalFolder,preview,false};
    save.run(app);
    Options reloaded;
    reloaded.load(readText(file));
    check(reloaded.appearance==Options::Appearance::Porcelain,"save the new appearance with existing preferences");
    check(app.opts.historyLimit==48 && reloaded.historyLimit==48 && reloaded.quickFolder==data/L"快速保存",
        "edited values apply immediately and survive reload");
    check(app.opts.gifFps()==15 && reloaded.gifFps()==15,"GIF frame rate applies and survives reload");
    Options invalidRate;
    invalidRate.load(L"gif-fps=12\r\n");
    check(invalidRate.gifFps()==10,"unsupported GIF rates use the default on startup");
    check(app.opts.textPinFontSize==20 && app.opts.textPinBackground==Options::TextPinBackground::Dark &&
        reloaded.textPinFontSize==20 && reloaded.textPinBackground==Options::TextPinBackground::Dark,
        "text pin size and background apply and survive reload");
    check(reloaded.global.at(L"snip")==L"Ctrl+F8" && reloaded.global.at(L"paste").empty(),
        "recorded and disabled shortcuts are persisted");
    check(reloaded.outlineIcon && reloaded.recoverLimit==4 && reloaded.ocrLanguage==L"zh-Hans" &&
        reloaded.palette==std::vector<Pixel>{solid(19,69,103),solid(137,171,205)} &&
        reloaded.trayLeft==L"snip --last -o clipboard" && reloaded.global.at(L"create-group Notes")==L"Alt+F9",
        "existing values, palettes and custom commands survive the graphical editor");
    std::cout<<"Settings categories, themed scrolling, validation, shortcut recording, save, cancel and legacy compatibility passed.\n";
}

void savePinPreview(const Image& active,const Image& inactive,Pixel background,const fs::path& preview,
    std::wstring_view leftLabel=L"选中",std::wstring_view rightLabel=L"未选中") {
    Image sheet(active.width()*2+108,active.height()+84);
    sheet.fill(background);
    const Pt left{30,26},right{active.width()+78,26};
    sheet.copy(active,active.bounds(),left);
    sheet.copy(inactive,inactive.bounds(),right);
    auto font=uiFont(16,FW_SEMIBOLD);
    auto old=SelectObject(sheet.dc(),font);
    auto label=[&](Pt at,std::wstring_view value) {
        text(sheet.dc(),{at.x,active.height()+34,active.width(),31},value,RGB(228,236,239),
            DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    };
    label(left,leftLabel);
    label(right,rightLabel);
    SelectObject(sheet.dc(),old);
    DeleteObject(font);
    sheet.opaque();
    check(saveImage(sheet,preview),"save selected and unselected pin previews");
}

void checkTextPinStyle(App& app,Pt position,const fs::path& preview) {
    auto shortCard=textCard(L"短文本");
    auto multiline=textCard(L"第一行文字\r\n第二行文字");
    auto wrapped=textCard(std::wstring(160,L'W'));
    check(shortCard && shortCard->width()<110 && shortCard->height()<54,"short clipboard text fits a compact card");
    check(multiline && multiline->height()>shortCard->height(),"line breaks increase the card height");
    check(wrapped && wrapped->width()<=584 && wrapped->height()>multiline->height(),"long text wraps within the card");

    Pin note(app);
    note.original=L"当前内容已贴过或剪贴板";
    note.location=position;
    check(note.show(true),"show a text pin rendered for its monitor");
    check(note.image!=nullptr,"render a clipboard note");
    const UINT dpi=GetDpiForWindow(note.window());
    auto expected=textCard(note.original,{},app.opts.textPinStyle(dpi));
    check(expected && note.image->width()==expected->width() && note.image->height()==expected->height(),
        "pin creation uses the actual window DPI");
    const auto paper=note.image->at(0,0);
    check(paper==solid(250,250,251) && note.image->at(0,note.image->height()/2)==paper,
        "the text card has an even paper surface");
    auto inner=note.geometry(),outer=windowBox(note.window(),true);
    Pt inset{inner.x-outer.x,inner.y-outer.y};
    Pt edge{inset.x+inner.w/2,inset.y-1};
    constexpr Pixel desktopColor=solid(24,25,27);
    auto inactive=render(note.window(),desktopColor);
    SendMessageW(note.window(),WM_ACTIVATE,WA_CLICKACTIVE,0);
    auto active=render(note.window(),desktopColor);
    auto focusedEdge=active->at(edge.x,edge.y);
    auto shadow=active->at(edge.x,inset.y-std::min(3,inset.y));
    check(focusedEdge!=inactive->at(edge.x,edge.y) && (focusedEdge&255)<190,
        "the selected text pin uses a muted edge");
    check(std::abs(static_cast<int>(shadow&255)-static_cast<int>((shadow>>16)&255))<12,
        "the text pin has a neutral shadow");
    check(active->at(inset.x,inset.y)==paper,"the border sits outside the exported note");

    Options options;
    auto originalSize=textCard(note.original,{},options.textPinStyle(96));
    auto highDpi=options.textPinStyle(192);
    auto enlarged=textCard(note.original,{},highDpi);
    check(enlarged && originalSize && enlarged->height()*10>=originalSize->height()*18 &&
        enlarged->width()*10>=originalSize->width()*18,"200% scales both glyphs and padding");
    auto constrained=highDpi;
    constrained.maxWidth=420;
    constrained.maxHeight=210;
    auto bounded=textCard(std::wstring(400,L'W'),{},constrained);
    check(bounded && bounded->width()<=constrained.maxWidth && bounded->height()<=constrained.maxHeight,
        "long notes wrap within the available screen area");

    options.textPinBackground=Options::TextPinBackground::Theme;
    options.appearance=Options::Appearance::Graphite;
    auto dark=textCard(note.original,{},options.textPinStyle(192));
    check(dark && dark->at(0,0)==solid(37,40,50) && dark->width()==enlarged->width() &&
        dark->height()==enlarged->height(),"the dark theme changes the fill without changing text layout");
    note.replace(enlarged,note.original);
    auto lightPreview=render(note.window(),desktopColor);
    note.replace(dark,note.original);
    auto darkPreview=render(note.window(),desktopColor);
    savePinPreview(*lightPreview,*darkPreview,desktopColor,preview,L"浅色 · 200%",L"深色 · 200%");
    std::cout<<"Text pin DPI at creation: "<<dpi<<". 200% sizing and background checks passed.\n";
}

void checkPinEdges(const fs::path& profile,const fs::path& preview) {
    App app(GetModuleHandleW(nullptr),profile,true);
    app.once();
    check(app.initialize(false),"initialize pin test app");
    Pin pin(app);
    constexpr Pixel background=solid(24,25,27),content=solid(26,29,31);
    pin.image=std::make_shared<Image>(284,210);
    pin.image->fill(content);
    auto at=center(monitorAt(cursor(),true));
    pin.location=at-Pt{142,105};
    check(pin.show() && IsWindowVisible(pin.window()),"show an always-on-top pin");
    check((GetWindowLongPtrW(pin.window(),GWL_EXSTYLE)&WS_EX_TOPMOST)!=0,"pin is actually topmost");
    auto inner=pin.geometry(),outer=windowBox(pin.window(),true);
    check(inner.x==pin.location.x && inner.y==pin.location.y &&
        inner.w==284 && inner.h==210 && encloses(outer,inner),"glow preserves image geometry");
    Pt inset{inner.x-outer.x,inner.y-outer.y};
    check(inset.x>=7 && inset.y>=7,"glow extends outside the image");
    Pt edge{inset.x+inner.w/2,inset.y-1};
    auto inactive=render(pin.window(),background);
    auto whiteEdge=inactive->at(edge.x,edge.y);
    check(((whiteEdge>>16)&255)>170 && std::abs(static_cast<int>((whiteEdge>>16)&255)-static_cast<int>(whiteEdge&255))<=2,
        "unselected pin has a crisp white inner rim on dark desktops");
    auto inactiveOnWhite=render(pin.window(),solid(255,255,255));
    auto outerLine=inactiveOnWhite->at(edge.x,edge.y-std::max(1,dpiScale(pin.window(),1)));
    check(((outerLine>>16)&255)<200,"unselected pin remains visible on pure white desktops via dark outer hairline");

    SendMessageW(pin.window(),WM_ACTIVATE,WA_CLICKACTIVE,0);
    auto active=render(pin.window(),background);
    auto blueEdge=active->at(edge.x,edge.y);
    auto blueGlow=active->at(edge.x,edge.y-5);
    check((blueEdge&255)>200 && (blueEdge&255)>((blueEdge>>16)&255)+100,"clicked pin has a bright blue rim");
    check((blueGlow&255)>(background&255) && (blueGlow&255)<(blueEdge&255),"blue glow fades outside the rim");
    check(active->at(inset.x,inset.y)==content && pin.picture()->at(0,0)==content &&
        pin.picture()->width()==inner.w && pin.picture()->height()==inner.h,"pin effects preserve original pixels for exports");

    pin.setSelected(true);
    SendMessageW(pin.window(),WM_ACTIVATE,WA_INACTIVE,0);
    check(render(pin.window(),background)->at(edge.x,edge.y)==blueEdge,"multi-selected pin stays highlighted");
    pin.setSelected(false);
    check(render(pin.window(),background)->at(edge.x,edge.y)==whiteEdge,"deselecting restores the white edge");
    pin.position(pin.location+Pt{13,9});
    inner=pin.geometry();
    outer=windowBox(pin.window(),true);
    check(inner.x-outer.x==inset.x && inner.y-outer.y==inset.y,"moving keeps the glow aligned to the image");

    savePinPreview(*active,*inactive,background,preview);
    checkTextPinStyle(app,at,preview.parent_path()/L"QuickFrame-text-pin.png");
}

void checkAnnotationModel() {
    Canvas stamps;
    for (int n=1;n<=3;++n) {
        check(stamps.nextNumber()==n,"numbering starts at one and advances on each stamp");
        stamps.add({Tool::Number,{},{{10*n,20}},std::to_wstring(n)});
    }
    stamps.erase(1);
    check(stamps.nextNumber()==4,"removing a middle stamp does not reuse an existing number");
    stamps.erase(1);
    check(stamps.nextNumber()==2,"the last remaining stamp determines the next number");

    Image source(72,36);
    for (int x=0;x<source.width();++x)
        fillRect(source.dc(),{x,0,1,source.height()},x%2 ? RGB(22,28,32) : RGB(210,218,222));
    source.opaque();
    Canvas mosaic;
    Style style;
    style.width=defaultMosaicSize/2;
    mosaic.add({Tool::Pixelate,style,{{0,0},{72,36}},L""});
    auto masked=mosaic.render(source,source.bounds(),source.bounds());
    check(style.effectSize()==16 && masked && masked->at(2,12)==masked->at(15,12) && masked->at(2,12)!=source.at(2,12),
        "the default mosaic merges small strokes into a single block");

    Image page(410,312);
    auto paper=solid(247,247,247);
    page.fill(paper);
    Style italic;
    italic.fontSize=85;
    italic.italic=italic.bold=italic.textOutline=italic.textBackground=true;
    Mark rotated{Tool::Text,italic,{{96,92},{304,198}},L"fWfj",-25.f};
    Canvas outlined;
    outlined.add(rotated);
    auto label=outlined.render(page,page.bounds(),page.bounds());
    check(label && hasColor(*label,page.bounds(),italic.color),"the turned outlined text has visible glyphs");
    auto field=rotated.bounds().pad(2);
    for (int y=0;y<page.height();++y) for (int x=0;x<page.width();++x) {
        if (!field.has(rotatePoint({x,y},center(rotated.bounds()),-rotated.angle)))
            check(label->at(x,y)==paper,"italic ink, outline and background stay inside the rotated text box");
    }
}

void checkControlCapture(const fs::path& profile) {
    const auto instance=GetModuleHandleW(nullptr);
    App app(instance,profile,true);
    check(app.initialize(false),"initialize control capture app");
    app.opts.showMagnifier=false;
    const auto monitor=monitorAt(cursor(),true);
    const Box source{monitor.x+(monitor.w-368)/2,monitor.y+(monitor.h-228)/2,368,228};
    auto window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,L"STATIC",L"QuickFrame test controls",
        WS_POPUP|WS_VISIBLE|WS_CLIPCHILDREN|SS_WHITERECT,source.x,source.y,source.w,source.h,
        nullptr,nullptr,instance,nullptr);
    check(window!=nullptr,"create control capture source window");
    std::unique_ptr<std::remove_pointer_t<HWND>,decltype(&DestroyWindow)> closeWindow(window,DestroyWindow);
    auto list=CreateWindowExW(0,L"LISTBOX",nullptr,WS_CHILD|WS_VISIBLE|LBS_NOTIFY,
        24,26,320,174,window,nullptr,instance,nullptr);
    check(list!=nullptr,"create list with windowless items");
    for (int i=0;i<100;++i) {
        auto label=L"Test item "+std::to_wstring(i);
        check(SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()))>=0,"populate the list");
    }
    SendMessageW(list,LB_SETTOPINDEX,70,0);
    UpdateWindow(window);
    UpdateWindow(list);
    DwmFlush();
    const auto screen=desktop();
    const Pt origin{-screen.x,-screen.y};
    auto item=[&](int index) {
        RECT bounds{};
        check(SendMessageW(list,LB_GETITEMRECT,index,reinterpret_cast<LPARAM>(&bounds))!=LB_ERR,"get list item bounds");
        MapWindowPoints(list,nullptr,reinterpret_cast<POINT*>(&bounds),2);
        return rect(bounds).moved(origin);
    };
    const auto first=item(71),second=item(72);
    Request job;
    job.send=Send::File;
    job.path=profile/L"list-item.png";
    app.start(job);
    auto view=findCapture();
    check(view!=nullptr,"open screenshot overlay for list capture");
    auto outlined=[&](Box area) {
        auto preview=render(view);
        const auto focus=uiPixel(hudSelection);
        return preview->at(area.x+area.w/2,area.y)==focus && preview->at(area.x,area.y+area.h/2)==focus;
    };
    auto waitForHover=[&](Box bounds,const char* name) {
        const auto deadline=GetTickCount64()+2200;
        MSG msg{};
        do {
            if (PeekMessageW(&msg,view,WM_TIMER,WM_TIMER,PM_REMOVE)) DispatchMessageW(&msg);
            if (PeekMessageW(&msg,app.host(),elementMessage,elementMessage,PM_REMOVE)) {
                DispatchMessageW(&msg);
                if (outlined(bounds)) return;
            }
            Sleep(5);
        } while (GetTickCount64()<deadline);
        check(false,name);
    };

    mouse(view,WM_MOUSEMOVE,center(first));
    waitForHover(first,"hover identifies a visible windowless item in a scrolled list");
    const auto nudged=center(first)+Pt{1,0};
    mouse(view,WM_MOUSEMOVE,nudged);
    check(outlined(first),"subtle pointer movement keeps the current item highlighted");
    SendMessageW(view,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),0);
    check(outlined(windowBox(list,true).moved(origin)),"scroll down selects the enclosing list");
    SendMessageW(view,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
    check(outlined(first),"scroll up returns to the item");
    SendMessageW(view,WM_KEYDOWN,VK_TAB,0);
    check(outlined(source.moved(origin)),"Tab switches to the whole window");
    SendMessageW(view,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
    check(outlined(source.moved(origin)),"wheel ignores the previous item in whole-window mode");
    SendMessageW(view,WM_KEYDOWN,VK_TAB,0);
    mouse(view,WM_MOUSEMOVE,center(second));
    waitForHover(second,"moving to a different item updates the hover selection");
    click(view,center(second));
    const auto saved=decode(job.path);
    const auto expected=second.moved({screen.x,screen.y});
    const auto area=app.lastArea();
    check(saved && saved->width()==expected.w && saved->height()==expected.h && area.x==expected.x && area.y==expected.y,
        "click exports precisely the highlighted list item");
    std::cout<<"Windowless list items, stable hover, scrollable ancestors, Tab and click capture passed.\n";
    MSG message{};
    while (PeekMessageW(&message,app.host(),WM_APP,0xbfff,PM_REMOVE)) DispatchMessageW(&message);
    check(!findCapture(),"finish the list capture before opening a new one");

    ShowWindow(list,SW_HIDE);
    auto px=[dpi=dpiAt(center(source))](int n) { return dpiScale(dpi,n); };
    check(SetWindowPos(window,nullptr,monitor.x+(monitor.w-px(368))/2,monitor.y+(monitor.h-px(228))/2,
        px(368),px(228),SWP_NOZORDER|SWP_NOACTIVATE),"size the sidebar fixture for the display DPI");
    auto sidebar=CreateWindowExW(0,L"STATIC",nullptr,WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|SS_WHITERECT,
        px(14),px(15),px(272),px(195),window,nullptr,instance,nullptr);
    check(sidebar!=nullptr,"create a sidebar with full-width navigation buttons");
    std::array<Box,4> rows;
    const wchar_t* labels[]={L"New chat",L"Tasks",L"Sites",L"More"};
    for (int i=0;i<4;++i) {
        auto button=CreateWindowExW(0,L"BUTTON",labels[i],WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON|BS_LEFT,
            px(12),px(12+37*i),px(244),px(34),sidebar,nullptr,instance,nullptr);
        check(button!=nullptr,"add a navigation row with a short left-aligned label");
        rows[i]=windowBox(button,true).moved(origin);
        UpdateWindow(button);
    }
    auto confirm=CreateWindowExW(0,L"BUTTON",L"OK",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,
        px(291),px(24),px(61),px(32),window,nullptr,instance,nullptr);
    check(confirm!=nullptr,"add a compact action outside the navigation group");
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
    DwmFlush();

    const auto group=together(rows.front(),rows.back());
    const auto row=rows[1];
    const Pt blank{row.right()-px(32),center(row).y};
    const Pt label{row.x+px(18),blank.y};
    const Pt gap{blank.x,row.bottom()+1};
    job.path=profile/L"navigation-group.png";
    app.start(job);
    view=findCapture();
    check(view && IsWindowVisible(view),"open screenshot overlay for navigation capture");
    mouse(view,WM_MOUSEMOVE,blank);
    waitForHover(group,"blank row space defaults to the contiguous navigation group");
    mouse(view,WM_MOUSEMOVE,label);
    waitForHover(row,"pointing near the label defaults back to the row");
    mouse(view,WM_MOUSEMOVE,blank);
    waitForHover(group,"moving horizontally to blank space returns to the group");
    SendMessageW(view,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),0);
    check(outlined(windowBox(sidebar,true).moved(origin)),"scroll down expands to the sidebar");
    SendMessageW(view,WM_MOUSEWHEEL,MAKEWPARAM(0,2*WHEEL_DELTA),0);
    check(outlined(row),"scroll up through the group reaches the row from blank space");
    mouse(view,WM_MOUSEMOVE,blank+Pt{1,0});
    waitForHover(row,"a tiny pointer move preserves the manually chosen row");
    mouse(view,WM_MOUSEMOVE,gap);
    waitForHover(group,"the gap between two navigation rows stays inside the group");
    auto compact=windowBox(confirm,true).moved(origin);
    mouse(view,WM_MOUSEMOVE,center(compact));
    waitForHover(compact,"a compact standalone button keeps its own selection");
    mouse(view,WM_MOUSEMOVE,blank);
    waitForHover(group,"re-entering the sidebar restores its automatic selection");
    click(view,blank);
    auto groupImage=decode(job.path);
    const auto groupArea=app.lastArea();
    check(groupImage && groupImage->width()==group.w && groupImage->height()==group.h &&
        groupArea.x==group.x+screen.x && groupArea.y==group.y+screen.y,"click exports the exact highlighted navigation group");
    std::cout<<"Navigation whitespace, labels, gaps, wheel override and exact group export passed.\n";
}

void checkEditor(const fs::path& profile,const fs::path& preview) {
    App app(GetModuleHandleW(nullptr),profile,true);
    app.once();
    check(app.initialize(false),"initialize isolated app");
    auto exportFile=profile/L"toolbar-export.png";
    Request job;
    job.which=Which::Transparent;
    job.path=exportFile;
    job.holds=true;
    app.start(job);
    HWND view=findCapture();
    check(view && IsWindowVisible(view),"open whiteboard capture");
    auto px=[view](int value) { return dpiScale(view,value); };
    const auto screen=desktop();
    const auto monitor=monitorAt(cursor(),true).moved({-screen.x,-screen.y});
    check(monitor.w>=px(600) && monitor.h>=px(370),"test display has room for the toolbar");
    Box selection={monitor.x+monitor.w/2,monitor.y+monitor.h/4,std::min(px(355),monitor.w/3),px(150)};
    const Pt topLeft{selection.x,selection.y};
    const Pt bottomRight{selection.right(),selection.bottom()};

    // A right click leaves the default pen, then another clears the whiteboard selection.
    mouse(view,WM_RBUTTONUP,topLeft);
    mouse(view,WM_RBUTTONUP,topLeft);
    const Pixel toolbarFill=uiPixel(hudSurface),focus=uiPixel(hudAccent);
    auto toolbarTop=[&] { return selection.bottom()+px(captureToolbarGap); };
    auto toolbarRow=[&] { return toolbarTop()+px(captureToolbarHeight)/2; };
    mouse(view,WM_LBUTTONDOWN,topLeft);
    mouse(view,WM_MOUSEMOVE,bottomRight);
    {
        auto during=render(view);
        check(!colorRow(*during,toolbarRow(),toolbarFill),"no toolbar during region drag");
    }
    mouse(view,WM_LBUTTONUP,bottomRight);
    auto after=render(view);
    auto row=colorRow(*after,toolbarRow(),toolbarFill);
    constexpr int toolbarWidth=16*28+3*8+8;
    check(row && std::abs(row->w-px(toolbarWidth))<=px(4) && std::abs(row->right()-selection.right())<=px(4),
        "the streamlined Leica viewfinder toolbar sits below the selection");
    check(hasColor(*after,{row->x+px(272),toolbarRow()-px(7),px(28),px(14)},uiPixel(hudInk)),
        "text extraction uses the monochrome viewfinder icon");
    auto badge=placeSizeBadge(selection,monitor,px(115),px(captureSizeBadgeHeight),px(6));
    check(hasColor(*after,badge,uiPixel(hudInk)),"dark optical size badge sits above the selection");
    int midX=selection.x+selection.w/2,midY=selection.y+selection.h/2;
    const Pt handles[]={{selection.x,selection.y},{midX,selection.y},{selection.right()-1,selection.y},
        {selection.x,midY},{selection.right()-1,midY},{selection.x,selection.bottom()-1},
        {midX,selection.bottom()-1},{selection.right()-1,selection.bottom()-1}};
    for (auto handle:handles)
        check(after->at(handle.x,handle.y)==uiPixel(hudSurface) &&
            hasColor(*after,{handle.x-px(5),handle.y-px(5),px(10),px(10)},uiPixel(hudSelection)),
            "eight circular Leica reticle handles with white rings and obsidian cores");
    after.reset();

    SendMessageW(view,WM_KEYDOWN,VK_SPACE,0);
    check(!colorRow(*render(view),toolbarRow(),toolbarFill),"Space hides the toolbar");
    SendMessageW(view,WM_KEYDOWN,VK_SPACE,0);
    check(colorRow(*render(view),toolbarRow(),toolbarFill).has_value(),"Space restores the toolbar");

    click(view,{row->x+px(158),toolbarRow()});
    click(view,center(selection));
    check(FindWindowExW(view,nullptr,L"Edit",nullptr)!=nullptr,"place an empty text box before any annotations");
    auto undoIcon=Box{row->x+px(213),toolbarRow()-px(9),px(18),px(18)};
    check(hasColor(*render(view),undoIcon,uiPixel(hudInk)),"Undo is available as soon as a text box is placed");
    click(view,{row->x+px(222),toolbarRow()});
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr),"Undo removes an untyped text box");

    click(view,{row->x+px(18),toolbarRow()});
    auto optionsTop=[&] { return toolbarTop()+px(captureToolbarHeight)+px(captureOptionsGap); };
    auto optionsRow=[&] { return optionsTop()+px(captureOptionsHeight)/2; };
    auto green=app.opts.palette[2];
    auto swatch=colorRow(*render(view),optionsRow(),green);
    check(swatch.has_value(),"the shape toolbar exposes a selectable color palette");
    click(view,center(*swatch));
    Box mark={selection.x+selection.w/6,selection.y+selection.h/4,selection.w*2/3,selection.h/2};
    drag(view,{mark.x,mark.y},{mark.right(),mark.bottom()});
    check(hasColor(*render(view),mark.pad(4),green),"rectangle uses the color selected in the options row");
    click(view,{row->x+px(222),toolbarRow()});
    check(!hasColor(*render(view),mark.pad(4),green),"Undo button removes the annotation");
    click(view,{row->x+px(250),toolbarRow()});
    check(hasColor(*render(view),mark.pad(4),green),"Redo button restores the annotation");

    drag(view,{midX,selection.bottom()},{midX,selection.bottom()+px(31)});
    selection.h+=px(31);
    auto final=render(view);
    auto moved=colorRow(*final,toolbarRow(),toolbarFill);
    check(moved.has_value(),"resize handle moves the toolbar with the new bottom edge");
    Box bar={moved->x,toolbarTop(),moved->w,px(captureToolbarHeight)};
    check(hasColor(*final,{bar.x+px(300),toolbarRow()-px(8),px(28),px(16)},uiPixel(hudInk)) &&
        hasColor(*final,{bar.x+px(448),toolbarRow()-px(8),px(28),px(16)},uiPixel(hudInk)),
        "the viewfinder toolbar keeps monochrome GIF and rightmost Copy separated from Close");

    click(view,{moved->x+px(158),toolbarRow()});
    Pt textAt{selection.x+selection.w/4,selection.y+selection.h/3};
    auto undoText=Pt{moved->x+px(222),toolbarRow()};
    click(view,textAt);
    click(view,undoText);
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr) && hasColor(*render(view),mark.pad(4),green),
        "undoing an empty box preserves the previous rectangle");
    click(view,textAt);
    auto edit=FindWindowExW(view,nullptr,L"Edit",nullptr);
    check(edit!=nullptr,"start a new text draft to cancel");
    typeText(edit,L"待取消");
    auto fieldBox=[&] { return windowBox(edit,true).moved({-screen.x,-screen.y}); };
    SendMessageW(edit,WM_KEYDOWN,VK_ESCAPE,0);
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr) && IsWindowVisible(view),
        "Esc cancels a new draft without exiting capture");
    click(view,textAt);
    edit=FindWindowExW(view,nullptr,L"Edit",nullptr);
    check(edit && IsWindowVisible(edit) && GetAncestor(edit,GA_ROOT)==view,"Text opens a child editor inside the screenshot");
    typeText(edit,L"文字直接输入\rQuickFrame");
    check(fieldValue(edit)==L"文字直接输入\r\nQuickFrame","native inline editor accepts Chinese and line breaks");
    const auto typedField=fieldBox();
    const auto typedBorder=Pt{typedField.x-1,center(typedField).y};
    const Pt draftDelta{px(21),px(12)};
    SendMessageW(edit,EM_SETSEL,1,4);
    drag(view,typedBorder,typedBorder+draftDelta);
    const auto translated=fieldBox();
    const auto highlight=SendMessageW(edit,EM_GETSEL,0,0);
    check(translated.x==typedField.x+draftDelta.x && translated.y==typedField.y+draftDelta.y &&
        translated.w==typedField.w && translated.h==typedField.h && GetFocus()==edit &&
        LOWORD(highlight)==1 && HIWORD(highlight)==4 && fieldValue(edit)==L"文字直接输入\r\nQuickFrame",
        "dragging the typed draft border moves the native field and preserves text selection and focus");
    drag(view,typedBorder+draftDelta,typedBorder);
    auto formatRow=colorRow(*render(view),optionsRow(),toolbarFill);
    check(formatRow.has_value(),"text formatting is available during inline editing");
    click(view,{formatRow->x+px(18),optionsRow()});
    LOGFONTW face{};
    auto font=reinterpret_cast<HFONT>(SendMessageW(edit,WM_GETFONT,0,0));
    check(GetObjectW(font,sizeof(face),&face) && face.lfWeight==FW_BOLD &&
        fieldValue(edit)==L"文字直接输入\r\nQuickFrame","Bold updates the live editor and keeps its draft");
    int oldHeight=face.lfHeight;
    drag(view,{formatRow->x+px(251),optionsRow()},{formatRow->x+px(257),optionsRow()});
    font=reinterpret_cast<HFONT>(SendMessageW(edit,WM_GETFONT,0,0));
    check(GetObjectW(font,sizeof(face),&face) && face.lfHeight<oldHeight &&
        fieldValue(edit)==L"文字直接输入\r\nQuickFrame","the size slider updates the live font without replacing the editor");
    oldHeight=face.lfHeight;
    for (int y:{-1,1}) for (int x:{-1,1}) {
        auto dragField=fieldBox();
        auto handle=Pt{x<0 ? dragField.x-px(11) : dragField.right()+px(11),y<0 ? dragField.y : dragField.bottom()-1};
        drag(view,handle,handle+Pt{8*x,8*y});
        font=reinterpret_cast<HFONT>(SendMessageW(edit,WM_GETFONT,0,0));
        check(GetObjectW(font,sizeof(face),&face) && face.lfHeight==oldHeight-4 &&
            fieldValue(edit)==L"文字直接输入\r\nQuickFrame","all four resize corners change the font size in place");
        auto resized=fieldBox();
        check((x<0 ? resized.right()==dragField.right() : resized.x==dragField.x) &&
            (y<0 ? resized.bottom()==dragField.bottom() : resized.y==dragField.y),"font resizing anchors the opposite corner");
        oldHeight=face.lfHeight;
    }
    textAt=center(fieldBox());
    click(view,undoText);
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr) && hasColor(*render(view),mark.pad(4),green),
        "Undo removes the active typed draft as a single annotation");
    controlKey(view,'Y');

    click(view,{moved->x+px(186),toolbarRow()});
    auto eraseRow=colorRow(*render(view),optionsRow(),toolbarFill);
    check(eraseRow.has_value(),"eraser exposes point and area modes");
    click(view,{eraseRow->x+px(78),optionsRow()});
    drag(view,{selection.x+px(15),selection.y+px(15)},{selection.right()-px(15),selection.bottom()-px(15)});
    check(!hasColor(*render(view),mark.pad(4),green),"area eraser removes the selected annotations");
    click(view,undoText);
    check(hasColor(*render(view),mark.pad(4),green),"one Undo restores a whole area erase");

    // Select Number from the unified Shapes sub-options bar and pick red
    click(view,{moved->x+px(18),toolbarRow()});
    auto shapeRow=colorRow(*render(view),optionsRow(),toolbarFill);
    check(shapeRow.has_value(),"shapes exposes Rectangle, RoundBox, Ellipse and Number");
    click(view,{shapeRow->x+px(98),optionsRow()});
    auto redSwatch=colorRow(*render(view),optionsRow(),app.opts.palette.front());
    check(redSwatch.has_value(),"number tool exposes the color palette");
    click(view,center(*redSwatch));
    auto numberAt=Pt{selection.x+selection.w*3/4,selection.y+px(26)};
    auto nextAt=numberAt+Pt{std::max(45,px(32)),0};
    click(view,numberAt);
    click(view,nextAt);
    const auto numbered=render(view);
    check(hasColor(*numbered,{numberAt.x-10,numberAt.y-10,20,20},app.opts.palette.front()) &&
        hasColor(*numbered,{nextAt.x-10,nextAt.y-10,20,20},app.opts.palette.front()),
        "clicking twice with the Number button selected places two stamps");
    check(numbered->at(numberAt.x-18,numberAt.y)==app.opts.palette.front() &&
        numbered->at(numberAt.x+18,numberAt.y)==app.opts.palette.front(),"the default number stamp is visibly larger");

    // Clicking the active shape/number button toggles cleanly back to Select mode
    click(view,{moved->x+px(18),toolbarRow()});
    const auto liveArea=selection.pad(-px(10));
    auto verifyMove=[&](Pt from,Pt step,const char* message) {
        mouse(view,WM_LBUTTONDOWN,from);
        UpdateWindow(view);
        mouse(view,WM_MOUSEMOVE,from+step);
        UpdateWindow(view);
        checkLiveDrag(view,liveArea,message);
        auto end=from+step+step;
        mouse(view,WM_MOUSEMOVE,end);
        UpdateWindow(view);
        checkLiveDrag(view,liveArea,message);
        mouse(view,WM_LBUTTONUP,end);
        click(view,undoText);
    };
    verifyMove(numberAt,{-px(28),px(15)},"moving a number clears all previous focus edges");
    verifyMove({mark.right()-px(11),mark.bottom()-px(11)},{px(9),px(8)},"moving a rectangle clears all previous focus edges");
    mouse(view,WM_LBUTTONDOWN,textAt);
    UpdateWindow(view);
    for (auto offset:{Pt{px(111),-px(18)},Pt{-px(49),px(40)},Pt{px(98),px(40)}}) {
        mouse(view,WM_MOUSEMOVE,textAt+offset);
        checkLiveDrag(view,liveArea,"fast text movement paints the new letters and clears the old ones before release",
            app.opts.palette.front());
    }
    mouse(view,WM_LBUTTONUP,textAt+Pt{px(38),px(22)});
    checkLiveDrag(view,liveArea,"releasing a text drag paints the final position immediately",app.opts.palette.front());
    click(view,undoText);
    mouse(view,WM_LBUTTONDBLCLK,textAt);
    edit=FindWindowExW(view,nullptr,L"Edit",nullptr);
    check(edit && fieldValue(edit)==L"文字直接输入\r\nQuickFrame","double-click reopens the existing text in place");
    SetWindowTextW(edit,L"Canceled edit");
    SendMessageW(edit,WM_KEYDOWN,VK_ESCAPE,0);
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr) && IsWindowVisible(view),"Esc cancels an edit and keeps the screenshot open");

    click(view,{moved->x+px(158),toolbarRow()});
    click(view,textAt);
    edit=FindWindowExW(view,nullptr,L"Edit",nullptr);
    check(edit && fieldValue(edit)==L"文字直接输入\r\nQuickFrame","the Text tool reopens the existing text");
    const auto originalField=fieldBox();
    const auto editingBorder=Pt{originalField.x-1,center(originalField).y};
    const Pt editDelta{px(19),px(9)}, markDelta{px(25),px(12)};
    drag(view,editingBorder,editingBorder+editDelta);
    controlKey(edit,VK_RETURN);
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr),"committing a move-only edit closes the native editor");
    const auto committedBorder=editingBorder+editDelta+Pt{px(3),0};
    check(render(view)->at(committedBorder.x,committedBorder.y)==focus,"completed text keeps its movable outline");
    drag(view,committedBorder,committedBorder+markDelta);
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr) &&
        render(view)->at(committedBorder.x+markDelta.x,committedBorder.y+markDelta.y)==focus,
        "dragging the completed outline moves the text without leaving the Text tool");
    checkLiveDrag(view,liveArea,"dragging a completed outline clears the old outline and lettering",app.opts.palette.front());
    click(view,center(originalField)+editDelta+markDelta);
    edit=FindWindowExW(view,nullptr,L"Edit",nullptr);
    check(edit && fieldValue(edit)==L"文字直接输入\r\nQuickFrame" &&
        fieldBox().x==originalField.x+editDelta.x+markDelta.x && fieldBox().y==originalField.y+editDelta.y+markDelta.y,
        "the reopened text preserves its original wording and both moves");
    SendMessageW(edit,WM_KEYDOWN,VK_ESCAPE,0);
    click(view,undoText);
    click(view,undoText);
    click(view,{moved->x+px(158),toolbarRow()});
    mouse(view,WM_LBUTTONDBLCLK,textAt);
    edit=FindWindowExW(view,nullptr,L"Edit",nullptr);
    check(edit && fieldValue(edit)==L"文字直接输入\r\nQuickFrame" &&
        fieldBox().x==originalField.x && fieldBox().y==originalField.y,
        "undo restores both moves and leaves the previous annotation intact");
    auto field=windowBox(edit,true).moved({-screen.x,-screen.y});
    check(encloses(selection,field),"inline editor stays inside the selected pixels");

    final=render(view);
    auto format=colorRow(*final,optionsRow(),toolbarFill);
    check(format.has_value(),"the reopened text mark shows its formatting options");
    auto fullBar=together(bar,{format->x,optionsTop(),format->w,px(captureOptionsHeight)});
    auto previewArea=clip(together(fullBar,selection).pad(px(38)),final->bounds());
    // Compare the native edit's padding with the captured pixels under it.
    std::array<Pixel,8> sourcePixels{};
    for (int i=0;i<static_cast<int>(sourcePixels.size());++i)
        sourcePixels[i]=final->at(field.x+1,field.y+3+i*4);
    int offset=SaveDC(final->dc());
    SetViewportOrgEx(final->dc(),field.x,field.y,nullptr);
    SendMessageW(edit,WM_PRINT,reinterpret_cast<WPARAM>(final->dc()),PRF_CLIENT|PRF_ERASEBKGND);
    RestoreDC(final->dc(),offset);
    final->opaque();
    for (int i=0;i<static_cast<int>(sourcePixels.size());++i)
        check(final->at(field.x+1,field.y+3+i*4)==sourcePixels[i],
            "the editor preserves the screenshot colors behind its text");
    auto pivot=center(field);
    auto rotateGrip=Pt{pivot.x,field.y-px(14)};
    constexpr float turnedDegrees=-30.f;
    auto turnedGrip=rotatePoint(rotateGrip,pivot,turnedDegrees);
    mouse(view,WM_LBUTTONDOWN,rotateGrip);
    UpdateWindow(view);
    for (auto target:{rotatePoint(rotateGrip,pivot,37.f),rotatePoint(rotateGrip,pivot,-55.f),turnedGrip}) {
        mouse(view,WM_MOUSEMOVE,target);
        checkLiveDrag(view,liveArea,"fast rotation clears the previous text and outline before release",app.opts.palette.front());
    }
    mouse(view,WM_LBUTTONUP,turnedGrip);
    auto turnField=fieldBox();
    check(!clip(turnField,selection).valid() && GetFocus()==edit,
        "rotation keeps input focused with the upright edit control off the canvas");
    check(turnField.w==field.w && turnField.h==field.h,"dragging the rotation grip leaves text size unchanged");
    const auto tiltedBorder=rotatePoint({field.x-1,pivot.y},pivot,turnedDegrees);
    const Pt tiltDelta{px(15),px(12)};
    const auto beforeMove=render(view);
    drag(view,tiltedBorder,tiltedBorder+tiltDelta);
    const auto afterMove=render(view);
    const auto textColor=app.opts.palette.front();
    int shiftedInk=0;
    auto textSample=clip(field.pad(px(12)),clip(selection,selection.moved({-tiltDelta.x,-tiltDelta.y})));
    for (int y=textSample.y;y<textSample.bottom();++y) for (int x=textSample.x;x<textSample.right();++x) {
        if (beforeMove->at(x,y)==textColor && beforeMove->at(x+tiltDelta.x,y+tiltDelta.y)!=textColor &&
            afterMove->at(x+tiltDelta.x,y+tiltDelta.y)==textColor) ++shiftedInk;
    }
    check(shiftedInk>=12 && GetFocus()==edit && fieldValue(edit)==L"文字直接输入\r\nQuickFrame",
        "dragging a rotated draft by its tilted edge translates the visible text and keeps focus");
    drag(view,tiltedBorder+tiltDelta,tiltedBorder);
    for (auto delta:{WHEEL_DELTA,WHEEL_DELTA,-WHEEL_DELTA,-WHEEL_DELTA}) {
        SendMessageW(edit,WM_MOUSEWHEEL,MAKEWPARAM(MK_CONTROL,static_cast<WORD>(delta)),0);
        check(!clip(fieldBox(),selection).valid(),"resizing keeps the native editor out of the tilted text frame");
        UpdateWindow(view);
        checkLiveDrag(view,liveArea,"tilted text resizing repaints the old frame without a dark rectangle covering it");
    }
    typeText(edit,L"字");
    check(fieldValue(edit).ends_with(L"字"),"typing remains available while the text is rotated");
    SendMessageW(edit,WM_CHAR,VK_BACK,1);
    check(fieldValue(edit)==L"文字直接输入\r\nQuickFrame","native deletion works while the text is rotated");
    mouse(view,WM_MOUSEMOVE,turnedGrip);
    auto rotated=render(view);
    check(hasColor(*rotated,{turnedGrip.x-px(7),turnedGrip.y-px(7),px(14),px(14)},uiPixel(hudAccentBg)),
        "the visible rotation handle follows the tilted text frame");
    check(saveImage(*rotated->crop(previewArea),preview),"save the rotated text and toolbar preview");
    controlKey(edit,VK_RETURN);
    check(!FindWindowExW(view,nullptr,L"Edit",nullptr),"Ctrl+Enter commits the rotated text");
    mouse(view,WM_LBUTTONDBLCLK,pivot);
    edit=FindWindowExW(view,nullptr,L"Edit",nullptr);
    check(edit && fieldValue(edit)==L"文字直接输入\r\nQuickFrame","double-click reopens the rotated text");
    check(!clip(fieldBox(),selection).valid(),"reopening preserves the text rotation");

    click(view,{moved->x+px(434),toolbarRow()});
    auto saved=decode(exportFile);
    check(saved && saved->width()==selection.w && saved->height()==selection.h,"Save button exports the resized selection");
    check(saved->at(0,0)==0 && hasColor(*saved,mark.moved({-selection.x,-selection.y}).pad(4),green),
        "export retains annotation and excludes the toolbar and handles");
    int rotatedInk=0;
    for (int y=selection.y;y<selection.bottom();++y) for (int x=selection.x;x<selection.right();++x) {
        auto p=Pt{x,y};
        if (field.has(p) || !field.has(rotatePoint(p,pivot,-turnedDegrees))) continue;
        if (rotated->at(x,y)==app.opts.palette.front() &&
            saved->at(x-selection.x,y-selection.y)==app.opts.palette.front()) ++rotatedInk;
    }
    check(rotatedInk>=12,"the exported text matches the rotated preview outside the original upright box");
    check(app.run()==0,"normal capture exit");
    std::cout<<"Text outline moves before and after commit, rotated draft movement, undo, and GIF/Copy order passed.\n";
}

constexpr COLORREF sceneColors[]={RGB(46,107,161),RGB(46,127,103),RGB(161,101,62)};
constexpr auto recorderClass=L"QuickFrame.GifRecording";
constexpr auto frameClass=L"QuickFrame.GifBorder";
constexpr Pixel recordRed=uiPixel(recordingRed),recordingSurface=uiPixel(hudSurface);
enum class GifOutput { Save, Copy, Cancel, DismissSave, PresetPath };
struct GifScene {
    int step{};
    GifOutput output;
    Box area;
    fs::path file;
    bool stopped{},sawPicker{};
    std::string error;

    void paint(HDC dc,Box bounds) const {
        fillRect(dc,bounds,sceneColors[step]);
        text(dc,{18,20,260,40},L"QuickFrame",RGB(255,255,255),DT_LEFT|DT_VCENTER|DT_SINGLELINE);
        int x=24+step*107;
        fillRect(dc,{x,96,56,54},RGB(255,255,255));
    }

    std::unique_ptr<Image> sample(HWND toolbar,HWND border) const {
        const auto bounds=together(together(area,windowBox(toolbar,true)),windowBox(border,true)).pad(18);
        auto image=std::make_unique<Image>(bounds.w,bounds.h);
        image->fill(solid(34,38,41));
        const Pt origin{-bounds.x,-bounds.y};
        Image scene(area.w,area.h);
        paint(scene.dc(),scene.bounds());
        scene.opaque();
        image->copy(scene,scene.bounds(),{area.x+origin.x,area.y+origin.y});
        for (auto window:{border,toolbar}) {
            if (!window) continue;
            const auto at=windowBox(window,true).moved(origin);
            auto layer=render(window,solid(34,38,41));
            auto region=CreateRectRgn(0,0,0,0);
            check(region!=nullptr,"create overlay preview region");
            int saved=SaveDC(image->dc());
            if (GetWindowRgn(window,region)!=ERROR) {
                OffsetRgn(region,at.x,at.y);
                SelectClipRgn(image->dc(),region);
            }
            BitBlt(image->dc(),at.x,at.y,at.w,at.h,layer->dc(),0,0,SRCCOPY);
            RestoreDC(image->dc(),saved);
            DeleteObject(region);
        }
        image->opaque();
        return image;
    }

    void tick(HWND window,UINT_PTR timer) {
        auto toolbar=findOnThread(recorderClass);
        if (!stopped) {
            if (output!=GifOutput::Cancel && step<2) {
                ++step;
                RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
                return;
            }
            check(toolbar && IsWindowVisible(toolbar),"recording controls are reachable");
            auto bar=render(toolbar);
            const auto px=[toolbar](int n) { return dpiScale(toolbar,n); };
            const int save=bar->width()-px(78),copy=bar->width()-px(49);
            check(hasColor(*bar,{save+px(3),px(7),px(10),px(9)},recordRed) &&
                hasColor(*bar,{copy+px(3),px(7),px(10),px(9)},recordRed),
                "the recording toolbar offers both stop-and-export buttons immediately");
            int button=output==GifOutput::Cancel ? bar->width()-px(19) : output==GifOutput::Copy ? copy : save;
            click(toolbar,{button,bar->height()/2});
            stopped=true;
            if (output!=GifOutput::Save && output!=GifOutput::DismissSave) KillTimer(window,timer);
            return;
        }
        check(!IsWindowVisible(toolbar) && !IsWindowVisible(findOnThread(frameClass)),
            "stop-and-save dismisses the frame and toolbar before opening Save");
        auto picker=findOnThread(L"#32770");
        if (!picker || !IsWindowVisible(picker)) return;
        sawPicker=true;
        KillTimer(window,timer);
        if (output==GifOutput::DismissSave) {
            PostMessageW(picker,WM_COMMAND,IDCANCEL,0);
            return;
        }
        HWND filename=nullptr;
        EnumChildWindows(picker,[](HWND child,LPARAM data)->BOOL {
            wchar_t name[24]{};
            GetClassNameW(child,name,static_cast<int>(std::size(name)));
            if (std::wstring_view(name)!=L"Edit" || !IsWindowVisible(child) ||
                !fieldValue(child).starts_with(L"QuickFrame-")) return TRUE;
            *reinterpret_cast<HWND*>(data)=child;
            return FALSE;
        },reinterpret_cast<LPARAM>(&filename));
        check(filename && SetWindowTextW(filename,file.c_str()) &&
            fieldValue(filename)==file.native(),"select the isolated GIF destination in the Save dialog");
        PostMessageW(picker,WM_COMMAND,MAKEWPARAM(IDOK,BN_CLICKED),reinterpret_cast<LPARAM>(GetDlgItem(picker,IDOK)));
    }

    static LRESULT CALLBACK message(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<GifScene*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (msg==WM_NCCREATE) {
            self=static_cast<GifScene*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if (msg==WM_PAINT && self) {
            PAINTSTRUCT state{};
            auto dc=BeginPaint(window,&state);
            self->paint(dc,{0,0,self->area.w,self->area.h});
            EndPaint(window,&state);
            return 0;
        }
        if (msg==WM_TIMER && self) {
            try { self->tick(window,wp); }
            catch (const std::exception& failure) {
                self->error=failure.what();
                KillTimer(window,wp);
                PostQuitMessage(1);
            }
            return 0;
        }
        return DefWindowProcW(window,msg,wp,lp);
    }
};

void checkGif(const fs::path& profile,const fs::path& output,GifOutput action,bool clipboardRestricted=false) {
    auto instance=GetModuleHandleW(nullptr);
    App app(instance,profile,true);
    app.once();
    check(app.initialize(false),"initialize GIF test app");
    app.opts.showMagnifier=false;
    GifScene state{};
    state.output=action;
    state.file=output;
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.lpszClassName=L"QuickFrame.TestGifScene";
    wc.lpfnWndProc=GifScene::message;
    RegisterClassW(&wc);
    auto monitor=monitorAt(cursor(),true);
    Box area{monitor.x+(monitor.w-320)/2,monitor.y+monitor.h/4,320,180};
    if (action==GifOutput::PresetPath) area=monitorAt(cursor());
    state.area=area;
    auto scene=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,wc.lpszClassName,L"QuickFrame test animation",
        WS_POPUP|WS_VISIBLE,area.x,area.y,area.w,area.h,nullptr,nullptr,instance,&state);
    check(scene!=nullptr,"open synthetic GIF source window");
    std::unique_ptr<std::remove_pointer_t<HWND>,decltype(&DestroyWindow)> closeScene(scene,DestroyWindow);
    UpdateWindow(scene);
    Request job;
    job.which=Which::Area;
    job.area=area;
    if (action==GifOutput::PresetPath) job.path=output;
    job.holds=true;
    app.start(job);
    auto view=findCapture();
    check(view!=nullptr,"open normal screenshot view for GIF recording");
    const CaptureButton dummy{1,CaptureIcon::RecordGif,L"GIF"};
    auto position=placeCaptureToolbar(area,monitor,GetDpiForWindow(view),std::span(&dummy,1)).bounds;
    auto row=center(position).y-desktop().y;
    auto captureBar=colorRow(*render(view),row,recordingSurface);
    check(captureBar.has_value(),"capture toolbar is visible for GIF recording");
    click(view,{captureBar->x+dpiScale(view,314),row});
    auto controller=findOnThread(recorderClass);
    check(controller && IsWindowVisible(controller) && !IsWindowVisible(view),
        "the GIF button starts recording immediately and dismisses the capture overlay");
    auto bar=render(controller);
    check(bar->height()==dpiScale(controller,captureToolbarHeight) && colorRow(*bar,bar->height()/2,recordingSurface).has_value(),
        "recording toolbar uses capture toolbar height and theme");
    if (action!=GifOutput::PresetPath)
        check(!clip(windowBox(controller,true),area).valid(),"recorder controls sit outside the selected area");
    auto border=findOnThread(frameClass);
    auto outline=windowBox(border,true);
    auto middle=center(area);
    check(border && IsWindowVisible(border) && encloses(outline,area),"a visible frame follows the selected screen rectangle");
    auto region=CreateRectRgn(0,0,0,0);
    check(region!=nullptr && GetWindowRgn(border,region)!=ERROR,"recording frame has a shaped window region");
    bool edge=PtInRegion(region,middle.x-outline.x,1)!=FALSE;
    bool hollow=PtInRegion(region,middle.x-outline.x,middle.y-outline.y)==FALSE;
    DeleteObject(region);
    check(edge && hollow && (GetWindowLongPtrW(border,GWL_EXSTYLE)&WS_EX_TRANSPARENT),
        "the recording frame is visible on the edge, hollow and click-through");
    if (action==GifOutput::Save)
        check(saveImage(*state.sample(controller,border),output.parent_path()/L"QuickFrame-GIF-controls.png"),
            "save the actual single-stage recorder preview");
    if (action==GifOutput::PresetPath) {
        DwmFlush();
        const auto at=windowBox(controller,true);
        auto pixels=grab({center(area).x,area.y,1,2});
        auto underneath=grab({at.x+at.w-12,center(at).y,1,1});
        check(pixels && pixels->at(0,0)==solid(46,107,161) &&
            underneath && underneath->at(0,0)==solid(46,107,161),"screen-edge frame and overlapping controls stay out of fullscreen frames");
    }
    check(SetTimer(scene,1,350,nullptr)!=0,"schedule synthetic scene changes and the recording stop");
    bool cancel=action==GifOutput::Cancel;
    int code=app.run();
    check(state.error.empty(),state.error.c_str());
    const bool copyRestricted=action==GifOutput::Copy && clipboardRestricted && code==1;
    const bool pickerCanceled=action==GifOutput::DismissSave;
    const int expected=(cancel || pickerCanceled || copyRestricted) ? 1 : 0;
    if (!state.stopped || code!=expected)
        throw std::runtime_error("recording toolbar action "+std::to_string(static_cast<int>(action))+
            " expected exit "+std::to_string(expected)+", got "+std::to_string(code));
    check(!findOnThread(recorderClass) && !findOnThread(frameClass),"recording windows are removed after output");
    fs::path saved=output;
    const auto recordings=profile/L"Recordings";
    if (copyRestricted || pickerCanceled) {
        auto file=fs::directory_iterator(recordings);
        check(file!=fs::directory_iterator{} && file->path().extension()==L".gif",
            "the completed GIF survives a declined export");
        saved=file->path();
        check(++file==fs::directory_iterator{},"there is one recovery GIF");
    } else if (action==GifOutput::Copy) {
        auto contents=readClipboard(app.host());
        check(contents.files.size()==1,"Stop and Copy puts the GIF file onto the Windows clipboard");
        saved=contents.files.front();
        check(saved.extension()==L".gif" && fs::exists(saved),"the copied GIF still exists after the recording closes");
    } else check(fs::is_empty(recordings),"temporary GIF cleaned up");
    if (cancel) {
        check(!fs::exists(output),"Cancel writes no GIF");
        return;
    }

    check(state.sawPicker==(action==GifOutput::Save || pickerCanceled),
        "only Stop and Save opens the Save dialog when a destination is needed");
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateDecoderFromFilename(saved.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder)),
        "saved GIF opens in the Windows decoder");
    UINT count=0;
    const bool fullscreen=action==GifOutput::PresetPath;
    check(SUCCEEDED(decoder->GetFrameCount(&count)) &&
        (fullscreen ? count>=std::size(sceneColors) : count==std::size(sceneColors)),"GIF has frames for all three scenes");
    const auto scale=std::min(1.0,1600.0/std::max(area.w,area.h));
    const auto expectedWidth=static_cast<UINT>(area.w*scale+0.5);
    const auto expectedHeight=static_cast<UINT>(area.h*scale+0.5);
    size_t sceneIndex=0;
    UINT duration=0;
    for (UINT index=0;index<count;++index) {
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICMetadataQueryReader> metadata;
        ComPtr<IWICFormatConverter> pixels;
        UINT width=0,height=0;
        check(SUCCEEDED(decoder->GetFrame(index,&frame)) && SUCCEEDED(frame->GetSize(&width,&height)) &&
            width==expectedWidth && height==expectedHeight,"GIF keeps the selected dimensions or scaled proportions");
        PROPVARIANT delay{};
        check(SUCCEEDED(frame->GetMetadataQueryReader(&metadata)) &&
            SUCCEEDED(metadata->GetMetadataByName(L"/grctlext/Delay",&delay)) && delay.vt==VT_UI2 && delay.uiVal>=2,
            "GIF frames have playback delays");
        duration+=delay.uiVal;
        PropVariantClear(&delay);
        WICRect sample{static_cast<INT>(width)-14,static_cast<INT>(height)/2,1,1};
        Pixel color{};
        check(SUCCEEDED(factory->CreateFormatConverter(&pixels)) && SUCCEEDED(pixels->Initialize(frame.Get(),
            GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(pixels->CopyPixels(&sample,4,4,reinterpret_cast<BYTE*>(&color))),"read a recorded frame pixel");
        const auto matchesScene=[&](size_t scene) {
            auto target=sceneColors[scene];
            int tolerance=scale<1.0 ? 16 : 0;
            return std::abs(static_cast<int>((color>>16)&255)-GetRValue(target))<=tolerance &&
                std::abs(static_cast<int>((color>>8)&255)-GetGValue(target))<=tolerance &&
                std::abs(static_cast<int>(color&255)-GetBValue(target))<=tolerance;
        };
        if (fullscreen && index && !matchesScene(sceneIndex) && sceneIndex+1<std::size(sceneColors)) ++sceneIndex;
        check(matchesScene(fullscreen ? sceneIndex : index),
            "recorded pixels come from the live source without the capture overlay");
    }
    check(!fullscreen || sceneIndex+1==std::size(sceneColors),"fullscreen GIF contains all three scenes in order");
    check(duration>=85 && duration<=190,"GIF retains the timing of the live animation");
    const char* test=action==GifOutput::Copy ? (copyRestricted ? "copy denied, file retained" : "clipboard copy") :
        pickerCanceled ? "save dialog dismissed, file retained" : fullscreen ? "fullscreen preset save" : "direct save";
    std::cout<<"GIF "<<test
        <<": "<<count<<" frames at "<<expectedWidth<<"x"<<expectedHeight<<", "<<duration*10<<" ms.\n";
}

void checkIcons() {
    auto instance=GetModuleHandleW(nullptr);
    auto amber=LoadIconW(instance,MAKEINTRESOURCEW(1));
    auto outline=LoadIconW(instance,MAKEINTRESOURCEW(2));
    check(amber && outline && amber!=outline,"two distinct icon resources load in Windows");
    Options original,restored;
    check(!original.outlineIcon,"amber is the default for existing profiles");
    original.outlineIcon=true;
    restored.load(original.serialize());
    check(restored.outlineIcon,"the selected outline icon persists across app starts");
    restored.load(L"tray-icon=amber\n");
    check(!restored.outlineIcon,"settings can restore the amber icon");
}
void checkClipboardPins(const fs::path& profile) {
    App app(GetModuleHandleW(nullptr),profile,true);
    app.once();
    check(app.initialize(false),"initialize the clipboard pin test app");
    check(app.opts.global.at(L"paste")==L"F3","F3 runs the paste command by default");
    auto paste=[&] {
        check(app.execute({L"paste"})==0,"run the command bound to F3");
        auto window=findOnThread(L"QuickFrame.Pin",true);
        return window ? reinterpret_cast<Pin*>(GetWindowLongPtrW(window,GWLP_USERDATA)) : nullptr;
    };

    check(copyText(app.host(),L"Earlier note"),"copy the first note for pinning");
    auto* earlier=paste();
    check(earlier && earlier->original==L"Earlier note","F3 opens a pin from plain text");
    SendMessageW(earlier->window(),WM_CLOSE,0,0);
    check(!IsWindowVisible(earlier->window()),"close the note while keeping it recoverable");

    app.opts.textPinFontSize=20;
    app.opts.textPinBackground=Options::TextPinBackground::Dark;
    const auto copied=L"第一行 QuickFrame & F3\r\n第二行 中文文字";
    check(copyText(app.host(),copied),"copy a new multiline Unicode note");
    auto* note=paste();
    check(note && note!=earlier && note->original==copied && !IsWindowVisible(earlier->window()),
        "fresh clipboard text takes precedence over restoring a closed pin");
    const auto style=app.opts.textPinStyle(GetDpiForWindow(note->window()));
    auto styledNote=textCard(copied,{},style);
    check(styledNote && note->image->height()==styledNote->height() && note->image->width()==styledNote->width() &&
        note->image->at(0,0)==solid(37,40,50),"F3 uses the surface DPI, configured text size and dark paper");
    SendMessageW(note->window(),WM_CLOSE,0,0);
    check(paste()==note,"F3 restores the note when the clipboard has not changed");

    SendMessageW(note->window(),WM_CLOSE,0,0);
    Image sample(42,35);
    const auto sampleColor=solid(21,97,134);
    sample.fill(sampleColor);
    check(copyImage(app.host(),sample),"copy an image after closing the note");
    auto* image=paste();
    check(image && image!=note && image->original.empty() && image->image->width()==sample.width() &&
        image->image->at(0,0)==sampleColor,"F3 also prioritizes a newly copied image");
    SendMessageW(image->window(),WM_CLOSE,0,0);
    check(copyText(app.host(),L""),"empty the test clipboard");
    check(paste()==image,"F3 can restore a pin when there is nothing to paste");
    std::cout<<"F3 clipboard text, image and restore checks passed.\n";
}
}

int wmain(int argc,wchar_t** argv) {
    bool clipboardRestricted=false,skipScreenGrab=false;
    for (int i=3;i<argc;++i) {
        if (std::wstring_view(argv[i])==L"--clipboard-restricted") clipboardRestricted=true;
        else if (std::wstring_view(argv[i])==L"--skip-screen-grab") skipScreenGrab=true;
        else return 2;
    }
    if (argc<3) return 2;
    ULONG_PTR token=0;
    Gdiplus::GdiplusStartupInput input;
    HRESULT ole=OleInitialize(nullptr);
    if (FAILED(ole)) return 1;
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) {
        OleUninitialize();
        return 1;
    }
    int status=0;
    try {
        checkPlacement();
        checkAnnotationModel();
        checkIcons();
        if (!skipScreenGrab) checkControlCapture(fs::path(argv[1])/L"controls");
        checkPinEdges(fs::path(argv[1])/L"pins",fs::path(argv[2]).parent_path()/L"QuickFrame-pin-edges.png");
        checkSettings(fs::path(argv[1]),fs::path(argv[2]).parent_path()/L"QuickFrame-settings.png");
        checkDialogs(fs::path(argv[2]).parent_path()/L"QuickFrame-OCR.png",clipboardRestricted);
        checkEditor(argv[1],argv[2]);
        const auto profile=fs::path(argv[1]);
        const auto docs=fs::path(argv[2]).parent_path();
        if (!skipScreenGrab) {
            checkGif(profile/L"gif",profile/L"QuickFrame-GIF-demo.gif",GifOutput::Save);
            fs::copy_file(profile/L"QuickFrame-GIF-demo.gif",docs/L"QuickFrame-GIF-demo.gif",fs::copy_options::overwrite_existing);
            fs::copy_file(profile/L"QuickFrame-GIF-controls.png",docs/L"QuickFrame-GIF-controls.png",fs::copy_options::overwrite_existing);
            checkGif(profile/L"gif-cancel",profile/L"discarded.gif",GifOutput::Cancel);
            const auto faster=profile/L"gif-save-cancel";
            check(writeText(faster/L"settings.ini",L"gif-fps=15\r\n"),"configure 15 FPS for the GIF recovery check");
            checkGif(faster,{},GifOutput::DismissSave);
            Microsoft::WRL::ComPtr<IDataObject> clipboardBefore;
            OleGetClipboard(&clipboardBefore);
            try {
                if (!clipboardRestricted) checkClipboardPins(profile/L"clipboard");
                checkGif(profile/L"gif-copy",{},GifOutput::Copy,clipboardRestricted);
            }
            catch (...) { OleSetClipboard(clipboardBefore.Get()); throw; }
            OleSetClipboard(clipboardBefore.Get());
            checkGif(profile/L"gif-fullscreen",profile/L"fullscreen.gif",GifOutput::PresetPath);
            std::cout<<"Click-through GIF frame, direct stop actions, and Cancel passed.\n";
        } else {
            if (!clipboardRestricted) checkClipboardPins(profile/L"clipboard");
            std::cout<<"Skipped desktop BitBlt tests (--skip-screen-grab).\n";
        }
        std::cout<<"Primary selection, clean live dragging and tilted text resizing, graphite and porcelain themes passed.\n";
    } catch (const std::exception& error) {
        std::cerr<<"Capture UI check failed: "<<error.what()<<"\n";
        status=1;
    }
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    return status;
}
