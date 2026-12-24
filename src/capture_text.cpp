#include "capture.hpp"
#include "theme.hpp"

#include <commctrl.h>
#include <imm.h>
#include <windowsx.h>
#include <cmath>

namespace qf {
namespace {
constexpr int maxTextLength=16000;
bool leftGrip(TextGrip grip) { return grip==TextGrip::TopLeft || grip==TextGrip::BottomLeft; }
bool topGrip(TextGrip grip) { return grip==TextGrip::TopLeft || grip==TextGrip::TopRight; }
std::array<Pt,4> textOutline(Box field,float angle) {
    auto box=field.pad(1);
    std::array<Pt,4> corners={Pt{box.x,box.y},Pt{box.right()-1,box.y},
        Pt{box.right()-1,box.bottom()-1},Pt{box.x,box.bottom()-1}};
    for (auto& p:corners) p=rotatePoint(p,center(field),angle);
    return corners;
}
HFONT annotationFont(const Style& style) {
    return CreateFontW(-style.textSize(),0,0,0,style.bold ? FW_BOLD : FW_NORMAL,style.italic,FALSE,FALSE,
        DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,style.fontFace.c_str());
}
}

void Capture::beginText(Mark mark,int index) {
    if (!selection_.valid()) return;
    finishText(true);
    hideToolHint();
    HWND edit=CreateWindowExW(0,L"EDIT",mark.label.c_str(),
        WS_CHILD|ES_MULTILINE|ES_AUTOVSCROLL|ES_WANTRETURN,
        selection_.x,selection_.y,1,1,window_,nullptr,app_.instance(),nullptr);
    if (!edit) return;
    HFONT font=annotationFont(mark.style);
    if (!font || !SetWindowSubclass(edit,textProc,1,reinterpret_cast<DWORD_PTR>(this))) {
        DestroyWindow(edit);
        if (font) DeleteObject(font);
        return;
    }
    if (selectedMark_>=0 && selectedMark_<static_cast<int>(canvas_.marks().size()))
        invalidate(markRect(canvas_.marks()[selectedMark_]));
    if (index>=0 && index!=selectedMark_) invalidate(markRect(mark));
    selectedMark_=-1;
    auto bounds=mark.bounds();
    auto position=Pt{selection_.x+bounds.x,selection_.y+bounds.y};
    float angle=mark.angle;
    mark.angle=0;
    textEdit_.emplace(InlineText{edit,font,std::move(mark),index,position,{},{},{}});
    SendMessageW(edit,WM_SETFONT,reinterpret_cast<WPARAM>(font),FALSE);
    SendMessageW(edit,EM_SETLIMITTEXT,maxTextLength,0);
    layoutText();
    if (!setTextAngle(angle)) { finishText(false); return; }
    ShowWindow(edit,SW_SHOW);
    SetFocus(edit);
    int end=GetWindowTextLengthW(edit);
    SendMessageW(edit,EM_SETSEL,end,end);
    layoutChrome();
}

Mark Capture::textPreview() const {
    const auto& draft=*textEdit_;
    auto area=draft.textArea.moved({-selection_.x,-selection_.y});
    return {Tool::Text,draft.mark.style,{{area.x,area.y},{area.right(),area.bottom()}},draft.value,draft.mark.angle};
}

bool Capture::overText(Pt point) const {
    if (!textEdit_) return false;
    const auto& draft=*textEdit_;
    return draft.field.has(rotatePoint(point,center(draft.field),-draft.mark.angle));
}

bool Capture::textMouse(UINT message,Pt point) {
    if (!textEdit_ || textEdit_->mark.angle==0 || !overText(point)) return false;
    const auto& draft=*textEdit_;
    POINT local{point.x,point.y};
    MapWindowPoints(window_,draft.window,&local,1);
    WPARAM flags=MK_LBUTTON|(down(VK_SHIFT) ? MK_SHIFT : 0)|(down(VK_CONTROL) ? MK_CONTROL : 0);
    SendMessageW(draft.window,message,flags,MAKELPARAM(local.x,local.y));
    return true;
}

bool Capture::setTextAngle(float angle) {
    auto& draft=*textEdit_;
    if (angle==draft.mark.angle) return true;
    auto previousFrame=textFrame();
    float previousAngle=draft.mark.angle;
    draft.mark.angle=angle;
    if ((angle==0)!=(previousAngle==0) && !positionTextEditor()) {
        draft.mark.angle=previousAngle;
        return false;
    }
    if (angle==0) {
        updateTextBackdrop();
        InvalidateRect(draft.window,nullptr,TRUE);
    }
    invalidate(previousFrame);
    invalidate(textFrame());
    return true;
}

void Capture::refreshTextStyle() {
    auto& draft=*textEdit_;
    if (auto resized=annotationFont(draft.mark.style)) {
        SendMessageW(draft.window,WM_SETFONT,reinterpret_cast<WPARAM>(resized),FALSE);
        DeleteObject(draft.font);
        draft.font=resized;
    }
    layoutText(true);
    if (draft.mark.angle==0) InvalidateRect(draft.window,nullptr,TRUE);
}

int Capture::textGripSize() const {
    const int size=std::min(dpiScale(window_,18),std::min(selection_.w,selection_.h)/4);
    return size>=8 ? size : 0;
}

Box Capture::textEditorSpace() const {
    int size=textGripSize();
    if (!size) return selection_;
    int gap=std::min(size/4,dpiScale(window_,3));
    return selection_.pad(-size-gap);
}

std::array<Box,5> Capture::textGrips() const {
    const int size=textGripSize();
    if (!textEdit_ || !textEdit_->field.valid() || !size) return {};
    const int gap=std::min(size/4,dpiScale(monitorDpi(center(textEdit_->field)),3));
    const auto field=textEdit_->field;
    int left=field.x-size-gap,right=field.right()+gap;
    int top=field.y-size/2,bottom=field.bottom()-size/2;
    std::array<Box,5> grips={{
        {left,top,size,size},{right,top,size,size},
        {left,bottom,size,size},{right,bottom,size,size},
        {center(field).x-size/2,field.y-size-gap*2,size,size}
    }};
    if (textEdit_->mark.angle!=0) for (auto& grip:grips) {
        auto position=rotatePoint(center(grip),center(field),textEdit_->mark.angle);
        grip.x=std::clamp(position.x-size/2,selection_.x,selection_.right()-size);
        grip.y=std::clamp(position.y-size/2,selection_.y,selection_.bottom()-size);
    }
    return grips;
}

TextGrip Capture::textGripAt(Pt point) const {
    if (!textEdit_) return TextGrip::None;
    const auto grips=textGrips();
    for (size_t i=0;i<grips.size();++i)
        if (grips[i].has(point)) return static_cast<TextGrip>(i);
    return !inToolbar(point) && onTextBorder(point,textEdit_->field,textEdit_->mark.angle) ? TextGrip::Move : TextGrip::None;
}

bool Capture::onTextBorder(Pt point,Box box,float angle) const {
    if (!box.valid()) return false;
    const int hit=std::clamp(dpiScale(window_,4),3,7);
    const auto flat=rotatePoint(point,center(box),-angle);
    return box.pad(hit).has(flat) && !box.pad(angle==0 ? 0 : -1).has(flat);
}

Box Capture::textFrame() const {
    if (!textEdit_->field.valid()) return {};
    Box frame{};
    for (auto p:textOutline(textEdit_->field,textEdit_->mark.angle)) frame=together(frame,{p.x,p.y,1,1});
    for (auto grip:textGrips()) frame=together(frame,grip);
    return frame.pad(3);
}

void Capture::paintTextOutline(HDC dc,Box box,float angle) const {
    const auto color=hudAccent;
    if (angle==0) {
        const int saved=SaveDC(dc);
        IntersectClipRect(dc,selection_.x,selection_.y,selection_.right(),selection_.bottom());
        outline(dc,box.pad(1),color,1);
        RestoreDC(dc,saved);
    } else {
        using namespace Gdiplus;
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetClip(Rect(selection_.x,selection_.y,selection_.w,selection_.h),CombineModeIntersect);
        auto corners=textOutline(box,angle);
        Point polygon[4];
        for (size_t i=0;i<corners.size();++i) polygon[i]=Point(corners[i].x,corners[i].y);
        Color edge;
        edge.SetFromCOLORREF(color);
        Pen stroke(edge,1.4f);
        g.DrawPolygon(&stroke,polygon,4);
    }
}

void Capture::paintTextFrame(HDC dc) const {
    const auto& draft=*textEdit_;
    paintTextOutline(dc,draft.field,draft.mark.angle);
    if (draft.mark.angle!=0 && GetFocus()==draft.window) {
        GUITHREADINFO gui{};
        gui.cbSize=sizeof(gui);
        if (GetGUIThreadInfo(GetCurrentThreadId(),&gui) && gui.hwndCaret==draft.window) {
            using namespace Gdiplus;
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetClip(Rect(selection_.x,selection_.y,selection_.w,selection_.h),CombineModeIntersect);
            Pt origin{draft.field.x,draft.field.y};
            auto top=rotatePoint(origin+Pt{gui.rcCaret.left,gui.rcCaret.top},center(draft.field),draft.mark.angle);
            auto bottom=rotatePoint(origin+Pt{gui.rcCaret.left,gui.rcCaret.bottom},center(draft.field),draft.mark.angle);
            Pen halo(Color(210,22,24,31),2.6f);
            g.DrawLine(&halo,top.x,top.y,bottom.x,bottom.y);
            Pen caret(Color(255,237,240,249),1.25f);
            g.DrawLine(&caret,top.x,top.y,bottom.x,bottom.y);
        }
    }
    auto grips=textGrips();
    for (size_t i=0;i<grips.size();++i) {
        auto grip=static_cast<TextGrip>(i);
        drawTextGrip(dc,grips[i],grip,light_,drag_==Drag::Text ? grip==activeTextGrip_ : grips[i].has(point_),
            draft.mark.angle);
    }
}

void Capture::updateTextBackdrop() {
    auto& draft=*textEdit_;
    const auto field=draft.field;
    Image backing(field.w,field.h);
    auto dc=backing.dc();
    const int saved=SaveDC(dc);
    SetViewportOrgEx(dc,-field.x,-field.y,nullptr);
    paintSelection(dc,selection_,field);
    RestoreDC(dc,saved);
    if (draft.mark.style.textBackground) {
        auto area=draft.textArea.moved({-field.x,-field.y});
        Gdiplus::Graphics graphics(dc);
        Gdiplus::SolidBrush tint(Gdiplus::Color(218,18,24,42));
        graphics.FillRectangle(&tint,area.x,area.y,area.w,area.h);
    }
    GdiFlush();
    // The native edit uses the underlying screenshot as its background brush.
    // It can repaint removed characters without covering the captured pixels.
    auto bitmap=static_cast<HBITMAP>(GetCurrentObject(dc,OBJ_BITMAP));
    if (auto brush=CreatePatternBrush(bitmap)) {
        if (draft.backdrop) DeleteObject(draft.backdrop);
        draft.backdrop=brush;
    }
}

void Capture::layoutText(bool updateBackdrop) {
    auto& draft=*textEdit_;
    int length=std::min(GetWindowTextLengthW(draft.window),maxTextLength);
    draft.value.resize(length+1);
    length=GetWindowTextW(draft.window,draft.value.data(),length+1);
    draft.value.resize(length);

    auto dc=buffer_->dc();
    auto previous=SelectObject(dc,draft.font);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc,&metrics);
    int line=std::max(1,static_cast<int>(metrics.tmHeight));
    auto space=textEditorSpace();
    int pad=std::min({dpiScale(window_,3),space.w/6,space.h/6});
    int minWidth=std::min(space.w,std::max(dpiScale(window_,88),line*2)+pad*2);
    int minHeight=std::min(space.h,std::max(line+pad*2+2,textGripSize()+2));
    const bool cornerDrag=drag_==Drag::Text && (leftGrip(activeTextGrip_) || activeTextGrip_==TextGrip::TopRight || activeTextGrip_==TextGrip::BottomRight);
    const bool fixRight=cornerDrag && leftGrip(activeTextGrip_);
    const bool fixBottom=cornerDrag && topGrip(activeTextGrip_);
    int x=std::clamp(cornerDrag ? before_.x : draft.position.x-pad,space.x,space.right()-minWidth);
    int y=std::clamp(cornerDrag ? before_.y : draft.position.y-pad,space.y,space.bottom()-minHeight);
    int right=fixRight ? std::max(before_.right(),space.x+minWidth) : space.right();
    int bottom=fixBottom ? std::max(before_.bottom(),space.y+minHeight) : space.bottom();
    int availableWidth=fixRight ? right-space.x : right-x;
    int availableHeight=fixBottom ? bottom-space.y : bottom-y;
    int oldWidth=draft.index>=0 ? draft.mark.bounds().w+pad*2 : 0;
    int maxWidth=std::min(availableWidth,std::max({dpiScale(window_,420),minWidth,oldWidth}));

