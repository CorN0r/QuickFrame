#include "dialog.hpp"
#include "capture_toolbar.hpp"
#include "theme.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

using namespace Gdiplus;

namespace qf {
namespace {
constexpr wchar_t dialogClass[]=L"QuickFrame.Dialog";
constexpr int editId=100,paletteId=101,cleanCjkId=102,mergeLinesId=103,monoFontId=104,sourceToggleId=105,openUrlId=106,pinTextId=107;
enum class Kind { Input, Result, Confirm, Help, Color };
enum class BadgeTone { Neutral, Success, Warning };

std::wstring editValue(HWND edit) {
    int length=GetWindowTextLengthW(edit);
    std::wstring result(static_cast<size_t>(length)+1,L'\0');
    result.resize(GetWindowTextW(edit,result.data(),length+1));
    return result;
}
std::wstring multiline(std::wstring_view value) {
    std::wstring native;
    native.reserve(value.size());
    for (size_t i=0;i<value.size();++i) {
        if (value[i]==L'\n' && (i==0 || value[i-1]!=L'\r')) native+=L'\r';
        native+=value[i];
    }
    return native;
}
bool isCjkChar(wchar_t ch) {
    return (ch>=0x4E00 && ch<=0x9FFF) || (ch>=0x3400 && ch<=0x4DBF) ||
        (ch>=0x3000 && ch<=0x303F) || (ch>=0xFF00 && ch<=0xFFEF);
}
std::wstring cleanCjkSpaces(std::wstring_view input) {
    std::wstring out;
    out.reserve(input.size());
    size_t i=0;
    while (i<input.size()) {
        if ((input[i]==L' ' || input[i]==L'\t') && !out.empty() && isCjkChar(out.back())) {
            size_t j=i;
            while (j<input.size() && (input[j]==L' ' || input[j]==L'\t')) ++j;
            if (j<input.size() && isCjkChar(input[j])) { i=j; continue; }
        }
        out+=input[i++];
    }
    return out;
}
std::wstring mergeSoftBreaks(std::wstring_view input) {
    std::wstring out;
    out.reserve(input.size());
    for (size_t i=0;i<input.size();++i) {
        if (input[i]==L'\r') continue;
        if (input[i]==L'\n') {
            bool doubleBreak=(i+1<input.size() && (input[i+1]==L'\n' || (input[i+1]==L'\r' && i+2<input.size() && input[i+2]==L'\n')));
            if (doubleBreak) {
                out+=L"\r\n\r\n";
                while (i+1<input.size() && (input[i+1]==L'\r' || input[i+1]==L'\n')) ++i;
            } else if (!out.empty()) {
                if (!isCjkChar(out.back()) && out.back()!=L' ') out+=L' ';
            }
            continue;
        }
        out+=input[i];
    }
    return out;
}
std::wstring extractFirstUrl(std::wstring_view text) {
    auto lowerText=lower(std::wstring(text));
    size_t pos=lowerText.find(L"https://");
    if (pos==lowerText.npos) pos=lowerText.find(L"http://");
    if (pos==lowerText.npos) return {};
    size_t end=pos;
    while (end<text.size() && !iswspace(text[end]) && text[end]!=L'"' && text[end]!=L'\'' &&
        text[end]!=L'<' && text[end]!=L'>' && text[end]!=L')' && text[end]!=L']') ++end;
    if (end<=pos+8) return {};
    return std::wstring(text.substr(pos,end-pos));
}

struct Dialog {
    Dialog(Kind type,std::wstring_view title,std::wstring_view label,std::wstring_view value,
        std::wstring_view action,bool light,Pixel initial=0,Picture src={},
        std::function<void(std::wstring_view)> pinCb={},BadgeTone initialTone=BadgeTone::Neutral)
        : kind(type),title(title),label(label),value(value),rawValue(value),action(action),light(light),
          colors(uiTheme(light)),color(initial),source(std::move(src)),pinAction(std::move(pinCb)),tone(initialTone),
          showSource(source!=nullptr) {}
    ~Dialog() {
        if (font) DeleteObject(font);
        if (headingFont) DeleteObject(headingFont);
        if (smallFont) DeleteObject(smallFont);
        if (monoFont) DeleteObject(monoFont);
        if (fieldBrush) DeleteObject(fieldBrush);
    }