    constexpr UINT measure=DT_CALCRECT|DT_NOPREFIX|DT_EDITCONTROL|DT_EXPANDTABS;
    RECT natural{};
    DrawTextW(dc,draft.value.c_str(),length,&natural,measure);
    int width=std::clamp(static_cast<int>(natural.right)+pad*2+line/2,minWidth,maxWidth);
    if (oldWidth) width=std::clamp(std::max(width,oldWidth),minWidth,maxWidth);
    RECT wrapped{0,0,width-pad*2,0};
    DrawTextW(dc,draft.value.c_str(),length,&wrapped,measure|DT_WORDBREAK);
    SelectObject(dc,previous);
    int trailingLine=draft.value.ends_with(L'\n') ? line : 0;
    int height=std::clamp(static_cast<int>(wrapped.bottom)+trailingLine+pad*2+2,minHeight,availableHeight);
    Box field{fixRight ? right-width : x,fixBottom ? bottom-height : y,width,height};
    if (cornerDrag) {
        if (draft.mark.angle!=0) {
            Pt fixedBefore{fixRight ? before_.right() : before_.x,fixBottom ? before_.bottom() : before_.y};
            Pt fixedAfter{fixRight ? field.right() : field.x,fixBottom ? field.bottom() : field.y};
            auto target=rotatePoint(fixedBefore,center(before_),draft.mark.angle);
            auto current=rotatePoint(fixedAfter,center(field),draft.mark.angle);
            field=field.moved(target-current);
            field.x=std::clamp(field.x,space.x,space.right()-field.w);
            field.y=std::clamp(field.y,space.y,space.bottom()-field.h);
        }
        draft.position={field.x+pad,field.y+pad};
    }
    placeTextField(field,pad,updateBackdrop);
}

bool Capture::positionTextEditor() {
    const auto& draft=*textEdit_;
    auto field=draft.field;
    if (draft.mark.angle!=0) {
        // The edit keeps focus outside the client area while the canvas displays the rotated text.
        field.x=-field.w-1;
        field.y=-field.h-1;
    }
    return SetWindowPos(draft.window,nullptr,field.x,field.y,field.w,field.h,
        SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOREDRAW|SWP_NOCOPYBITS)!=FALSE;
}

void Capture::placeTextField(Box field,int pad,bool refresh) {
    auto& draft=*textEdit_;
    if (field.x==draft.field.x && field.y==draft.field.y && field.w==draft.field.w && field.h==draft.field.h) {
        if (draft.mark.angle!=0) invalidate(textFrame());
        else if (refresh) updateTextBackdrop();
        return;
    }
    auto previousFrame=textFrame();
    draft.field=field;
    draft.textArea=field.pad(-pad);
    if (draft.mark.angle==0) updateTextBackdrop();
    positionTextEditor();
    RECT format=draft.textArea.moved({-field.x,-field.y}).win();
    SendMessageW(draft.window,EM_SETRECT,0,reinterpret_cast<LPARAM>(&format));
    SendMessageW(draft.window,EM_SCROLLCARET,0,0);
    if (draft.mark.angle==0) InvalidateRect(draft.window,nullptr,TRUE);
    invalidate(previousFrame);
    invalidate(textFrame());
}