    Kind kind;
    std::wstring title,label,value,rawValue,action,detectedUrl;
    bool light;
    const UiTheme& colors;
    Pixel color;
    Picture source;
    std::function<void(std::wstring_view)> pinAction;
    BadgeTone tone{BadgeTone::Neutral};
    bool showSource{},cleanCjk{},mergeLines{},useMono{},programmaticEdit{};
    HWND window{},edit{},accept{},dismiss{},palette{};
    HWND cleanBtn{},mergeBtn{},monoBtn{},sourceBtn{},urlBtn{},pinBtn{};
    HFONT font{},headingFont{},smallFont{},monoFont{};
    HBRUSH fieldBrush{};
    Box field{},swatch{},sourceBox{},toolbarBox{};
    int lineHeight=1,wheelRemainder{},scrollOffset{};
    bool scrolling{},done{},accepted{};

    bool document() const { return kind==Kind::Result || kind==Kind::Help; }
    int px(int units) const { return dpiScale(window,units); }
    int defaultButton() const { return kind==Kind::Confirm ? IDCANCEL : IDOK; }
    struct Scroll {
        Box rail{},thumb{};
        int first{},max{};
    };
    Scroll scroll() const {
        if (!document() || !field.valid()) return {};
        RECT format{};
        SendMessageW(edit,EM_GETRECT,0,reinterpret_cast<LPARAM>(&format));
        int lines=static_cast<int>(SendMessageW(edit,EM_GETLINECOUNT,0,0));
        int visible=std::max(1,static_cast<int>(format.bottom-format.top)/lineHeight);
        int max=lines-visible;
        if (max<=0) return {};
        Box rail{field.right()-px(12),field.y+px(8),px(6),field.h-px(16)};
        if (!rail.valid()) return {};
        int first=static_cast<int>(SendMessageW(edit,EM_GETFIRSTVISIBLELINE,0,0));
        int height=std::clamp(MulDiv(rail.h,visible,lines),std::min(px(18),rail.h),rail.h);
        int y=rail.y+MulDiv(std::clamp(first,0,max),rail.h-height,max);
        return {rail,{rail.x,y,rail.w,height},first,max};
    }
    void scrollTo(int y) {
        auto s=scroll();
        int travel=s.rail.h-s.thumb.h;
        if (travel<=0) return;
        int target=MulDiv(std::clamp(y-scrollOffset-s.rail.y,0,travel),s.max,travel);
        SendMessageW(edit,EM_LINESCROLL,0,target-s.first);
    }
    void invalidateScroll() const {
        if (!field.valid()) return;
        auto bounds=Box{field.right()-px(18),field.y+px(3),px(18),field.h-px(6)}.win();
        InvalidateRect(window,&bounds,FALSE);
    }
    void refreshDetectedUrl() {
        if (kind!=Kind::Result || !edit) return;
        detectedUrl=extractFirstUrl(editValue(edit));
        if (urlBtn) ShowWindow(urlBtn,detectedUrl.empty() ? SW_HIDE : SW_SHOW);
    }
    void reapplyTransforms() {
        if (!edit) return;
        std::wstring next=rawValue;
        if (cleanCjk) next=cleanCjkSpaces(next);
        if (mergeLines) next=mergeSoftBreaks(next);
        else next=multiline(next);
        programmaticEdit=true;
        SetWindowTextW(edit,next.c_str());
        SendMessageW(edit,EM_SETSEL,0,0);
        programmaticEdit=false;
        label=cleanCjk || mergeLines ? L"已格式化，按 Ctrl+C 或点按钮复制" : L"已恢复原始识别结果";
        tone=BadgeTone::Warning;
        refreshDetectedUrl();
        InvalidateRect(window,nullptr,FALSE);
    }
    static LRESULT CALLBACK editorProc(HWND edit,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
        auto& dialog=*reinterpret_cast<Dialog*>(data);
        if (msg==WM_NCDESTROY) RemoveWindowSubclass(edit,editorProc,id);
        // Smart zero-selection Ctrl+C: copy full OCR text when nothing is selected; copy selection otherwise.
        if (dialog.kind==Kind::Result && msg==WM_KEYDOWN && wp=='C' && down(VK_CONTROL) && !down(VK_SHIFT) && !down(VK_MENU)) {
            DWORD first=0,last=0;
            SendMessageW(edit,EM_GETSEL,reinterpret_cast<WPARAM>(&first),reinterpret_cast<LPARAM>(&last));
            if (first==last) {
                auto all=editValue(edit);
                if (!all.empty() && copyText(dialog.window,all)) {
                    dialog.label=L"已复制全文到剪贴板";
                    dialog.tone=BadgeTone::Success;
                    InvalidateRect(dialog.window,nullptr,FALSE);
                }
                return 0;
            }
        }
        if (dialog.document() && msg==WM_MOUSEWHEEL) {
            dialog.wheelRemainder+=GET_WHEEL_DELTA_WPARAM(wp);
            int steps=dialog.wheelRemainder/WHEEL_DELTA;
            dialog.wheelRemainder%=WHEEL_DELTA;
            if (!steps) return 0;
            UINT lines=3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0);
            if (lines==WHEEL_PAGESCROLL)
                SendMessageW(edit,EM_SCROLL,steps>0 ? SB_PAGEUP : SB_PAGEDOWN,0);
            else SendMessageW(edit,EM_LINESCROLL,0,-steps*static_cast<int>(lines));
            return 0;
        }
        auto result=DefSubclassProc(edit,msg,wp,lp);
        if (msg==WM_SETFOCUS || msg==WM_KILLFOCUS) InvalidateRect(dialog.window,nullptr,FALSE);
        if (dialog.document() && (msg==WM_CHAR || msg==WM_KEYDOWN || msg==EM_SCROLL || msg==EM_LINESCROLL ||
            msg==EM_SCROLLCARET || msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP || (msg==WM_MOUSEMOVE && (wp&MK_LBUTTON))))
            dialog.invalidateScroll();
        return result;
    }
    void fonts() {
        UINT dpi=GetDpiForWindow(window);
        auto next=uiFont(uiBodySize,FW_NORMAL,dpi);
        auto nextHead=uiFont(uiHeadingSize,FW_SEMIBOLD,dpi);
        auto nextSmall=uiFont(11,FW_NORMAL,dpi);
        auto nextMono=uiFont(uiBodySize,FW_NORMAL,dpi,false,L"Consolas");
        if (!next) return;
        for (auto child:{accept,dismiss,palette,cleanBtn,mergeBtn,monoBtn,sourceBtn,urlBtn,pinBtn})
            if (child) SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (edit) SendMessageW(edit,WM_SETFONT,reinterpret_cast<WPARAM>(useMono && nextMono ? nextMono : next),TRUE);
        if (font) DeleteObject(font);
        if (headingFont) DeleteObject(headingFont);
        if (smallFont) DeleteObject(smallFont);
        if (monoFont) DeleteObject(monoFont);
        font=next;
        headingFont=nextHead;
        smallFont=nextSmall;
        monoFont=nextMono;
        if (auto dc=GetDC(window)) {
            auto old=SelectObject(dc,useMono && monoFont ? monoFont : font);
            TEXTMETRICW metrics{};
            if (GetTextMetricsW(dc,&metrics)) lineHeight=std::max(1,static_cast<int>(metrics.tmHeight));
            SelectObject(dc,old);
            ReleaseDC(window,dc);
        }
    }
    HWND add(const wchar_t* cls,const wchar_t* caption,DWORD style,int id) const {
        auto child=CreateWindowExW(0,cls,caption,WS_CHILD|WS_VISIBLE|WS_TABSTOP|style,0,0,1,1,window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        if (child && std::wstring_view(cls)==L"BUTTON") trackButtonHover(child);
        return child;
    }
    bool create() {
        applyWindowTheme(window,light);
        fieldBrush=CreateSolidBrush(colors.field);
        if (kind!=Kind::Confirm) {
            auto content=document() ? multiline(value) : value;
            DWORD style=document() ? ES_MULTILINE|ES_AUTOVSCROLL|ES_WANTRETURN : ES_AUTOHSCROLL;
            if (kind==Kind::Help) style|=ES_READONLY;
            edit=add(L"EDIT",content.c_str(),style,editId);
            if (!edit) return false;
            SendMessageW(edit,EM_SETLIMITTEXT,document() ? 0x7ffffffe : 16000,0);
            if (!SetWindowSubclass(edit,editorProc,1,reinterpret_cast<DWORD_PTR>(this))) return false;
            if (document()) SendMessageW(edit,EM_SETSEL,0,0);
        }
        if (kind==Kind::Result) {
            cleanBtn=add(L"BUTTON",L"去中文空格",BS_OWNERDRAW,cleanCjkId);
            mergeBtn=add(L"BUTTON",L"合并换行",BS_OWNERDRAW,mergeLinesId);
            monoBtn=add(L"BUTTON",L"等宽",BS_OWNERDRAW,monoFontId);
            urlBtn=add(L"BUTTON",L"打开链接",BS_OWNERDRAW,openUrlId);
            if (source) sourceBtn=add(L"BUTTON",L"对照原图",BS_OWNERDRAW,sourceToggleId);
            if (pinAction) pinBtn=add(L"BUTTON",L"贴到屏幕",BS_OWNERDRAW,pinTextId);
            refreshDetectedUrl();
        }
        if (kind==Kind::Color) palette=add(L"BUTTON",L"调色板…",BS_OWNERDRAW,paletteId);
        if (kind!=Kind::Help) dismiss=add(L"BUTTON",kind==Kind::Result ? L"关闭" : L"取消",BS_OWNERDRAW,IDCANCEL);
        accept=add(L"BUTTON",action.c_str(),BS_OWNERDRAW,IDOK);
        fonts();
        return accept && (kind==Kind::Help || dismiss) && (kind!=Kind::Color || palette);
    }
    void layout() {
        RECT r{};
        GetClientRect(window,&r);
        auto client=rect(r);
        int margin=px(16),width=client.w-2*margin;
        if (width<px(165) || client.h<px(100)) return;
        int buttonY=client.bottom()-px(kind==Kind::Result ? 41 : 44),buttonW=px(kind==Kind::Result ? 92 : 76),buttonH=px(30);
        MoveWindow(accept,client.right()-margin-buttonW,buttonY,buttonW,buttonH,TRUE);
        int rightEdge=client.right()-margin-buttonW-px(8);
        if (pinBtn) {
            int pw=px(82);
            MoveWindow(pinBtn,rightEdge-pw,buttonY,pw,buttonH,TRUE);
            rightEdge-=pw+px(8);
        }
        if (dismiss) MoveWindow(dismiss,rightEdge-px(68),buttonY,px(68),buttonH,TRUE);
        if (palette) MoveWindow(palette,margin,buttonY,px(76),buttonH,TRUE);

        sourceBox={};
        toolbarBox={};
        if (edit) {
            if (kind==Kind::Result) {
                int contentTop=px(48);
                int contentBottom=client.bottom()-px(84);
                int contentH=std::max(px(72),contentBottom-contentTop);
                int editX=margin,editW=width;
                if (source && showSource && width>=px(440)) {
                    int paneW=std::clamp(width/3,px(140),px(210));
                    sourceBox={margin,contentTop,paneW,contentH};
                    editX=margin+paneW+px(12);
                    editW=width-paneW-px(12);
                }
                int toolH=px(30);
                toolbarBox={editX,contentTop,editW,toolH};
                int bx=editX+px(4),by=contentTop+px(3),bh=px(24),gap=px(4);
                auto placeChip=[&](HWND btn,int w) {
                    if (!btn) return;
                    int cw=px(w);
                    MoveWindow(btn,bx,by,cw,bh,TRUE);
                    bx+=cw+gap;
                };
                placeChip(cleanBtn,76);
                placeChip(mergeBtn,64);
                placeChip(monoBtn,44);
                if (urlBtn) {
                    int uw=px(66);
                    MoveWindow(urlBtn,editX+editW-uw-px(4),by,uw,bh,TRUE);
                }
                if (sourceBtn) MoveWindow(sourceBtn,margin,buttonY,px(78),buttonH,TRUE);
                field={editX,contentTop+toolH+px(4),editW,std::max(px(40),contentH-toolH-px(4))};
                auto inside=Box{field.x+px(10),field.y+px(8),field.w-px(30),field.h-px(16)};
                MoveWindow(edit,inside.x,inside.y,inside.w,inside.h,TRUE);
            } else {
                int y=px(kind==Kind::Help ? 14 : 42);
                field={margin,y,width,document() ? std::max(px(18),buttonY-y-px(14)) : px(32)};
                auto inside=Box{field.x+px(9),field.y+px(6),field.w-px(18),field.h-px(12)};
                if (document()) inside.w-=px(12);
                if (kind==Kind::Color) {
                    inside.w-=px(30);
                    swatch={field.right()-px(32),field.y+px(6),px(24),field.h-px(12)};
                }
                MoveWindow(edit,inside.x,inside.y,inside.w,inside.h,TRUE);
            }
        }
        InvalidateRect(window,nullptr,FALSE);
    }
    void paint(HDC target) const {
        RECT r{};
        GetClientRect(window,&r);
        auto client=rect(r);
        if (!client.valid()) return;
        Image back(client.w,client.h);
        auto dc=back.dc();
        fillRect(dc,client,colors.surface);
        int margin=px(16);
        if (kind==Kind::Result) {
            // Subtle header divider & footer divider
            fillRect(dc,{0,px(40),client.w,1},colors.edge);
            fillRect(dc,{0,client.bottom()-px(52),client.w,1},colors.edge);
            Box icon{margin,px(8),px(24),px(24)};
            roundFill(dc,icon,px(7),colors.selected,colors.selected);
            drawCaptureGlyph(dc,icon.pad(-px(4)),CaptureIcon::Ocr,colors.accent);
            // Status badge pill
            COLORREF pillBg=tone==BadgeTone::Success ? colors.successBg :
                tone==BadgeTone::Warning ? colors.warningBg : colors.background;
            COLORREF pillInk=tone==BadgeTone::Success ? colors.success :
                tone==BadgeTone::Warning ? colors.warning : colors.muted;
            auto old=SelectObject(dc,font);
            SIZE sz{};
            GetTextExtentPoint32W(dc,label.c_str(),static_cast<int>(label.size()),&sz);
            int pillW=std::min(client.w-margin*2-px(34),static_cast<int>(sz.cx)+px(18));
            Box pill{margin+px(32),px(9),std::max(px(40),pillW),px(22)};
            roundFill(dc,pill,px(11),pillBg,pillBg);
            text(dc,{pill.x+px(8),pill.y,pill.w-px(16),pill.h},label,pillInk,
                DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);

            // Optional source image split pane ("对照原图")
            if (source && sourceBox.valid()) {
                roundFill(dc,sourceBox,px(10),colors.background,colors.edge);
                Box inner=sourceBox.pad(-px(6));
                if (inner.valid() && source->width()>0 && source->height()>0) {
                    double fit=std::min(static_cast<double>(inner.w)/source->width(),
                        static_cast<double>(inner.h)/source->height());
                    int dw=std::max(1,static_cast<int>(std::lround(source->width()*fit)));
                    int dh=std::max(1,static_cast<int>(std::lround(source->height()*fit)));
                    int dx=inner.x+(inner.w-dw)/2,dy=inner.y+(inner.h-dh)/2;
                    SetStretchBltMode(dc,HALFTONE);
                    StretchBlt(dc,dx,dy,dw,dh,source->dc(),0,0,source->width(),source->height(),SRCCOPY);
                }
            }
            if (toolbarBox.valid()) roundFill(dc,toolbarBox,px(8),colors.background,colors.edge);

            // Character/line count & smart Ctrl+C hint below the editor
            if (edit) {
                auto current=editValue(edit);
                int chars=0;
                for (wchar_t ch:current) if (ch!=L'\r' && ch!=L'\n') ++chars;
                int lines=static_cast<int>(SendMessageW(edit,EM_GETLINECOUNT,0,0));
                std::wstring meta=std::to_wstring(chars)+L" 字 · "+std::to_wstring(lines)+L" 行   |   无选区按 Ctrl+C 复制全文";
                SelectObject(dc,smallFont ? smallFont : font);
                text(dc,{field.x+px(2),field.bottom()+px(6),field.w,px(16)},meta,colors.muted,
                    DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
            }
            SelectObject(dc,old);
        } else {
            auto previous=SelectObject(dc,font);
            if (!label.empty())
                text(dc,{margin,px(12),client.w-margin*2,px(kind==Kind::Confirm ? 48 : 26)},label,colors.muted,
                    DT_LEFT|DT_WORDBREAK|DT_NOPREFIX);
            SelectObject(dc,previous);
        }

        if (field.valid()) roundFill(dc,field,px(10),colors.field,GetFocus()==edit ? colors.focus : colors.edge);
        auto s=scroll();
        if (s.max>0) {
            roundFill(dc,s.rail,px(3),colors.hover,colors.hover);
            roundFill(dc,s.thumb,px(3),colors.muted,colors.muted);
        }
        if (kind==Kind::Color && swatch.valid()) {
            auto pixel=color;
            if (auto parsed=parseColor(editValue(edit))) pixel=*parsed;
            auto shade=RGB((pixel>>16)&255,(pixel>>8)&255,pixel&255);
            roundFill(dc,swatch,px(5),shade,colors.edge);
        }
        BitBlt(target,0,0,client.w,client.h,dc,0,0,SRCCOPY);
    }
    void drawButton(const DRAWITEMSTRUCT& item) const {
        auto id=static_cast<int>(item.CtlID);
        if (id==cleanCjkId || id==mergeLinesId || id==monoFontId || id==openUrlId) {
            auto b=rect(item.rcItem);
            if (!b.valid()) return;
            Image back(b.w,b.h);
            auto dc=back.dc();
            Box local{0,0,b.w,b.h};
            bool checked=(id==cleanCjkId && cleanCjk) || (id==mergeLinesId && mergeLines) || (id==monoFontId && useMono);
            auto at=cursor();
            bool hot=!checked && WindowFromPoint({at.x,at.y})==item.hwndItem;
            COLORREF fill=checked ? colors.selected : hot ? colors.hover : colors.background;
            COLORREF textColor=(checked || id==openUrlId) ? colors.accent : colors.muted;
            fillRect(dc,local,colors.background);
            roundFill(dc,local,px(6),fill,fill);
            auto old=SelectObject(dc,smallFont ? smallFont : font);
            text(dc,local.pad(-px(2)),editValue(item.hwndItem),textColor,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            SelectObject(dc,old);
            BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
            return;
        }
        if (id==pinTextId || id==sourceToggleId) {
            auto b=rect(item.rcItem);
            if (!b.valid()) return;
            Image back(b.w,b.h);
            auto dc=back.dc();
            Box local{0,0,b.w,b.h};
            bool active=(id==sourceToggleId && showSource);
            auto at=cursor();
            bool hot=!active && WindowFromPoint({at.x,at.y})==item.hwndItem;
            COLORREF fill=active ? colors.selected : hot ? colors.hover : colors.field;
            COLORREF border=active ? colors.selected : colors.edge;
            COLORREF textColor=active ? colors.accent : colors.ink;
            fillRect(dc,local,colors.surface);
            roundFill(dc,local,px(8),fill,border);
            auto old=SelectObject(dc,font);
            text(dc,local.pad(-px(4)),editValue(item.hwndItem),textColor,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            SelectObject(dc,old);
            BitBlt(item.hDC,b.x,b.y,b.w,b.h,dc,0,0,SRCCOPY);
            return;
        }
        drawUiButton(item,colors,id==IDOK && headingFont ? headingFont : font,editValue(item.hwndItem),id==IDOK,colors.surface);
    }
    void command(int id,int event) {
        if (id==editId && event==EN_CHANGE) {
            if (programmaticEdit) return;
            if (kind==Kind::Result && IsWindowVisible(window)) {
                rawValue=editValue(edit);
                cleanCjk=mergeLines=false;
                label=L"已编辑，可以重新复制";
                tone=BadgeTone::Warning;
                refreshDetectedUrl();
                if (cleanBtn) InvalidateRect(cleanBtn,nullptr,FALSE);
                if (mergeBtn) InvalidateRect(mergeBtn,nullptr,FALSE);
            }
            InvalidateRect(window,nullptr,FALSE);
            return;
        }
        if (event!=BN_CLICKED) return;
        if (id==cleanCjkId) {
            if (!cleanCjk && !mergeLines && edit) rawValue=editValue(edit);
            cleanCjk=!cleanCjk;
            reapplyTransforms();
            InvalidateRect(cleanBtn,nullptr,FALSE);
            return;
        }
        if (id==mergeLinesId) {
            if (!cleanCjk && !mergeLines && edit) rawValue=editValue(edit);
            mergeLines=!mergeLines;
            reapplyTransforms();
            InvalidateRect(mergeBtn,nullptr,FALSE);
            return;
        }
        if (id==monoFontId) {
            useMono=!useMono;
            if (edit) SendMessageW(edit,WM_SETFONT,reinterpret_cast<WPARAM>(useMono && monoFont ? monoFont : font),TRUE);
            InvalidateRect(monoBtn,nullptr,FALSE);
            InvalidateRect(window,nullptr,FALSE);
            return;
        }
        if (id==sourceToggleId) {
            showSource=!showSource;
            layout();
            InvalidateRect(sourceBtn,nullptr,FALSE);
            return;
        }
        if (id==openUrlId && !detectedUrl.empty()) {
            ShellExecuteW(window,L"open",detectedUrl.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
            return;
        }
        if (id==pinTextId && pinAction && edit) {
            auto current=editValue(edit);
            if (!trim(current).empty()) {
                pinAction(current);
                label=L"已贴到屏幕";
                tone=BadgeTone::Success;
                InvalidateRect(window,nullptr,FALSE);
            }
            return;
        }
        if (id==paletteId) {
            auto selected=chooseColor(window,parseColor(editValue(edit)).value_or(color));
            if (selected) SetWindowTextW(edit,colorText(*selected,false,true).c_str());
            SetFocus(edit);
            return;
        }
        if (id==IDCANCEL) { done=true; return; }
        if (id!=IDOK) return;
        if (edit) value=editValue(edit);
        if (kind==Kind::Color && !parseColor(value)) {
            label=L"请输入有效的 HEX 或 RGB 颜色值";
            SetFocus(edit);
            InvalidateRect(window,nullptr,FALSE);
            return;
        }
        if (kind==Kind::Result) {
            bool ok=!value.empty() && copyText(window,value);
            label=value.empty() ? L"请输入要复制的文字" :
                ok ? L"已复制到剪贴板" : L"剪贴板暂不可用，请重试";
            tone=ok ? BadgeTone::Success : BadgeTone::Warning;
            InvalidateRect(window,nullptr,FALSE);
            return;
        }
        accepted=done=true;
    }
};

LRESULT CALLBACK dialogProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto* dialog=reinterpret_cast<Dialog*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        dialog=static_cast<Dialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        dialog->window=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(dialog));
    }
    if (!dialog) return DefWindowProcW(hwnd,msg,wp,lp);
    switch (msg) {
    case WM_CREATE: return dialog->create() ? 0 : -1;
    case WM_SIZE: dialog->layout(); return 0;
    case WM_DPICHANGED: {
        auto bounds=rect(*reinterpret_cast<const RECT*>(lp));
        dialog->fonts();
        SetWindowPos(hwnd,nullptr,bounds.x,bounds.y,bounds.w,bounds.h,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO:
        if (dialog->document()) {
            auto& min=reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize;
            min={dialog->px(360),dialog->px(240)};
        }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(hwnd,&ps);
        dialog->paint(dc);
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (wp) dialog->paint(reinterpret_cast<HDC>(wp));
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        if (reinterpret_cast<HWND>(lp)==dialog->edit) {
            auto dc=reinterpret_cast<HDC>(wp);
            SetTextColor(dc,dialog->colors.ink);
            SetBkColor(dc,dialog->colors.field);
            return reinterpret_cast<LRESULT>(dialog->fieldBrush);
        }
        break;
    case WM_DRAWITEM: dialog->drawButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp)); return TRUE;
    case WM_LBUTTONDOWN: {
        auto s=dialog->scroll();
        Pt p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (s.max>0 && s.rail.pad(dialog->px(4)).has(p)) {
            dialog->scrolling=true;
            dialog->scrollOffset=s.thumb.has(p) ? p.y-s.thumb.y : s.thumb.h/2;
            SetCapture(hwnd);
            dialog->scrollTo(p.y);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (dialog->scrolling) { dialog->scrollTo(GET_Y_LPARAM(lp)); return 0; }
        break;
    case WM_LBUTTONUP:
        if (dialog->scrolling) { ReleaseCapture(); return 0; }
        break;
    case WM_CAPTURECHANGED:
        dialog->scrolling=false;
        break;
    case DM_GETDEFID: return MAKELONG(dialog->defaultButton(),DC_HASDEFID);
    case DM_SETDEFID: return TRUE;
    case WM_COMMAND:
        dialog->command(LOWORD(wp),HIWORD(wp));
        return 0;
    case WM_CLOSE:
        dialog->done=true;
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

bool runDialog(HWND owner,Dialog& dialog) {
    static const ATOM cls=[] {
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpfnWndProc=dialogProc;
        wc.lpszClassName=dialogClass;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        return RegisterClassW(&wc);
    }();
    if (!cls) return false;
    const auto area=monitorAt(cursor(),true);
    DWORD ex=WS_EX_DLGMODALFRAME|WS_EX_CONTROLPARENT;
    if (owner && (GetWindowLongPtrW(owner,GWL_EXSTYLE)&WS_EX_TOPMOST)) ex|=WS_EX_TOPMOST;
    DWORD style=WS_CAPTION|WS_SYSMENU|WS_POPUP|WS_CLIPCHILDREN;
    if (dialog.document()) style|=WS_THICKFRAME;
    auto hwnd=CreateWindowExW(ex,MAKEINTATOM(cls),dialog.title.c_str(),style,
        area.x+area.w/2,area.y+area.h/2,1,1,owner,nullptr,GetModuleHandleW(nullptr),&dialog);
    if (!hwnd) return false;
    int logicalW=dialog.kind==Kind::Result ? (dialog.source ? 640 : 492) : dialog.document() ? 462 : 386;
    int logicalH=dialog.kind==Kind::Result ? 336 : dialog.document() ? 282 : dialog.kind==Kind::Confirm ? 114 : 132;
    RECT bounds{0,0,dialog.px(logicalW),dialog.px(logicalH)};
    AdjustWindowRectExForDpi(&bounds,style,FALSE,ex,GetDpiForWindow(hwnd));
    int w=std::min<int>(bounds.right-bounds.left,area.w),h=std::min<int>(bounds.bottom-bounds.top,area.h);
    SetWindowPos(hwnd,nullptr,area.x+(area.w-w)/2,area.y+(area.h-h)/2,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
    SendMessageW(hwnd,WM_CHANGEUISTATE,MAKEWPARAM(UIS_SET,UISF_HIDEFOCUS),0);
    const bool enabled=owner && IsWindowEnabled(owner);
    if (enabled) EnableWindow(owner,FALSE);
    ShowWindow(hwnd,SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(dialog.edit ? dialog.edit : dialog.dismiss);
    if (dialog.edit && !dialog.document()) SendMessageW(dialog.edit,EM_SETSEL,0,-1);
    MSG message{};
    int result=1;
    while (!dialog.done && (result=GetMessageW(&message,nullptr,0,0))>0) {
        if (dialog.kind==Kind::Result && message.message==WM_KEYDOWN && message.wParam==VK_RETURN &&
            down(VK_CONTROL) && IsChild(hwnd,message.hwnd)) {
            dialog.command(IDOK,BN_CLICKED);
        } else if (!IsDialogMessageW(hwnd,&message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (enabled && IsWindow(owner)) EnableWindow(owner,TRUE);
    DestroyWindow(hwnd);
    if (enabled && IsWindowVisible(owner)) SetActiveWindow(owner);
    if (!result) PostQuitMessage(static_cast<int>(message.wParam));
    return dialog.accepted;
}
}

std::optional<std::wstring> prompt(HWND owner,std::wstring_view title,std::wstring_view label,
    std::wstring_view value,bool light) {
    Dialog dialog(Kind::Input,title,label,value,L"应用",light);
    if (runDialog(owner,dialog)) return dialog.value;
    return {};
}
void showTextResult(HWND owner,std::wstring_view title,std::wstring_view value,bool copied,bool light,
    Picture source,std::function<void(std::wstring_view)> pinAction) {
    Dialog dialog(Kind::Result,title,copied ? L"已自动复制到剪贴板 · 可直接粘贴" : L"识别完成",value,L"复制文字",
        light,0,std::move(source),std::move(pinAction),copied ? BadgeTone::Success : BadgeTone::Neutral);
    runDialog(owner,dialog);
}
bool confirm(HWND owner,std::wstring_view title,std::wstring_view label,std::wstring_view action,bool light) {
    Dialog dialog(Kind::Confirm,title,label,L"",action,light);
    return runDialog(owner,dialog);
}
void showHelp(HWND owner,std::wstring_view title,std::wstring_view value,bool light) {
    Dialog dialog(Kind::Help,title,L"",value,L"关闭",light);
    runDialog(owner,dialog);
}
std::optional<Pixel> colorDialog(HWND owner,Pixel color,bool light) {
    Dialog dialog(Kind::Color,L"自定义颜色",L"支持 HEX、带透明度的 HEX 和 RGB",colorText(color,false,true),L"应用",light,color);
    if (runDialog(owner,dialog)) return parseColor(dialog.value);
    return {};
}
}