void Capture::dragText(Pt point) {
    if (activeTextGrip_==TextGrip::Move) {
        auto& draft=*textEdit_;
        const auto space=textEditorSpace();
        const auto position=Pt{before_.x,before_.y}+(point-anchor_);
        auto field=Box{position.x,position.y,draft.field.w,draft.field.h};
        field.x=std::clamp(field.x,space.x,std::max(space.x,space.right()-field.w));
        field.y=std::clamp(field.y,space.y,std::max(space.y,space.bottom()-field.h));
        const Pt delta{field.x-draft.field.x,field.y-draft.field.y};
        const int pad=draft.textArea.x-draft.field.x;
        draft.translation=draft.translation+delta;
        draft.position={field.x+pad,field.y+pad};
        placeTextField(field,pad);
        return;
    }
    if (activeTextGrip_==TextGrip::Rotate) {
        auto pivot=center(before_);
        auto start=anchor_-pivot,end=point-pivot;
        if (std::max(std::abs(end.x),std::abs(end.y))<3) return;
        float motion=static_cast<float>((std::atan2(end.y,end.x)-std::atan2(start.y,start.x))*57.2957795);
        float angle=std::remainder(textAngleBeforeDrag_+motion,360.f);
        setTextAngle(std::abs(angle)<0.5f ? 0.f : angle);
        return;
    }
    auto delta=rotatePoint(point-anchor_,{},-textAngleBeforeDrag_);
    int horizontal=leftGrip(activeTextGrip_) ? -delta.x : delta.x;
    int vertical=topGrip(activeTextGrip_) ? -delta.y : delta.y;
    int distance=std::abs(horizontal)>=std::abs(vertical) ? horizontal : vertical;
    resizeTool(textSizeBeforeDrag_+distance/2);
}

bool Capture::finishText(bool accept) {
    if (!textEdit_) return false;
    if (accept && textEdit_->composing) {
        auto edit=textEdit_->window;
        if (auto context=ImmGetContext(edit)) {
            ImmNotifyIME(context,NI_COMPOSITIONSTR,CPS_COMPLETE,0);
            ImmReleaseContext(edit,context);
        }
    }
    if (accept) layoutText();
    if (drag_==Drag::Text) {
        drag_=Drag::None;
        activeTextGrip_=TextGrip::None;
        ReleaseCapture();
    }
    auto frame=textFrame();
    auto draft=std::move(*textEdit_);
    textEdit_.reset();
    DestroyWindow(draft.window);
    DeleteObject(draft.font);
    if (draft.backdrop) DeleteObject(draft.backdrop);
    if (GetActiveWindow()==window_) SetFocus(window_);
    invalidate(frame);
    if (draft.index>=0) invalidate(markRect(canvas_.marks()[draft.index]));
    layoutChrome();
    if (!accept) return false;
    bool sameText=false;
    if (draft.index>=0) {
        const auto& original=canvas_.marks()[draft.index];
        sameText=draft.value==original.label && draft.mark.style==original.style && draft.mark.angle==original.angle;
        if (sameText && !draft.translation.x && !draft.translation.y) {
            selectedMark_=draft.index;
            return false;
        }
    }

    if (sameText || !trim(draft.value).empty()) {
        if (sameText) draft.mark.move(draft.translation);
        else {
            Box textArea=draft.textArea.moved({-selection_.x,-selection_.y});
            draft.mark.points={{textArea.x,textArea.y},{textArea.right(),textArea.bottom()}};
            draft.mark.label=std::move(draft.value);
        }
        invalidate(markRect(draft.mark));
        if (draft.index>=0) canvas_.change(draft.index,std::move(draft.mark));
        else canvas_.add(std::move(draft.mark));
        selectedMark_=draft.index>=0 ? draft.index : static_cast<int>(canvas_.marks().size())-1;
    } else if (draft.index>=0) canvas_.erase(draft.index);
    else return false;
    invalidate(toolbar_.bounds);
    return true;
}

LRESULT Capture::textColors(HDC dc) const {
    auto pixel=textEdit_->mark.style.color;
    SetTextColor(dc,RGB((pixel>>16)&255,(pixel>>8)&255,pixel&255));
    SetBkMode(dc,TRANSPARENT);
    POINT origin{};
    LPtoDP(dc,&origin,1);
    SetBrushOrgEx(dc,origin.x,origin.y,nullptr);
    return reinterpret_cast<LRESULT>(textEdit_->backdrop ? textEdit_->backdrop : GetStockObject(NULL_BRUSH));
}

LRESULT CALLBACK Capture::textProc(HWND edit,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    auto& capture=*reinterpret_cast<Capture*>(data);
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(edit,textProc,id);
    if (auto& draft=capture.textEdit_; draft && draft->window==edit) {
        if (msg==WM_IME_STARTCOMPOSITION) draft->composing=true;
        if (msg==WM_IME_ENDCOMPOSITION) draft->composing=false;
        const bool resize=msg==WM_MOUSEWHEEL && (GET_KEYSTATE_WPARAM(wp)&MK_CONTROL);
        if (!draft->composing && (msg==WM_KEYDOWN || resize)) {
            try {
                if (resize) {
                    capture.wheel(GET_WHEEL_DELTA_WPARAM(wp)/WHEEL_DELTA);
                    return 0;
                }
                if (wp==VK_ESCAPE || (wp==VK_RETURN && down(VK_CONTROL))) {
                    capture.finishText(wp!=VK_ESCAPE);
                    return 0;
                }
                auto& options=capture.app_.opts;
                if (options.pressed(L"save",wp) || options.pressed(L"quick",wp) || options.pressed(L"pin",wp)) {
                    capture.key(wp);
                    return 0;
                }
            } catch (const std::exception&) {
                capture.app_.notify(L"无法完成文字标注。");
                return 0;
            }
        }
    }
    if (capture.textEdit_ && capture.textEdit_->window==edit && capture.textEdit_->mark.angle!=0) {
        const auto& draft=*capture.textEdit_;
        bool mouse=msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK || msg==WM_LBUTTONUP || msg==WM_MOUSEMOVE;
        if (mouse) {
            POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            MapWindowPoints(edit,capture.window_,&point,1);
            auto flat=rotatePoint({point.x,point.y},center(draft.field),-draft.mark.angle)-Pt{draft.field.x,draft.field.y};
            lp=MAKELPARAM(flat.x,flat.y);
        }
        if (msg==WM_IME_STARTCOMPOSITION || msg==WM_IME_COMPOSITION) {
            if (auto context=ImmGetContext(edit)) {
                POINT native{};
                GetCaretPos(&native);
                auto caret=rotatePoint({draft.field.x+native.x,draft.field.y+native.y},
                    center(draft.field),draft.mark.angle);
                POINT anchor{caret.x,caret.y};
                MapWindowPoints(capture.window_,edit,&anchor,1);
                COMPOSITIONFORM composition{CFS_FORCE_POSITION,anchor,{}};
                ImmSetCompositionWindow(context,&composition);
                CANDIDATEFORM candidate{0,CFS_CANDIDATEPOS,{anchor.x,anchor.y+draft.mark.style.textSize()},{}};
                ImmSetCandidateWindow(context,&candidate);
                ImmReleaseContext(edit,context);
            }
        }
        auto result=DefSubclassProc(edit,msg,wp,lp);
        if (capture.textEdit_ && capture.textEdit_->window==edit &&
            (mouse || msg==WM_KEYDOWN || msg==EM_SETSEL || msg==WM_SETFOCUS || msg==WM_KILLFOCUS))
            capture.invalidate(capture.textFrame());
        return result;
    }
    return DefSubclassProc(edit,msg,wp,lp);
}
}
