#include "capture.hpp"
#include "dialog.hpp"
#include "pin.hpp"
#include "theme.hpp"

#include <UIAutomation.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <cmath>
#include <sstream>

using Microsoft::WRL::ComPtr;

namespace qf {
namespace {
constexpr int toolBase=100;
constexpr int paletteBase=200;
constexpr Pixel dimBase=solid(11,12,17);
enum Command { Copy=1, Save, PinIt, Quick, Ocr, Barcode, Undo, Redo, More, Cancel,
    Refresh, Radius, Ratio, SetSize, Cursor, RemoveAll, Print, Share, External,
    Border, Shadow, Apply, UseDip, RecordGif, ToolSize, Fill, Dashes, Round, Both,
    TextFill, TextOutline, TextBold, TextItalic, TextFont, CustomColor, RegionBox, RegionCircle, EraseClick, EraseBox };
constexpr UINT hoverTimer=101, hintTimer=102;
constexpr UINT hoverDelayMs=55;
constexpr std::array shapeTools={Tool::Rectangle,Tool::RoundBox,Tool::Ellipse,Tool::Number};
constexpr std::array pathTools={Tool::Arrow,Tool::Line,Tool::Polyline};
constexpr std::array effectTools={Tool::Pixelate,Tool::Blur};
constexpr std::array toolIcons={CaptureIcon::Select,CaptureIcon::Rectangle,CaptureIcon::Ellipse,CaptureIcon::Line,
    CaptureIcon::Arrow,CaptureIcon::Pen,CaptureIcon::Marker,CaptureIcon::Mosaic,CaptureIcon::Blur,
    CaptureIcon::Text,CaptureIcon::Number,CaptureIcon::RoundBox,CaptureIcon::Mosaic,CaptureIcon::Erase,CaptureIcon::Polyline};
static_assert(toolIcons.size()==static_cast<size_t>(Tool::Count));
struct TextFace { const wchar_t* family; const wchar_t* label; };
constexpr TextFace textFaces[]={{L"Microsoft YaHei UI",L"微软雅黑"},{
    L"Segoe UI",L"Segoe UI"},{L"SimSun",L"宋体"},{L"Consolas",L"Consolas"}};

CaptureButton toolButton(Tool tool,bool option=false) {
    int index=static_cast<int>(tool);
    return {toolBase+index,toolIcons[index],toolName(tool),option ? 27 : 28};
}

bool freehand(Tool t, const Style& s) { return t==Tool::Pen || (t==Tool::Marker && !s.fill); }
bool sameBounds(Box a,Box b) { return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h; }
int64_t boxArea(Box a) { return static_cast<int64_t>(a.w)*a.h; }
bool encloses(Box outer,Box inner) { return inner.valid() && sameBounds(clip(outer,inner),inner); }

bool navigationRow(int type,Box area,UINT dpi) {
    return (type==UIA_ButtonControlTypeId || type==UIA_HyperlinkControlTypeId || type==UIA_MenuItemControlTypeId) &&
        area.h>=dpiScale(dpi,16) && area.h<=dpiScale(dpi,64) &&
        area.w>=dpiScale(dpi,140) && area.w>=4*area.h;
}

bool independentlyInteractive(int type) {
    switch (type) {
    case UIA_ButtonControlTypeId: case UIA_HyperlinkControlTypeId: case UIA_MenuItemControlTypeId:
    case UIA_CheckBoxControlTypeId: case UIA_RadioButtonControlTypeId: case UIA_SplitButtonControlTypeId:
    case UIA_EditControlTypeId: case UIA_ComboBoxControlTypeId: case UIA_SliderControlTypeId:
        return true;
    default: return false;
    }
}

Box navigationGroupAt(std::vector<Box>& rows,Pt point,UINT dpi) {
    if (rows.size()<3) return {};
    std::stable_sort(rows.begin(),rows.end(),[](Box a,Box b) { return a.y<b.y; });
    const int alignment=dpiScale(dpi,8);
    Box group=rows.front(), last=group;
    int count=1;
    for (size_t i=1;i<rows.size();++i) {
        const auto row=rows[i];
        if (sameBounds(last,row)) continue;
        const int gap=row.y-last.bottom();
        if (gap>=0 && gap<=std::min(row.h,last.h)/3 &&
            std::abs(row.x-group.x)<=alignment && std::abs(row.right()-group.right())<=alignment &&
            std::abs(row.h-last.h)<=std::min(row.h,last.h)/3) {
            group=together(group,row);
            ++count;
        } else {
            if (count>=3 && group.has(point)) return group;
            group=row;
            count=1;
        }
        last=row;
    }
    return count>=3 && group.has(point) ? group : Box{};
}

bool distinctNavigationGroup(Box group,Box container,UINT dpi) {
    const int margin=dpiScale(dpi,16);
    return group.valid() && (container.h-group.h>margin || container.w-group.w>margin);
}

bool nativePushButton(HWND window) {
    wchar_t cls[32]{};
    if (!GetClassNameW(window,cls,static_cast<int>(std::size(cls))) || lstrcmpiW(cls,L"Button")!=0) return false;
    const auto type=GetWindowLongPtrW(window,GWL_STYLE)&BS_TYPEMASK;
    return type==BS_PUSHBUTTON || type==BS_DEFPUSHBUTTON || type==BS_OWNERDRAW;
}

std::optional<HoverHierarchy> nativeNavigationAt(HWND native,const std::vector<Box>& path,Pt screen,UINT dpi) {
    const bool onRow=path.size()>1 && navigationRow(UIA_ButtonControlTypeId,path.back(),dpi) && nativePushButton(native);
    const auto container=onRow ? GetAncestor(native,GA_PARENT) : native;
    if (!container) return {};
    const auto bounds=path[path.size()-(onRow ? 2 : 1)];
    std::vector<Box> rows;
    int remaining=64;
    for (HWND child=GetWindow(container,GW_CHILD);child && remaining>0;child=GetWindow(child,GW_HWNDNEXT),--remaining) {
        if (!IsWindowVisible(child) || !nativePushButton(child)) continue;
        const auto area=clip(windowBox(child,true),bounds);
        if (navigationRow(UIA_ButtonControlTypeId,area,dpi)) rows.push_back(area);
    }
    const auto group=navigationGroupAt(rows,screen,dpi);
    if (!group.valid() || (onRow && !encloses(group,path.back()))) return {};

    HoverHierarchy result{path};
    if (onRow) result.boxes.pop_back();
    if (distinctNavigationGroup(group,result.boxes.back(),dpi)) result.boxes.push_back(group);
    if (onRow) {
        result.boxes.push_back(path.back());
        result.navigationRow=static_cast<int>(result.boxes.size())-1;
    }
    return result;
}

bool inNavigationWhitespace(const Image& image,Box row,Pt point,UINT dpi) {
    // A frozen frame shows the ink of a label even when UIA exposes only the full-width button.
    // Ignore widget edges and compare vertical neighbors so flat fills and gentle gradients count as whitespace.
    const int inset=dpiScale(dpi,5);
    const auto interior=clip({row.x+inset,row.y+row.h/4,row.w-2*inset,row.h-2*(row.h/4)},image.bounds());
    int first=interior.right(),last=interior.x-1;
    for (int y=interior.y+1;y<interior.bottom();++y) {
        for (int x=interior.x;x<interior.right();++x) {
            const auto a=image.at(x,y), b=image.at(x,y-1);
            if (std::abs(int(a&255)-int(b&255))<28 &&
                std::abs(int((a>>8)&255)-int((b>>8)&255))<28 &&
                std::abs(int((a>>16)&255)-int((b>>16)&255))<28) continue;
            first=std::min(first,x);
            last=std::max(last,x);
        }
    }
    const int padding=std::max(dpiScale(dpi,12),row.h/2);
    return first<=last && (point.x<first-padding || point.x>last+padding);
}

HoverHierarchy elementsAt(HWND target,HWND native,std::vector<Box> path,Pt screen) {
    HoverHierarchy best{path};
    const auto dpi=dpiAt(screen);
    if (auto group=nativeNavigationAt(native,path,screen,dpi)) return std::move(*group);
    const auto deadline=GetTickCount64()+280;
    ComPtr<IUIAutomation> autoUi;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation8,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&autoUi)))) return best;
    ComPtr<IUIAutomation2> fast;
    if (SUCCEEDED(autoUi.As(&fast))) {
        fast->put_ConnectionTimeout(180);
        fast->put_TransactionTimeout(180);
    }
    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationCondition> raw;
    if (FAILED(autoUi->CreateCacheRequest(&cache)) || FAILED(autoUi->get_RawViewCondition(&raw)) ||
        FAILED(cache->put_TreeFilter(raw.Get())) || FAILED(cache->put_TreeScope(TreeScope_Children)) ||
        FAILED(cache->AddProperty(UIA_BoundingRectanglePropertyId)) || FAILED(cache->AddProperty(UIA_IsOffscreenPropertyId)) ||
        FAILED(cache->AddProperty(UIA_ControlTypePropertyId)))
        return best;

    // Start at the captured window so UI Automation never sees the screenshot overlay as the hit.
    int remaining=48;
    auto consider=[&](int row) {
        if (boxArea(path.back())<boxArea(best.boxes.back()) ||
            (sameBounds(path.back(),best.boxes.back()) &&
                (path.size()>best.boxes.size() || (path.size()==best.boxes.size() && row>best.navigationRow))))
            best={path,row};
    };
    auto visit=[&](auto&& visit,IUIAutomationElement* parent,int depth,int row) -> void {
        if (depth>=32 || remaining<=0 || GetTickCount64()>=deadline) return;
        --remaining;
        ComPtr<IUIAutomationElement> snapshot;
        ComPtr<IUIAutomationElementArray> children;
        int count=0;
        if (FAILED(parent->BuildUpdatedCache(cache.Get(),&snapshot)) || !snapshot ||
            FAILED(snapshot->GetCachedChildren(&children)) || !children || FAILED(children->get_Length(&count))) return;

        struct Hit { ComPtr<IUIAutomationElement> element; Box bounds; CONTROLTYPEID type; bool navigation; };
        std::vector<Hit> hits;
        std::vector<Box> rows;
        for (int i=0;i<count && GetTickCount64()<deadline;++i) {
            ComPtr<IUIAutomationElement> child;
            if (FAILED(children->GetElement(i,&child)) || !child) continue;
            RECT bounds{};
            child->get_CachedBoundingRectangle(&bounds);
            auto area=rect(bounds);
            BOOL offscreen=FALSE;
            CONTROLTYPEID type=0;
            bool navigation=false;
            if (area.valid()) {
                child->get_CachedIsOffscreen(&offscreen);
                area=clip(area,path.back());
                if (offscreen || !area.valid()) continue;
                child->get_CachedControlType(&type);
                navigation=navigationRow(type,area,dpi);
                if (navigation) rows.push_back(area);
                if (!area.has(screen)) continue;
            } else {
                // Layout groups can have no bounds of their own and still expose visible children.
                area=path.back();
            }
            hits.push_back({std::move(child),area,type,navigation});
        }
        const auto group=navigationGroupAt(rows,screen,dpi);
        const bool distinctGroup=distinctNavigationGroup(group,path.back(),dpi);
        if (distinctGroup) {
            path.push_back(group);
            consider(row);
            path.pop_back();
        }
        std::stable_sort(hits.begin(),hits.end(),[](const Hit& a,const Hit& b) {
            return boxArea(a.bounds)<boxArea(b.bounds);
        });
        for (const auto& hit:hits) {
            const bool inGroup=distinctGroup && hit.navigation && encloses(group,hit.bounds);
            if (inGroup) path.push_back(group);
            const bool narrows=!sameBounds(hit.bounds,path.back());
            if (narrows) path.push_back(hit.bounds);
            int childRow=row;
            if (hit.navigation && path.size()>1) childRow=static_cast<int>(path.size())-1;
            else if (narrows && independentlyInteractive(hit.type)) childRow=-1;
            consider(childRow);
            visit(visit,hit.element.Get(),depth+1,childRow);
            if (narrows) path.pop_back();
            if (inGroup) path.pop_back();
        }
    };
    auto search=[&](HWND window) {
        ComPtr<IUIAutomationElement> root;
        if (GetTickCount64()<deadline && SUCCEEDED(autoUi->ElementFromHandle(window,&root)) && root)
            visit(visit,root.Get(),0,-1);
    };
    if (native!=target) {
        search(native);
        if (!sameBounds(best.boxes.back(),path.back())) return best;
        path.resize(1);
    }
    search(target);
    return best;
}
}

void registerCapture(HINSTANCE instance) {
    WNDCLASSW wc{};
    wc.style=CS_DBLCLKS;
    wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,IDC_CROSS);
    wc.lpfnWndProc=Capture::windowProc;
    wc.lpszClassName=L"QuickFrame.Frame";
    RegisterClassW(&wc);
}
Capture::Capture(App& app, Request request) : app_(app), request_(std::move(request)) {
    if (!app.captureDefaults.initialized) {
        for (size_t i=0;i<styles_.size();++i) styles_[i].color=app.opts.palette.front();
        styles_[static_cast<size_t>(Tool::Marker)].color=app.opts.palette.size()>3 ? app.opts.palette[3] : solid(255,209,74);
        styles_[static_cast<size_t>(Tool::Marker)].width=6;
        styles_[static_cast<size_t>(Tool::Text)].width=6;
        styles_[static_cast<size_t>(Tool::Number)].width=defaultNumberWidth;
        styles_[static_cast<size_t>(Tool::Pixelate)].width=defaultMosaicSize/2;
        styles_[static_cast<size_t>(Tool::Blur)].width=16;
        app.captureDefaults.styles=styles_;
        app.captureDefaults.shape=shape_;
        app.captureDefaults.path=path_;
        app.captureDefaults.effect=effect_;
        app.captureDefaults.initialized=true;
    } else {
        styles_=app.captureDefaults.styles;
        shape_=app.captureDefaults.shape;
        path_=app.captureDefaults.path;
        effect_=app.captureDefaults.effect;
    }
    rgb_=app.opts.colorFormat!=0;
    light_=app.opts.lightUi();
}
Capture::~Capture() {
    if (window_) DestroyWindow(window_);
    if (textEdit_) {
        DeleteObject(textEdit_->font);
        if (textEdit_->backdrop) DeleteObject(textEdit_->backdrop);
    }
    if (font_) DeleteObject(font_);
    if (badgeFont_) DeleteObject(badgeFont_);
}
BOOL CALLBACK Capture::addWindow(HWND window,LPARAM param) {
    auto& self=*reinterpret_cast<Capture*>(param);
    if (!IsWindowVisible(window) || IsIconic(window) || window==self.window_ ||
        window==self.app_.host() || window==GetShellWindow()) return TRUE;
    DWORD cloak=0;
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloak,sizeof(cloak))) && cloak) return TRUE;
    wchar_t cls[70]{};
    GetClassNameW(window,cls,static_cast<int>(std::size(cls)));
    if (wcscmp(cls,L"Progman")==0 || wcscmp(cls,L"WorkerW")==0) return TRUE;
    auto bounds=windowBox(window);
    if (bounds.valid()) self.targets_.push_back({window,bounds});
    return TRUE;
}
bool Capture::show() {
    desktop_=desktop();
    if (!desktop_.valid()) return false;
    auto screenPoint=cursor();
    point_=screenPoint-Pt{desktop_.x,desktop_.y};
    mouse_=std::make_unique<CursorSample>();
    if (request_.pin) {
        auto pin=request_.pin;
        alphaBoard_=true;
        bool editing=request_.send==Send::Apply;
        auto image=editing ? pin->image : pin->picture();
        if (!image) return false;
        auto monitor=monitorAt(screenPoint,true).moved({-desktop_.x,-desktop_.y});
        double scale=std::min({1.0,(monitor.w-24.0)/image->width(),(monitor.h-125.0)/image->height()});
        if (scale<1 && editing && !pin->annotations.marks().empty()) {
            image=pin->picture();
            editing=false;
        }
        int w=std::max(1,static_cast<int>(image->width()*scale));
        int h=std::max(1,static_cast<int>(image->height()*scale));
        selection_={monitor.x+(monitor.w-w)/2,monitor.y+100+std::max(0,(monitor.h-h-116)/2),w,h};
        frame_=std::make_shared<Image>(desktop_.w,desktop_.h);
        frame_->fill(0);
        if (scale<1) image=image->scaled(w,h,true);
        frame_->copy(*image,image->bounds(),{selection_.x,selection_.y});
        if (editing) canvas_=pin->annotations;
        selectionFinished_=true;
        if (request_.send==Send::PinCrop || request_.send==Send::PinThumb) {
            targets_.push_back({nullptr,selection_});
            selectionFinished_=false;
        }
    } else if (request_.which==Which::Whiteboard || request_.which==Which::Transparent) {
        alphaBoard_=request_.which==Which::Transparent;
        frame_=std::make_shared<Image>(desktop_.w,desktop_.h);
        frame_->fill(alphaBoard_ ? 0 : solid(255,255,255));
        selection_=monitorAt(screenPoint).moved({-desktop_.x,-desktop_.y});
        selectionFinished_=true;
        tool_=Tool::Pen;
    } else if (request_.which==Which::Replay && !app_.history().empty()) {
        historyIndex_=static_cast<int>(app_.history().size())-1;
        frame_=grab(desktop_);
        replay_=app_.history().back();
        selection_=clip(replay_->area.moved({-desktop_.x,-desktop_.y}),{0,0,desktop_.w,desktop_.h});
        if (!selection_.valid()) selection_={20,110,240,160};
        selectionFinished_=true;
        if (auto saved=decode(replay_->path)) frame_->copy(*saved,saved->bounds(),{selection_.x,selection_.y});
    } else {
        frame_=grab(desktop_);
        if (request_.area.valid()) {
            selection_=clip(request_.area.moved({-desktop_.x,-desktop_.y}),{0,0,desktop_.w,desktop_.h});
            selectionFinished_=selection_.valid();
        }
        EnumWindows(addWindow,reinterpret_cast<LPARAM>(this));
    }
    if (!frame_) return false;
    dim_=std::make_shared<Image>(desktop_.w,desktop_.h);
    buffer_=std::make_shared<Image>(desktop_.w,desktop_.h);
    for (size_t i=0;i<frame_->count();++i) {
        Pixel c=frame_->pixels()[i];
        dim_->pixels()[i]=dimBase+((c & 0xfefefeu)>>1);
    }
    window_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,L"QuickFrame.Frame",L"QuickFrame · 截图工作台",
        WS_POPUP|WS_CLIPCHILDREN,desktop_.x,desktop_.y,desktop_.w,desktop_.h,nullptr,nullptr,app_.instance(),this);
    if (!window_) return false;
    UINT dpi=monitorDpi(point_);
    fontFor(dpi);
    layoutChrome();
    updateHover();
    magPrevious_=magnifier();
    ShowWindow(window_,SW_SHOW);
    SetForegroundWindow(window_);
    SetFocus(window_);
    UpdateWindow(window_);
    return true;
}
LRESULT CALLBACK Capture::windowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto* self=reinterpret_cast<Capture*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        self=static_cast<Capture*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
    try { return self->message(msg,wp,lp); }
    catch (const std::exception&) {
        if (msg==WM_PAINT) ValidateRect(hwnd,nullptr);
        self->app_.notify(L"截图工作台遇到错误");
        self->app_.finishCapture(false);
        return 0;
    }
}
LRESULT Capture::message(UINT msg,WPARAM wp,LPARAM lp) {
    switch (msg) {
    case WM_NCDESTROY:
        SetWindowLongPtrW(window_,GWLP_USERDATA,0);
        window_=nullptr;
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(window_,&ps);
        try { paint(dc,rect(ps.rcPaint)); }
        catch (...) { EndPaint(window_,&ps); throw; }
        EndPaint(window_,&ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        if (frame_ && wp) paint(reinterpret_cast<HDC>(wp),frame_->bounds());
        return 0;
    case WM_COMMAND:
        if (textEdit_ && reinterpret_cast<HWND>(lp)==textEdit_->window && HIWORD(wp)==EN_CHANGE) layoutText();
        return 0;
    case WM_CTLCOLOREDIT:
        if (textEdit_ && reinterpret_cast<HWND>(lp)==textEdit_->window) return textColors(reinterpret_cast<HDC>(wp));
        break;
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP: {
        const bool textDrag=drag_==Drag::Text || (draggingSlider_ && textEdit_) ||
            (preview_ && preview_->tool==Tool::Text);
        Pt point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (msg==WM_MOUSEMOVE) move(point);
        else release(point);
        // Clear the previous text position and paint the new one before processing more input.
        if (textDrag && window_) RedrawWindow(window_,nullptr,nullptr,RDW_UPDATENOW|RDW_ALLCHILDREN);
        return 0;
    }
    case WM_LBUTTONDOWN: press({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}); return 0;
    case WM_LBUTTONDBLCLK:
        point_={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (inToolbar(point_) || textGripAt(point_)!=TextGrip::None || textMouse(WM_LBUTTONDBLCLK,point_)) return 0;
        if (tool_==Tool::Polyline && polyline_) { resetMark(); return 0; }
        if (tool_==Tool::Select && selection_.has(point_) && !inToolbar(point_)) {
            int index=canvas_.hit(point_-Pt{selection_.x,selection_.y});
            if (index>=0 && canvas_.marks()[index].tool==Tool::Text) {
                beginText(canvas_.marks()[index],index);
            } else if (index<0) send(Send::Clipboard);
        }
        return 0;
    case WM_MBUTTONUP: send(Send::Pin); return 0;
    case WM_RBUTTONUP:
        point_={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (inToolbar(point_)) {
            act(More);
            return 0;
        }
        if (textEdit_) { finishText(true); return 0; }
        if (polyline_) { resetMark(); return 0; }
        if (tool_!=Tool::Select) { selectTool(Tool::Select); return 0; }
        if (selectionFinished_ && !request_.pin) {
            canvas_.clear();
            selectedMark_=-1;
            setSelection({},false);
            updateHover();
        } else app_.finishCapture(false);
        return 0;
    case WM_MOUSEWHEEL: wheel(GET_WHEEL_DELTA_WPARAM(wp)/WHEEL_DELTA); return 0;
    case WM_CAPTURECHANGED:
        draggingSlider_=false;
        if (drag_==Drag::Text) {
            drag_=Drag::None;
            activeTextGrip_=TextGrip::None;
            if (textEdit_) invalidate(textFrame());
        } else if (preview_ && drag_!=Drag::None) {
            invalidate(markRect(*preview_));
            if (stamp_) invalidate(markRect(*stamp_));
            preview_.reset();
            stamp_.reset();
            drag_=Drag::None;
        }
        break;
    case WM_KEYDOWN: key(wp); return 0;
    case WM_SYSKEYDOWN:
        if (wp==VK_F4) { app_.finishCapture(false); return 0; }
        if (wp==VK_MENU) {
            alt_=true;
            magPrevious_=magnifier();
            invalidate(magPrevious_);
            return 0;
        }
        key(wp);
        return 0;
    case WM_SYSKEYUP:
    case WM_KEYUP:
        if (wp==VK_MENU) { alt_=false; invalidate(magPrevious_); return 0; }
        break;
    case WM_TIMER:
        if (wp==hoverTimer) {
            KillTimer(window_,hoverTimer);
            hoverTimerArmed_=false;
            askElement();
            return 0;
        }
        if (wp==hintTimer) { KillTimer(window_,hintTimer); showToolHint(); return 0; }
        break;
    case WM_SETCURSOR: {
        auto p=cursor()-Pt{desktop_.x,desktop_.y};
        auto edges=drag_==Drag::Edges ? resizeEdges_ : selectionEdges(p);
        auto style=IDC_CROSS;
        auto grip=drag_==Drag::Text ? activeTextGrip_ : textGripAt(p);
        if (grip==TextGrip::Rotate) style=IDC_HAND;
        else if (grip==TextGrip::Move || drag_==Drag::MoveMark) style=IDC_SIZEALL;
        else if (grip==TextGrip::TopLeft || grip==TextGrip::BottomRight) style=IDC_SIZENWSE;
        else if (grip==TextGrip::TopRight || grip==TextGrip::BottomLeft) style=IDC_SIZENESW;
        else if (overText(p)) style=IDC_IBEAM;
        else if (inToolbar(p)) style=IDC_ARROW;
        else if ((edges&3) && (edges&12)) style=edges==5 || edges==10 ? IDC_SIZENWSE : IDC_SIZENESW;
        else if (edges&3) style=IDC_SIZEWE;
        else if (edges&12) style=IDC_SIZENS;
        else if (drag_==Drag::Move || (selectionFinished_ && selection_.has(p) &&
            (tool_==Tool::Select || (!textEdit_ && tool_==Tool::Text && markToDrag(p)>=0)))) style=IDC_SIZEALL;
        SetCursor(LoadCursorW(nullptr,style));
        return TRUE;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp)==WA_INACTIVE && app_.opts.cancelOnBlur && !modals_ && !done_) app_.finishCapture(false);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_CLOSE:
        app_.finishCapture(false);
        return 0;
    }
    return DefWindowProcW(window_,msg,wp,lp);
}

void Capture::invalidate(Box b) {
    if (!window_ || !b.valid()) return;
    RECT r=b.win();
    InvalidateRect(window_,&r,FALSE);
}
void Capture::redraw() { invalidate(frame_->bounds()); }
Box Capture::selectedArea() const { return selection_.valid() ? selection_ : hover_; }
bool Capture::inToolbar(Pt p) const { return toolbar_.bounds.has(p) || toolOptions_.bounds.has(p); }

const CaptureToolbar::Control* Capture::chromeButton(Pt point) const {
    if (auto button=toolbar_.hit(point)) return button;
    return toolOptions_.hit(point);
}

Tool Capture::optionTool() const {
    if (textEdit_) return Tool::Text;
    if (tool_==Tool::Select && selectedMark_>=0 && selectedMark_<static_cast<int>(canvas_.marks().size()))
        return canvas_.marks()[selectedMark_].tool;
    return tool_;
}
const Style& Capture::optionStyle() const {
    if (textEdit_) return textEdit_->mark.style;
    if (tool_==Tool::Select && selectedMark_>=0 && selectedMark_<static_cast<int>(canvas_.marks().size()))
        return canvas_.marks()[selectedMark_].style;
    return styles_[static_cast<size_t>(tool_)];
}
UINT Capture::monitorDpi(Pt localPoint) const {
    UINT dpi=dpiAt(localPoint+Pt{desktop_.x,desktop_.y});
    return dpi ? dpi : (window_ ? GetDpiForWindow(window_) : 96u);
}
HFONT Capture::fontFor(UINT dpi) {
    if (!dpi) dpi=96;
    if (font_ && fontDpi_==dpi) return font_;
    if (auto next=uiFont(uiBodySize,FW_SEMIBOLD,dpi)) {
        if (font_) DeleteObject(font_);
        font_=next;
        fontDpi_=dpi;
    }
    if (auto mono=uiFont(12,FW_NORMAL,dpi,true,L"Consolas")) {
        if (badgeFont_) DeleteObject(badgeFont_);
        badgeFont_=mono;
    }
    return font_;
}
bool Capture::effectiveBorder() const {
    return request_.overrideBorder ? request_.border : (request_.border || app_.opts.border);
}
bool Capture::effectiveShadow() const {
    return request_.overrideShadow ? request_.shadow : app_.opts.shadow;
}
Box Capture::magnifier() const {
    if ((!alt_ && (!app_.opts.showMagnifier || selectionFinished_)) || inToolbar(point_) ||
        (request_.pin && !frame_->bounds().has(point_))) return {};
    auto screen=monitorAt(point_+Pt{desktop_.x,desktop_.y}).moved({-desktop_.x,-desktop_.y});
    UINT dpi=monitorDpi(point_);
    int w=dpiScale(dpi,144),h=dpiScale(dpi,134);
    int x=point_.x+22,y=point_.y+22;
    if (x+w>screen.right()) x=point_.x-w-18;
    if (y+h>screen.bottom()) y=point_.y-h-18;
    return {std::max(x,screen.x),std::max(y,screen.y),w,h};
}
void Capture::paintMagnifier(HDC dc) {
    auto b=magnifier();
    if (!b.valid()) return;
    UINT dpi=monitorDpi(point_);
    int line=dpiScale(dpi,27);
    int s=std::clamp(app_.opts.magnifierZoom,5,23);
    int size=(s|1);
    auto source=clip({point_.x-size/2,point_.y-size/2,size,size},frame_->bounds());
    if (!source.valid()) return;
    fillRect(dc,b,hudSurface);
    SetStretchBltMode(dc,COLORONCOLOR);
    StretchBlt(dc,b.x+1,b.y+1,b.w-2,b.h-line-1,frame_->dc(),source.x,source.y,source.w,source.h,SRCCOPY);
    int cx=b.x+b.w/2,cy=b.y+(b.h-line)/2;
    fillRect(dc,{cx, b.y+1,1,b.h-line-1},hudAccent);
    fillRect(dc,{b.x+1,cy,b.w-2,1},hudAccent);
    auto p=frame_->at(std::clamp(point_.x,0,frame_->width()-1),std::clamp(point_.y,0,frame_->height()-1));
    fillRect(dc,{b.x+7,b.bottom()-line+7,line-14,line-14},RGB((p>>16)&255,(p>>8)&255,p&255));
    outline(dc,{b.x+7,b.bottom()-line+7,line-14,line-14},hudBorder,1);
    auto oldF=badgeFont_ ? SelectObject(dc,badgeFont_) : nullptr;
    text(dc,{b.x+line,b.bottom()-line,b.w-line,line},colorText(p,rgb_),hudInk,
        DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    if (oldF) SelectObject(dc,oldF);
    outline(dc,b,hudBorder,1);
}
void Capture::paintSelection(HDC dc,Box active,Box shown) {
    if (!shown.valid()) return;
    std::optional<Mark> rotatedText;
    if (textEdit_ && textEdit_->mark.angle!=0 && !textEdit_->value.empty() && clip(textFrame(),shown).valid())
        rotatedText=textPreview();
    const auto* preview=rotatedText ? &*rotatedText : preview_ ? &*preview_ : polyline_ ? &*polyline_ : nullptr;
    if (canvas_.marks().empty() && !preview && !alphaBoard_) {
        BitBlt(dc,shown.x,shown.y,shown.w,shown.h,frame_->dc(),shown.x,shown.y,SRCCOPY);
        return;
    }
    int replaced=-1;
    if (textEdit_) replaced=textEdit_->index;
    else if (drag_==Drag::MoveMark || drag_==Drag::ResizeMark || drag_==Drag::RotateMark) replaced=selectedMark_;
    auto part=shown.moved({-active.x,-active.y});
    auto overlay=canvas_.render(*frame_,active,part,preview,replaced);
    if (!overlay) return;
    if (alphaBoard_) {
        auto mixed=overlay->pixels();
        for (int y=0;y<shown.h;++y) for (int x=0;x<shown.w;++x) {
            Pixel& px=mixed[static_cast<size_t>(y)*shown.w+x];
            if (px>>24==255) continue;
            unsigned a=px>>24,b=( ((x+shown.x)/12+(y+shown.y)/12)&1 ) ? 220u : 251u;
            unsigned r0=(((px>>16)&255)*a+b*(255-a))/255;
            unsigned g=(((px>>8)&255)*a+b*(255-a))/255;
            unsigned bl=((px&255)*a+b*(255-a))/255;
            px=solid(r0,g,bl);
        }
    }
    BitBlt(dc,shown.x,shown.y,shown.w,shown.h,overlay->dc(),0,0,SRCCOPY);
}

void Capture::paint(HDC dc, Box dirty) {
    if (!frame_ || !dirty.valid()) return;
    auto back=buffer_->dc();
    RECT r=dirty.win();
    int restore=SaveDC(back);
    IntersectClipRect(back,r.left,r.top,r.right,r.bottom);
    BitBlt(back,dirty.x,dirty.y,dirty.w,dirty.h,dim_->dc(),dirty.x,dirty.y,SRCCOPY);
    Box active=selectedArea();
    paintSelection(back,active,clip(active,dirty));
    if (mouse_->icon && request_.cursor && !request_.pin && active.has(mouse_->at-Pt{desktop_.x,desktop_.y})) {
        auto p=mouse_->at-Pt{desktop_.x,desktop_.y}-mouse_->hotspot;
        int clipId=SaveDC(back);
        IntersectClipRect(back,active.x,active.y,active.right(),active.bottom());
        DrawIconEx(back,p.x,p.y,mouse_->icon,0,0,0,nullptr,DI_NORMAL);
        RestoreDC(back,clipId);
    }
    UINT activeDpi=monitorDpi(active.valid() ? center(active) : point_);
    drawCaptureSelection(back,active,selectionFinished_ && !(request_.pin && request_.send==Send::Apply),
        std::clamp(dpiScale(activeDpi,9),8,15),light_);
    if (selectedMark_>=0 && selectedMark_<static_cast<int>(canvas_.marks().size())) {
        const auto& mark=preview_ ? *preview_ : canvas_.marks()[selectedMark_];
        if (mark.tool==Tool::Text) paintTextOutline(back,mark.bounds().moved({selection_.x,selection_.y}),mark.angle);
        else {
            Box mb=mark.paintBounds().pad(2).moved({selection_.x,selection_.y});
            outline(back,mb,hudAccent,1);
            int hs=std::clamp(dpiScale(activeDpi,7),6,11);
            for (Pt corner:{Pt{mb.x,mb.y},Pt{mb.right()-1,mb.y},Pt{mb.x,mb.bottom()-1},Pt{mb.right()-1,mb.bottom()-1}}) {
                Box h{corner.x-hs/2,corner.y-hs/2,hs,hs};
                fillRect(back,h,hudAccent);
                fillRect(back,h.pad(-1),hudSurface);
            }
        }
    }
    if (eraseArea_.valid()) {
        const auto& theme=uiTheme(light_);
        outline(back,eraseArea_.pad(1),hudSelectionShadow,1);
        outline(back,eraseArea_,theme.error,2);
    }
    if (textEdit_ && clip(textFrame(),dirty).valid()) paintTextFrame(back);
    auto uiF=fontFor(activeDpi);
    SelectObject(back,uiF);
    if (clip(magPrevious_,dirty).valid()) paintMagnifier(back);
    if (clip(sizeBadge_.pad(5),dirty).valid())
        drawCaptureBadge(back,sizeBadge_,sizeLabel_,badgeFont_ ? badgeFont_ : uiF,light_);
    CaptureToolbarState state{light_,toolBase+static_cast<int>(optionTool()),hoveredButton_,
        textEdit_.has_value() || canvas_.canUndo(),canvas_.canRedo()};
    if (clip(toolbar_.bounds.pad(5),dirty).valid()) drawCaptureToolbar(back,toolbar_,state,uiF);
    if (clip(toolOptions_.bounds.pad(5),dirty).valid()) drawCaptureToolbar(back,toolOptions_,state,uiF);
    if (clip(toolHint_.pad(5),dirty).valid()) {
        if (const auto* control=chromeButton(point_)) {
            drawCaptureHint(back,toolHint_,center(control->bounds).x,toolHint_.y<control->bounds.y,control->button.hint,uiF);
        }
    }
    RestoreDC(back,restore);
    BitBlt(dc,dirty.x,dirty.y,dirty.w,dirty.h,back,dirty.x,dirty.y,SRCCOPY);
}
int Capture::labelWidth(std::wstring_view label,UINT dpi,HFONT measureFont) const {
    auto dc=buffer_->dc();
    auto old=SelectObject(dc,measureFont ? measureFont : font_);
    SIZE size{};
    GetTextExtentPoint32W(dc,label.data(),static_cast<int>(label.size()),&size);
    SelectObject(dc,old);
    return size.cx+dpiScale(dpi ? dpi : fontDpi_,16);
}
void Capture::layoutChrome() {
    if (toolbar_.bounds.valid()) invalidate(toolbar_.bounds.pad(5));
    if (toolOptions_.bounds.valid()) invalidate(toolOptions_.bounds.pad(5));
    if (sizeBadge_.valid()) invalidate(sizeBadge_.pad(5));
    toolbar_={};
    toolOptions_={};
    sizeBadge_={};
    hideToolHint();
    hoveredButton_=-1;
    auto area=selectedArea();
    if (!area.valid()) return;
    const Pt origin{desktop_.x,desktop_.y};
    const UINT dpi=monitorDpi(Pt{area.right()-1,area.bottom()-1});
    fontFor(dpi);
    auto monitor=monitorAt(Pt{area.x,area.y}+origin).moved({-origin.x,-origin.y});
    const auto size=[&](int pixels) { return useDip_ ? MulDiv(pixels,96,dpi ? dpi : 96) : pixels; };
    sizeLabel_=std::to_wstring(size(area.w))+L" × "+std::to_wstring(size(area.h))+
        (useDip_ ? L" DIP" : L" px");
    if (historyIndex_>=0) sizeLabel_+=L" · 历史";
    sizeBadge_=placeSizeBadge(area,monitor,labelWidth(sizeLabel_,dpi,badgeFont_),dpiScale(dpi,captureSizeBadgeHeight),dpiScale(dpi,6));
    invalidate(sizeBadge_.pad(5));
    if (!showToolbar_ || !selectionFinished_) return;

    const bool pinned=request_.pin!=nullptr;
    // Streamlined Leica Viewfinder strip: 7 tools | Undo Redo | OCR GIF More | Close Pin Save Copy
    std::vector<CaptureButton> buttons={
        toolButton(shape_),toolButton(path_),toolButton(Tool::Pen),toolButton(Tool::Marker),
        toolButton(effect_),toolButton(Tool::Text),toolButton(Tool::Erase),
        {Undo,CaptureIcon::Undo,L"撤销 (Ctrl+Z)",28,true},
        {Redo,CaptureIcon::Redo,L"重做 (Ctrl+Y)",28},
        {Ocr,CaptureIcon::Ocr,L"提取文字 (Ctrl+O)",28,true}
    };
    if (!pinned) buttons.push_back({RecordGif,CaptureIcon::RecordGif,L"录制 GIF（立即开始）",28});
    buttons.push_back({More,CaptureIcon::More,L"更多截图操作",28});
    buttons.push_back({Cancel,CaptureIcon::Close,L"退出截图 (Esc)",28,true});
    if (pinned) {
        buttons.push_back({Copy,CaptureIcon::Copy,L"复制图像 (Ctrl+C)",28});
        buttons.push_back({Save,CaptureIcon::Save,L"保存 (Ctrl+S，Shift 快存)",28});
        buttons.push_back({Apply,CaptureIcon::Apply,L"应用到贴图 (Enter)",58,false,L"应用",false,0,{},true});
    } else {
        buttons.push_back({PinIt,CaptureIcon::Pin,L"贴到屏幕 (Ctrl+T)",28});
        buttons.push_back({Save,CaptureIcon::Save,L"保存 (Ctrl+S，Shift 快存)",28});
        buttons.push_back({Copy,CaptureIcon::Copy,L"复制到剪贴板 (Enter)",28});
    }
    auto barMonitor=monitorAt(Pt{area.right()-1,area.bottom()-1}+origin,true).moved({-origin.x,-origin.y});
    toolbar_=placeCaptureToolbar(area,barMonitor,dpi,buttons,optionTool()!=Tool::Select);
    layoutToolOptions(barMonitor,dpi);
    invalidate(toolbar_.bounds.pad(5));
    hoverToolbar();
}

void Capture::layoutToolOptions(Box monitor,UINT dpi) {
    auto tool=optionTool();
    if (tool==Tool::Select || !toolbar_.bounds.valid()) return;
    const auto& style=optionStyle();
    std::vector<CaptureButton> options;
    auto option=[&](int command,std::wstring_view label,std::wstring_view hint,int width,bool checked=false,bool group=false) {
        options.push_back({command,CaptureIcon::Label,hint,width,group,label,checked});
    };
    auto tools=[&](std::span<const Tool> variants) {
        for (auto variant:variants) options.push_back(toolButton(variant,true));
    };
    bool hasColor=true;
    bool hasSize=true;
    CaptureSlider size{1,48,style.width};
    std::wstring_view sizeHint=L"线宽（像素）";
    switch (tool) {
    case Tool::Rectangle:
    case Tool::RoundBox:
    case Tool::Ellipse:
        tools(shapeTools);
        option(Fill,L"填充",L"实心图形",39,style.fill,true);
        option(Dashes,L"虚线",L"使用虚线轮廓",39,style.dash);
        break;
    case Tool::Arrow:
    case Tool::Line:
    case Tool::Polyline:
        tools(pathTools);
        if (tool==Tool::Arrow) option(Both,L"双向",L"两端显示箭头",39,style.both,true);
        option(Dashes,L"虚线",L"使用虚线",39,style.dash);
        break;
    case Tool::Marker:
        option(Fill,L"区域",L"切换区域高亮与自由笔刷",42,style.fill);
        if (style.fill) option(Round,L"圆形",L"圆形高亮区域",42,style.round);
        break;
    case Tool::Pixelate:
    case Tool::Blur:
        tools(effectTools);
        option(RegionBox,L"矩形",L"矩形效果区",42,!style.round,true);
        option(RegionCircle,L"圆形",L"圆形效果区",42,style.round);
        size={minEffectSize,maxEffectSize,style.effectSize()};
        sizeHint=L"效果强度";
        hasColor=false;
        break;
    case Tool::Number:
        tools(shapeTools);
        sizeHint=L"编号大小";
        break;
    case Tool::Text: {
        option(TextBold,L"B",L"粗体",26,style.bold);
        option(TextItalic,L"I",L"斜体",26,style.italic);
        option(TextOutline,L"描边",L"文字描边",40,style.textOutline);
        option(TextFill,L"底色",L"文字底色",40,style.textBackground);
        auto face=std::find_if(std::begin(textFaces),std::end(textFaces),
            [&](const TextFace& item) { return style.fontFace==item.family; });
        option(TextFont,face==std::end(textFaces) ? std::wstring_view(style.fontFace) : face->label,L"选择字体",86,false,true);
        size={10,192,style.textSize()};
        sizeHint=L"字号（像素）";
        break;
    }
    case Tool::Erase:
        option(EraseClick,L"单个",L"点击移除单个标注",49,!style.fill);
        option(EraseBox,L"框选",L"框选移除多个标注",49,style.fill);
        hasColor=hasSize=false;
        break;
    case Tool::Pen:
        option(Dashes,L"虚线",L"使用虚线笔刷",39,style.dash);
        break;
    default: break;
    }
    if (hasSize) options.push_back({ToolSize,CaptureIcon::Slider,sizeHint,112,!options.empty(),L"",false,0,size});
    if (hasColor) {
        for (size_t i=0;i<app_.opts.palette.size();++i) {
            auto color=app_.opts.palette[i];
            options.push_back({paletteBase+static_cast<int>(i),CaptureIcon::Swatch,L"使用此颜色",22,i==0,L"",
                style.color==color,color});
        }
        options.push_back({CustomColor,CaptureIcon::ColorWheel,L"自定义颜色…",26,true,L"",false,style.color});
    }
    toolOptions_=placeToolOptions(toolbar_.bounds,monitor,dpi,options);
    invalidate(toolOptions_.bounds.pad(5));
}
void Capture::hideToolHint() {
    KillTimer(window_,hintTimer);
    if (toolHint_.valid()) invalidate(toolHint_.pad(3));
    toolHint_={};
}
void Capture::hoverToolbar() {
    auto control=chromeButton(point_);
    int command=control ? control->button.command : -1;
    if (command==hoveredButton_) return;
    hideToolHint();
    hoveredButton_=command;
    invalidate(toolbar_.bounds.pad(3));
    invalidate(toolOptions_.bounds.pad(3));
    if (control) SetTimer(window_,hintTimer,400,nullptr);
}
void Capture::showToolHint() {
    const auto* control=chromeButton(point_);
    if (!control || control->button.command!=hoveredButton_ || modals_ || done_) return;
    const Pt origin{desktop_.x,desktop_.y};
    const UINT dpi=monitorDpi(point_);
    fontFor(dpi);
    auto monitor=monitorAt(point_+origin,true).moved({-origin.x,-origin.y});
    auto bar=together(toolbar_.bounds,toolOptions_.bounds);
    int width=std::min(labelWidth(control->button.hint,dpi),monitor.w);
    int height=dpiScale(dpi,25),gap=dpiScale(dpi,3);
    int x=std::clamp(center(control->bounds).x-width/2,monitor.x,monitor.right()-width);
    int below=bar.bottom()+gap;
    int y=below+height<=monitor.bottom() ? below : std::max(monitor.y,bar.y-gap-height);
    toolHint_={x,y,width,height};
    invalidate(toolHint_.pad(5));
}
int Capture::selectionEdges(Pt p) const {
    if (!selectionFinished_ || (request_.pin && request_.send==Send::Apply)) return 0;
    int hit=std::clamp(dpiScale(monitorDpi(p),6),5,14);
    if (!selection_.pad(hit).has(p)) return 0;
    int left=std::abs(p.x-selection_.x),right=std::abs(p.x-selection_.right());
    int top=std::abs(p.y-selection_.y),bottom=std::abs(p.y-selection_.bottom());
    int edge=0;
    if (std::min(left,right)<hit) edge|=left<=right ? 1 : 2;
    if (std::min(top,bottom)<hit) edge|=top<=bottom ? 4 : 8;
    return edge;
}
int Capture::markToDrag(Pt p) const {
    if (tool_!=Tool::Select && tool_!=Tool::Text) return -1;
    const auto& marks=canvas_.marks();
    const auto local=p-Pt{selection_.x,selection_.y};
    const auto onBorder=[&](int index) {
        if (index<0 || index>=static_cast<int>(marks.size())) return false;
        const auto& mark=marks[index];
        return mark.tool==Tool::Text && onTextBorder(local,mark.bounds(),mark.angle);
    };
    if (onBorder(selectedMark_)) return selectedMark_;
    const int index=canvas_.hit(local);
    return tool_==Tool::Select || onBorder(index) ? index : -1;
}
Box Capture::markRect(const Mark& mark) const {
    // This envelope covers the rendered pixels, selection outline, and corner handles.
    return mark.paintBounds().pad(10).moved({selection_.x,selection_.y});
}
void Capture::markChanged(Box original) {
    invalidate(original);
    if (preview_) invalidate(markRect(*preview_));
}
Box Capture::adjust(Pt p) const {
    if (drag_==Drag::Move) return before_.moved(p-anchor_);
    if (drag_==Drag::Edges) {
        auto delta=p-anchor_;
        int x=before_.x,y=before_.y,l=before_.right(),b=before_.bottom();
        if (resizeEdges_&1) x=std::min(x+delta.x,l-1);
        if (resizeEdges_&2) l=std::max(l+delta.x,x+1);
        if (resizeEdges_&4) y=std::min(y+delta.y,b-1);
        if (resizeEdges_&8) b=std::max(b+delta.y,y+1);
        if (request_.ratio>0) {
            bool horizontal=resizeEdges_&3,vertical=resizeEdges_&12;
            if (horizontal && (!vertical || std::abs(delta.x)>=std::abs(delta.y*request_.ratio))) {
                int height=std::max(1,static_cast<int>(std::lround((l-x)/request_.ratio)));
                if (resizeEdges_&4) y=b-height;
                else b=y+height;
            } else {
                int width=std::max(1,static_cast<int>(std::lround((b-y)*request_.ratio)));
                if (resizeEdges_&1) x=l-width;
                else l=x+width;
            }
        }
        return {x,y,l-x,b-y};
    }
    double ratio=request_.ratio>0 ? request_.ratio : down(VK_SHIFT) ? 1 : 0;
    if (ratio>0) {
        int w=p.x-anchor_.x;
        int h=std::max(1,static_cast<int>(std::lround(std::abs(w)/ratio)));
        p.y=anchor_.y+(p.y>=anchor_.y ? h : -h);
    }
    return between(anchor_,p);
}
void Capture::setSelection(Box area,bool finished,bool keepSize) {
    Box boundary=frame_->bounds();
    if (request_.pin && !targets_.empty()) boundary=targets_[0].area;
    auto old=selectedArea();
    if (keepSize && area.valid()) {
        area.x=std::clamp(area.x,boundary.x,std::max(boundary.x,boundary.right()-area.w));
        area.y=std::clamp(area.y,boundary.y,std::max(boundary.y,boundary.bottom()-area.h));
    }
    selection_=clip(area,boundary);
    selectionFinished_=finished && selection_.valid();
    if (selection_.valid()) probedPoint_.reset();
    if (old.valid()) invalidate(old.pad(11));
    if (selectedArea().valid()) invalidate(selectedArea().pad(11));
    layoutChrome();
    invalidate(magPrevious_);
}
void Capture::move(Pt p) {
    if (textEdit_ && drag_!=Drag::Text && textGripAt(point_)!=textGripAt(p)) invalidate(textFrame());
    point_=p;
    if (draggingSlider_) { slideTool(p); return; }
    if (drag_==Drag::Text) {
        dragText(p);
        return;
    }
    auto oldMag=magPrevious_;
    magPrevious_=magnifier();
    invalidate(oldMag);
    invalidate(magPrevious_);
    if (drag_!=Drag::None) {
        distance_=std::max(distance_,std::max(std::abs(p.x-anchor_.x),std::abs(p.y-anchor_.y)));
        if (drag_==Drag::Region || drag_==Drag::Move || drag_==Drag::Edges) {
            if (distance_>2) setSelection(adjust(p),false,drag_==Drag::Move);
            return;
        }
        if (drag_==Drag::EraseArea) {
            if (eraseArea_.valid()) invalidate(eraseArea_.pad(2));
            eraseArea_=clip(between(anchor_,p),selection_);
            if (eraseArea_.valid()) invalidate(eraseArea_.pad(2));
            return;
        }
        if (!preview_) return;
        auto old=markRect(*preview_);
        Pt local=p-Pt{selection_.x,selection_.y};
        if (drag_==Drag::Draw) {
            if (freehand(tool_,preview_->style)) {
                if (preview_->points.size()<3072) preview_->points.push_back(local);
                else preview_->points.back()=local;
            } else {
                if (down(VK_SHIFT)) {
                    Pt a=preview_->points.front(), v=local-a;
                    if (tool_==Tool::Line || tool_==Tool::Arrow) {
                        double angle=std::round(std::atan2(v.y,v.x)/0.7853981634)*0.7853981634;
                        auto length=std::hypot(v.x,v.y);
                        local=a+Pt{static_cast<int>(std::lround(length*std::cos(angle))),static_cast<int>(std::lround(length*std::sin(angle)))};
                    } else {
                        int edge=std::max(std::abs(v.x),std::abs(v.y));
                        local={a.x+(v.x>=0 ? edge : -edge),a.y+(v.y>=0 ? edge : -edge)};
                    }
                }
                preview_->points.back()=local;
            }
        } else if (stamp_) {
            *preview_=*stamp_;
            if (drag_==Drag::ResizeMark) preview_->resize(p-anchor_);
            else if (drag_==Drag::RotateMark) preview_->angle=stamp_->angle+static_cast<float>(p.x-anchor_.x)*1.3f;
            else preview_->move(p-anchor_);
        }
        markChanged(old);
        return;
    }
    if (polyline_) {
        auto old=markRect(*polyline_);
        polyline_->points.back()=p-Pt{selection_.x,selection_.y};
        invalidate(old);
        invalidate(markRect(*polyline_));
    }
    hoverToolbar();
    if (!selectionFinished_ && !selection_.valid() && !inToolbar(point_)) updateHover();
}
void Capture::press(Pt p) {
    point_=p;
    if (done_) return;
    if (!selection_.valid() && !hover_.has(p)) updateHover();
    if (auto grip=textGripAt(p); grip!=TextGrip::None) {
        hideToolHint();
        anchor_=p;
        before_=textEdit_->field;
        textSizeBeforeDrag_=textEdit_->mark.style.textSize();
        textAngleBeforeDrag_=textEdit_->mark.angle;
        activeTextGrip_=grip;
        drag_=Drag::Text;
        invalidate(textFrame());
        SetCapture(window_);
        return;
    }
    if (inToolbar(p)) {
        if (const auto* control=chromeButton(p)) {
            if (control->button.command==ToolSize) {
                hideToolHint();
                draggingSlider_=true;
                SetCapture(window_);
                slideTool(p);
            } else act(control->button.command);
        }
        return;
    }
    if (textMouse(WM_LBUTTONDOWN,p)) return;
    finishText(true);
    hideToolHint();
    anchor_=p;
    distance_=0;
    resizeEdges_=selectionEdges(p);
    if (resizeEdges_) {
        drag_=Drag::Edges;
        before_=selection_;
        SetCapture(window_);
        return;
    }
    if (selectionFinished_ && selection_.has(p)) {
        const int index=markToDrag(p);
        if (tool_!=Tool::Select && index<0) {
            editMark(p);
            return;
        }
        if (selectedMark_>=0 && selectedMark_<static_cast<int>(canvas_.marks().size()))
            invalidate(markRect(canvas_.marks()[selectedMark_]).pad(6));
        const int previousSelected=selectedMark_;
        selectedMark_=index;
        if (selectedMark_!=previousSelected) layoutChrome();
        if (selectedMark_>=0) {
            preview_=canvas_.marks()[selectedMark_];
            stamp_=preview_;
            drag_=down(VK_CONTROL) ? Drag::Duplicate : down(VK_SHIFT) ? Drag::RotateMark :
                down(VK_MENU) ? Drag::ResizeMark : Drag::MoveMark;
            SetCapture(window_);
            invalidate(markRect(*preview_).pad(6));
            return;
        }
    }
    if (selectionFinished_ && selection_.has(p) &&
        !(request_.pin && request_.send==Send::Apply)) {
        drag_=Drag::Move;
        before_=selection_;
    } else {
        if (request_.pin && request_.send==Send::Apply) return;
        drag_=Drag::Region;
        canvas_.clear();
    }
    SetCapture(window_);
}
void Capture::release(Pt p) {
    if (draggingSlider_) {
        slideTool(p);
        draggingSlider_=false;
        ReleaseCapture();
        return;
    }
    if (drag_==Drag::None) return;
    move(p);
    if (drag_==Drag::Text) {
        drag_=Drag::None;
        activeTextGrip_=TextGrip::None;
        ReleaseCapture();
        if (textEdit_) {
            SetFocus(textEdit_->window);
            invalidate(textFrame());
        }
        return;
    }
    if (drag_==Drag::EraseArea) {
        if (eraseArea_.valid()) {
            std::vector<int> erased;
            const auto& marks=canvas_.marks();
            for (size_t i=marks.size();i>0;--i) {
                auto bounds=markRect(marks[i-1]);
                if (clip(eraseArea_,bounds).valid()) {
                    erased.push_back(static_cast<int>(i-1));
                    invalidate(bounds.pad(3));
                }
            }
            canvas_.erase(erased);
            invalidate(eraseArea_.pad(2));
            eraseArea_={};
            invalidate(toolbar_.bounds);
        }
        drag_=Drag::None;
        ReleaseCapture();
        return;
    }
    if (drag_==Drag::Region) setSelection(distance_>2 ? adjust(p) : hover_,true);
    else if (drag_==Drag::Move || drag_==Drag::Edges)
        setSelection(distance_>2 ? adjust(p) : before_,true,drag_==Drag::Move);
    else if (preview_) {
        auto old=markRect(*preview_);
        if (drag_==Drag::Draw || (drag_==Drag::Duplicate && distance_>2)) canvas_.add(std::move(*preview_));
        else if (distance_>2 && selectedMark_>=0) canvas_.change(selectedMark_,std::move(*preview_));
        if (stamp_) invalidate(markRect(*stamp_));
        preview_.reset();
        stamp_.reset();
        invalidate(old.pad(3));
        invalidate(toolbar_.bounds);
    }
    drag_=Drag::None;
    ReleaseCapture();
    invalidate(magnifier());
    if (request_.holds || (request_.send==Send::Review || request_.send==Send::PinCrop || request_.send==Send::PinThumb)) return;
    if (selectionFinished_ && !done_) send(request_.send);
}
void Capture::editMark(Pt point) {
    Pt local=point-Pt{selection_.x,selection_.y};
    Style style=styles_[static_cast<size_t>(tool_)];
    if (tool_==Tool::Erase) {
        if (style.fill) {
            drag_=Drag::EraseArea;
            SetCapture(window_);
            return;
        }
        auto index=canvas_.hit(local);
        if (index>=0) {
            auto old=markRect(canvas_.marks()[index]);
            canvas_.erase(index);
            invalidate(old);
            invalidate(toolbar_.bounds);
        }
        return;
    }
    if (tool_==Tool::Text) {
        auto index=canvas_.hit(local);
        if (index>=0 && canvas_.marks()[index].tool==Tool::Text) beginText(canvas_.marks()[index],index);
        else beginText({tool_,style,{local},L"",0});
        return;
    }
    Mark mark{tool_,style,{local},L"",0};
    if (tool_==Tool::Number) mark.label=std::to_wstring(canvas_.nextNumber());
    else if (tool_==Tool::Polyline) {
        if (!polyline_) { polyline_=mark; polyline_->points.push_back(local); }
        else { polyline_->points.back()=local; polyline_->points.push_back(local); }
        return;
    } else {
        if (!freehand(tool_,style)) mark.points.push_back(local);
        preview_=std::move(mark);
        drag_=Drag::Draw;
        SetCapture(window_);
        return;
    }
    auto invalidateAt=markRect(mark);
    canvas_.add(std::move(mark));
    invalidate(invalidateAt);
    invalidate(toolbar_.bounds);
}
void Capture::resetMark() {
    if (polyline_ && polyline_->points.size()>2) {
        polyline_->points.pop_back();
        canvas_.add(std::move(*polyline_));
    }
    if (polyline_) polyline_.reset();
    preview_.reset();
    stamp_.reset();
    eraseArea_={};
    drag_=Drag::None;
    selectedMark_=-1;
    redraw();
}
void Capture::selectTool(Tool next) {
    resetMark();
    if (!selectionFinished_ && selectedArea().valid() && next!=Tool::Select) setSelection(selectedArea(),true);
    auto rememberVariant=[&](auto group,Tool& current) {
        if (std::find(group.begin(),group.end(),next)==group.end()) return;
        if (current!=next) {
            if (current==Tool::Number || next==Tool::Number)
                styles_[static_cast<size_t>(next)].color=styles_[static_cast<size_t>(current)].color;
            else styles_[static_cast<size_t>(next)]=styles_[static_cast<size_t>(current)];
        }
        current=next;
    };
    rememberVariant(shapeTools,shape_);
    rememberVariant(pathTools,path_);
    rememberVariant(effectTools,effect_);
    app_.captureDefaults.shape=shape_;
    app_.captureDefaults.path=path_;
    app_.captureDefaults.effect=effect_;
    app_.captureDefaults.styles=styles_;
    tool_=next;
    layoutChrome();
}
void Capture::updateHover() {
    if (drag_!=Drag::None || done_) return;
    if (request_.pin) {
        setHover(targets_.empty() ? Box{} : targets_.front().area);
        return;
    }
    const Pt screen=point_+Pt{desktop_.x,desktop_.y};
    const auto target=std::find_if(targets_.begin(),targets_.end(),[screen](const Target& t){return t.area.has(screen);});
    HWND window=target!=targets_.end() && elements_ ? target->hwnd : nullptr;
    HWND child=window;
    nativeHierarchy_.clear();
    if (target!=targets_.end()) nativeHierarchy_.push_back(target->area);
    if (window) {
        for (int depth=0;depth<24;++depth) {
            POINT local{screen.x,screen.y};
            MapWindowPoints(nullptr,child,&local,1);
            HWND inner=ChildWindowFromPointEx(child,local,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT);
            if (!inner || inner==child) break;
            RECT client{};
            if (!GetClientRect(child,&client)) break;
            MapWindowPoints(child,nullptr,reinterpret_cast<POINT*>(&client),2);
            const auto area=clip(windowBox(inner,true),clip(rect(client),nativeHierarchy_.back()));
            if (!area.has(screen)) break;
            child=inner;
            if (!sameBounds(area,nativeHierarchy_.back())) nativeHierarchy_.push_back(area);
        }
    }
    const bool changed=window!=hoverWindow_ || child!=hoverChild_;
    if (changed) {
        hoverWindow_=window;
        hoverChild_=child;
        probedPoint_.reset();
        wheelArea_.reset();
    }
    if (!window || changed || hierarchy_.empty()) {
        setHoverHierarchy(nativeHierarchy_);
    } else if (!hierarchy_.back().has(screen)) {
        auto boxes=std::move(hierarchy_);
        while (!boxes.empty() && !boxes.back().has(screen)) boxes.pop_back();
        setHoverHierarchy(std::move(boxes));
    }
    scheduleElement();
}
void Capture::setHover(Box area) {
    area=clip(area,frame_->bounds());
    if (sameBounds(hover_,area)) return;
    if (hover_.valid()) invalidate(hover_.pad(4));
    hover_=area;
    if (hover_.valid()) invalidate(hover_.pad(4));
    layoutChrome();
}
void Capture::setHoverHierarchy(std::vector<Box> boxes,int preferred) {
    int index=preferred>=0 ? preferred : static_cast<int>(boxes.size())-1;
    if (wheelArea_) {
        auto found=std::find_if(boxes.begin(),boxes.end(),[this](Box box){return sameBounds(box,*wheelArea_);});
        if (found!=boxes.end()) index=static_cast<int>(found-boxes.begin());
        else wheelArea_.reset();
    }
    hierarchy_=std::move(boxes);
    hierarchyIndex_=index;
    const auto origin=Pt{-desktop_.x,-desktop_.y};
    setHover(index>=0 ? hierarchy_[index].moved(origin) : Box{});
}
bool Capture::needsElement() const {
    return hoverWindow_ && elements_ && !done_ && !selection_.valid() && drag_==Drag::None &&
        (!probedPoint_ || probedPoint_->x!=point_.x || probedPoint_->y!=point_.y);
}
void Capture::scheduleElement() {
    if (!hoverTimerArmed_ && !requestSerial_ && needsElement())
        hoverTimerArmed_=SetTimer(window_,hoverTimer,hoverDelayMs,nullptr)!=0;
}
void Capture::askElement() {
    if (requestSerial_ || !needsElement()) return;
    const auto screen=point_+Pt{desktop_.x,desktop_.y};
    static unsigned serial=0;
    if (++serial==0) ++serial;
    requestSerial_=serial;
    probedPoint_=point_;
    app_.elementTasks_.post([host=app_.host(),view=window_,screen,window=hoverWindow_,child=hoverChild_,
        path=nativeHierarchy_,sequence=requestSerial_]() mutable {
        auto result=std::make_unique<ElementResult>(ElementResult{view,sequence,{}});
        try { result->hierarchy=elementsAt(window,child,std::move(path),screen); }
        catch (const std::exception&) {}
        if (PostMessageW(host,elementMessage,0,reinterpret_cast<LPARAM>(result.get()))) result.release();
    });
}
void Capture::accessible(HoverHierarchy result,unsigned sequence) {
    if (requestSerial_!=sequence) return;
    requestSerial_=0;
    if (probedPoint_ && probedPoint_->x==point_.x && probedPoint_->y==point_.y && !selection_.valid() &&
        drag_==Drag::None && !done_ && elements_ && !result.boxes.empty()) {
        const int index=result.navigationRow;
        int preferred=index;
        if (index>1) {
            const auto row=result.boxes[index];
            for (int i=index-1;i>0;--i) {
                const auto parent=result.boxes[i];
                if (parent.h<2*row.h) continue;
                if (parent.w<=row.w+row.w/2 &&
                    inNavigationWhitespace(*frame_,row.moved({-desktop_.x,-desktop_.y}),point_,monitorDpi(point_)))
                    preferred=i;
                break;
            }
        }
        setHoverHierarchy(std::move(result.boxes),preferred);
    }
    scheduleElement();
}
void Capture::wheel(int steps) {
    if (!steps) return;
    if (optionTool()!=Tool::Select) {
        auto tool=optionTool();
        const auto& style=optionStyle();
        int value=tool==Tool::Text ? style.textSize()+steps*2 :
            tool==Tool::Pixelate || tool==Tool::Blur ? (style.width+steps)*2 : style.width+steps;
        resizeTool(value);
    } else if (!selection_.valid() && drag_==Drag::None && !hierarchy_.empty()) {
        const int index=std::clamp(hierarchyIndex_+steps,0,static_cast<int>(hierarchy_.size())-1);
        if (index!=hierarchyIndex_) {
            hierarchyIndex_=index;
            wheelArea_=hierarchy_[index];
            setHover(wheelArea_->moved({-desktop_.x,-desktop_.y}));
        }
    } else if (down(VK_SHIFT) && selectedMark_>=0 && selectedMark_<static_cast<int>(canvas_.marks().size())) {
        auto shape=canvas_.marks()[selectedMark_];
        shape.resize({steps*4,steps*4});
        canvas_.change(selectedMark_,std::move(shape));
        redraw();
    }
}
bool Capture::refresh() {
    if (request_.pin || request_.which==Which::Whiteboard || request_.which==Which::Transparent) return false;
    modals_=true;
    ShowWindow(window_,SW_HIDE);
    DwmFlush();
    auto image=grab(desktop_);
    if (image) {
        frame_=std::move(image);
        for (size_t i=0;i<frame_->count();++i) dim_->pixels()[i]=dimBase+((frame_->pixels()[i]&0xfefefeu)>>1);
        mouse_=std::make_unique<CursorSample>();
        targets_.clear();
        EnumWindows(addWindow,reinterpret_cast<LPARAM>(this));
        hierarchy_.clear();
        wheelArea_.reset();
        probedPoint_.reset();
        updateHover();
    }
    ShowWindow(window_,SW_SHOW);
    SetForegroundWindow(window_);
    modals_=false;
    redraw();
    return !!frame_;
}
void Capture::replay(int direction) {
    const auto& records=app_.history();
    if (records.empty() || request_.pin) return;
    int index=historyIndex_;
    if (index<0) index=direction<0 ? static_cast<int>(records.size()) : -1;
    index=std::clamp(index+direction,0,static_cast<int>(records.size())-1);
    auto record=records[index];
    auto picture=decode(record.path);
    if (!picture || !refresh()) return;
    historyIndex_=index;
    replay_=record;
    canvas_.clear();
    auto area=clip(record.area.moved({-desktop_.x,-desktop_.y}),frame_->bounds());
    if (!area.valid()) area=clip({0,100,picture->width(),picture->height()},frame_->bounds());
    frame_->copy(*picture,picture->bounds(),{area.x,area.y});
    setSelection(area,true);
    redraw();
}
void Capture::pick() {
    if (frame_->bounds().has(point_)) app_.pick(frame_->at(point_.x,point_.y),rgb_);
    if (request_.send==Send::Color) app_.finishCapture(true);
}
void Capture::send(Send kind) {
    if (done_) return;
    finishText(true);
    if (polyline_) resetMark();
    Box area=selectedArea();
    if (!area.valid()) return;
    if (request_.pin && (kind==Send::Pin || kind==Send::Apply)) kind=request_.send;
    if (kind==Send::Apply && request_.pin) {
        if (area.w==request_.pin->image->width() && area.h==request_.pin->image->height()) {
            request_.pin->annotations=canvas_;
            request_.pin->dirty=true;
            app_.deliver(request_,{},area,kind);
            return;
        }
    }
    auto pic=canvas_.render(*frame_,area,{0,0,area.w,area.h});
    if (!pic) return;
    auto screen=area.moved({desktop_.x,desktop_.y});
    if (request_.cursor && !alphaBoard_ && !replay_) mouse_->draw(*pic,screen);
    if (kind!=Send::PinCrop && kind!=Send::PinThumb && kind!=Send::Apply && kind!=Send::Ocr && kind!=Send::Code) {
        pic=decorate(pic,request_.radius>=0 ? request_.radius : app_.opts.radius,effectiveBorder(),effectiveShadow());
    }
    Request job=request_;
    if (kind==Send::File && job.path.empty()) {
        modals_=true;
        ShowWindow(window_,SW_HIDE);
        auto path=saveDialog(app_.host(),L"QuickFrame-"+stamp()+L".png");
        modals_=false;
        if (!path) { ShowWindow(window_,SW_SHOW); SetForegroundWindow(window_); return; }
        job.path=*path;
    }
    if (kind==Send::Print || kind==Send::Ocr || kind==Send::Code || kind==Send::Share || kind==Send::Editor) {
        modals_=true;
        ShowWindow(window_,SW_HIDE);
    }
    done_=true;
    app_.deliver(std::move(job),std::move(pic),screen,kind);
}
void Capture::menu(Pt p) {
    HMENU m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING|(tool_==Tool::Number ? MF_CHECKED : 0),
        toolBase+static_cast<int>(Tool::Number),L"序号标注");
    AppendMenuW(m,MF_STRING|(tool_==Tool::Magnify ? MF_CHECKED : 0),
        toolBase+static_cast<int>(Tool::Magnify),L"局部放大标注");
    AppendMenuW(m,MF_STRING,Barcode,L"识别二维码或条码");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);
    HMENU selection=CreatePopupMenu();
    AppendMenuW(selection,MF_STRING,SetSize,L"精确坐标与尺寸…");
    AppendMenuW(selection,MF_STRING,Ratio,L"固定比例…");
    AppendMenuW(selection,MF_STRING|(useDip_ ? MF_CHECKED : 0),UseDip,L"以 DIP 显示尺寸");
    AppendMenuW(m,MF_POPUP,reinterpret_cast<UINT_PTR>(selection),L"选区");
    HMENU appearance=CreatePopupMenu();
    AppendMenuW(appearance,MF_STRING,Radius,L"圆角半径…");
    AppendMenuW(appearance,MF_STRING|(effectiveBorder() ? MF_CHECKED : 0),Border,L"描边");
    AppendMenuW(appearance,MF_STRING|(effectiveShadow() ? MF_CHECKED : 0),Shadow,L"阴影");
    AppendMenuW(appearance,MF_STRING|(request_.cursor ? MF_CHECKED : 0),Cursor,L"包含鼠标指针");
    AppendMenuW(m,MF_POPUP,reinterpret_cast<UINT_PTR>(appearance),L"导出样式");
    HMENU sendTo=CreatePopupMenu();
    AppendMenuW(sendTo,MF_STRING,Print,L"打印…");
    AppendMenuW(sendTo,MF_STRING,Share,L"系统分享…");
    AppendMenuW(sendTo,MF_STRING,External,
        app_.opts.externalEditor.empty() ? L"在默认图像应用打开" : L"外部编辑器…");
    AppendMenuW(m,MF_POPUP,reinterpret_cast<UINT_PTR>(sendTo),L"发送到");
    if (!canvas_.marks().empty()) AppendMenuW(m,MF_STRING,RemoveAll,L"清除全部标注");
    modals_=true;
    int id=showUiMenu(m,window_,p,light_);
    modals_=false;
    if (id) act(id);
}

void Capture::applyStyle(Style style) {
    if (style==optionStyle()) return;
    if (textEdit_) textEdit_->mark.style=style;
    else if (tool_==Tool::Select && selectedMark_>=0 && selectedMark_<static_cast<int>(canvas_.marks().size())) {
        auto updated=canvas_.marks()[selectedMark_];
        auto before=markRect(updated).pad(6);
        updated.style=style;
        canvas_.change(selectedMark_,std::move(updated));
        invalidate(before);
        invalidate(markRect(canvas_.marks()[selectedMark_]).pad(6));
    }
    styles_[static_cast<size_t>(optionTool())]=std::move(style);
    app_.captureDefaults.styles=styles_;
    layoutChrome();
    if (textEdit_) refreshTextStyle();
}

void Capture::resizeTool(int value) {
    auto style=optionStyle();
    auto tool=optionTool();
    if (tool==Tool::Text) style.fontSize=std::clamp(value,10,192);
    else if (tool==Tool::Pixelate || tool==Tool::Blur)
        style.width=(std::clamp(value,minEffectSize,maxEffectSize)+1)/2;
    else style.width=std::clamp(value,1,48);
    applyStyle(std::move(style));
}

void Capture::slideTool(Pt point) {
    auto control=std::find_if(toolOptions_.controls.begin(),toolOptions_.controls.end(),
        [](const auto& c) { return c.button.command==ToolSize; });
    if (control==toolOptions_.controls.end()) return;
    auto track=captureSliderTrack(control->bounds);
    const auto size=control->button.slider;
    int offset=std::clamp(point.x-track.x,0,track.w);
    resizeTool(size.min+MulDiv(offset,size.max-size.min,track.w));
}

bool Capture::styleAction(int cmd) {
    const bool fromPalette=cmd>=paletteBase && static_cast<size_t>(cmd-paletteBase)<app_.opts.palette.size();
    if (!fromPalette && (cmd<Fill || cmd>EraseBox)) return false;
    auto style=optionStyle();
    if (fromPalette) {
        style.color=app_.opts.palette[cmd-paletteBase];
        applyStyle(std::move(style));
        return true;
    }
    modals_=true;
    switch (cmd) {
    case CustomColor:
        if (auto color=colorDialog(window_,style.color,light_)) style.color=*color;
        break;
    case TextFont: {
        auto menu=CreatePopupMenu();
        for (UINT i=0;i<std::size(textFaces);++i)
            AppendMenuW(menu,MF_STRING|(style.fontFace==textFaces[i].family ? MF_CHECKED : 0),i+1,textFaces[i].label);
        auto point=point_+Pt{desktop_.x,desktop_.y};
        int answer=showUiMenu(menu,window_,point,light_);
        if (answer>0 && static_cast<size_t>(answer)<=std::size(textFaces)) style.fontFace=textFaces[answer-1].family;
        break;
    }
    case Fill: style.fill=!style.fill; break;
    case Dashes: style.dash=!style.dash; break;
    case Round: style.round=!style.round; break;
    case RegionBox: style.round=false; break;
    case RegionCircle: style.round=true; break;
    case Both: style.both=!style.both; break;
    case TextFill: style.textBackground=!style.textBackground; break;
    case TextOutline: style.textOutline=!style.textOutline; break;
    case TextBold: style.bold=!style.bold; break;
    case TextItalic: style.italic=!style.italic; break;
    case EraseClick: style.fill=false; break;
    case EraseBox: style.fill=true; break;
    }
    if (textEdit_) SetFocus(textEdit_->window);
    modals_=false;
    applyStyle(std::move(style));
    return true;
}

void Capture::act(int cmd) {
    hideToolHint();
    if (styleAction(cmd)) return;
    if (cmd==Undo && textEdit_) {
        if (finishText(true)) {
            canvas_.undo();
            selectedMark_=-1;
            redraw();
        }
        return;
    }
    finishText(cmd!=Cancel);
    if (cmd>=toolBase && cmd<toolBase+static_cast<int>(Tool::Count)) {
        Tool target=static_cast<Tool>(cmd-toolBase);
        if (target==tool_ && toolbar_.hit(point_)) selectTool(Tool::Select);
        else selectTool(target);
        return;
    }
    modals_=true;
    switch (cmd) {
    case Copy: send(Send::Clipboard); break;
    case RecordGif:
        done_=app_.startGif(request_,selectedArea().moved({desktop_.x,desktop_.y}));
        break;
    case Save: send(down(VK_SHIFT) ? Send::Quick : Send::File); break;
    case PinIt: send(Send::Pin); break;
    case Apply: send(request_.send); break;
    case Quick: send(Send::Quick); break;
    case Ocr: send(Send::Ocr); break;
    case Barcode: send(Send::Code); break;
    case Print: send(Send::Print); break;
    case Share: send(Send::Share); break;
    case External: send(Send::Editor); break;
    case Cancel: app_.finishCapture(false); break;
    case Undo: resetMark(); canvas_.undo(); redraw(); break;
    case Redo: resetMark(); canvas_.redo(); redraw(); break;
    case RemoveAll: resetMark(); canvas_.clearUndoable(); redraw(); break;
    case More: menu(cursor()); break;
    case Refresh: refresh(); break;
    case Radius:
        if (auto val=prompt(window_,L"输出圆角",L"输入圆角半径（像素，0 表示方角）",
            std::to_wstring(std::max(0,request_.radius)),light_))
            if (auto n=integer(*val,0,1024)) request_.radius=*n;
        break;
    case Ratio:
        if (auto val=prompt(window_,L"固定比例",L"输入宽高比，比如 16:9，或 0 关闭",L"16:9",light_)) {
            auto at=val->find(L':');
            if (at==val->npos) request_.ratio=number(*val,0,128).value_or(0);
            else {
                auto a=number(val->substr(0,at),0.01,10000),b=number(val->substr(at+1),0.01,10000);
                if (a && b) request_.ratio=std::clamp(*a / *b,0.01,128.0);
            }
        }
        break;
    case SetSize: {
        auto a=selectedArea().moved({desktop_.x,desktop_.y});
        auto val=prompt(window_,L"精确选区",L"输入 X Y 宽 高（像素）",
            std::to_wstring(a.x)+L" "+std::to_wstring(a.y)+L" "+std::to_wstring(a.w)+L" "+std::to_wstring(a.h),light_);
        if (val) {
            std::wistringstream input(*val);
            int x,y,w,h;
            if (input>>x>>y>>w>>h && std::abs(static_cast<int64_t>(x))<100000 && std::abs(static_cast<int64_t>(y))<100000 &&
                w>0 && h>0 && w<=32768 && h<=32768) setSelection({x-desktop_.x,y-desktop_.y,w,h},true);
        }
        break;
    }
    case Cursor: request_.cursor=!request_.cursor; redraw(); break;
    case Border: request_.border=!effectiveBorder(); request_.overrideBorder=true; break;
    case Shadow: request_.shadow=!effectiveShadow(); request_.overrideShadow=true; break;
    case UseDip: useDip_=!useDip_; layoutChrome(); break;
    }
    modals_=false;
    invalidate(toolbar_.bounds);
}
void Capture::key(WPARAM k) {
    auto& opts=app_.opts;
    bool ctrl=down(VK_CONTROL),shift=down(VK_SHIFT);
    if (k==VK_ESCAPE) {
        if (textEdit_) finishText(false);
        else app_.finishCapture(false);
        return;
    }
    if (k==VK_RETURN) {
        if (request_.send==Send::Color) pick();
        else if (request_.send!=Send::Review) send(request_.send);
        else send(Send::Clipboard);
        return;
    }
    if (opts.pressed(L"copy",k)) { send(Send::Clipboard); return; }
    if (opts.pressed(L"pin",k)) { send(Send::Pin); return; }
    if (opts.pressed(L"save",k)) { send(Send::File); return; }
    if (opts.pressed(L"quick",k)) { send(Send::Quick); return; }
    if (opts.pressed(L"refresh",k)) { act(Refresh); return; }
    if (opts.pressed(L"ocr",k)) { send(Send::Ocr); return; }
    if (opts.pressed(L"print",k)) { send(Send::Print); return; }
    if (opts.pressed(L"undo",k)) { act(Undo); return; }
    if (opts.pressed(L"redo",k)) { act(Redo); return; }
    if (opts.pressed(L"history-prev",k)) { replay(-1); return; }
    if (opts.pressed(L"history-next",k)) { replay(1); return; }
    if (k=='Z' && ctrl && shift) { act(RemoveAll); return; }
    if (k=='A' && ctrl && !request_.pin) { setSelection(frame_->bounds(),true); return; }
    if (k=='R' && !ctrl && !request_.pin && app_.lastArea().valid()) {
        setSelection(app_.lastArea().moved({-desktop_.x,-desktop_.y}),true);
        return;
    }
    if (k==VK_SPACE) { showToolbar_=!showToolbar_; layoutChrome(); return; }
    if (k==VK_OEM_3) { act(Cursor); return; }
    if (k=='C' && (magnifier().valid() || request_.send==Send::Color)) { pick(); return; }
    if (k==VK_SHIFT && magnifier().valid()) { rgb_=!rgb_; invalidate(magnifier()); return; }
    if (k==VK_TAB) {
        if (tool_==Tool::Line || tool_==Tool::Arrow) selectTool(tool_==Tool::Line ? Tool::Arrow : Tool::Line);
        else { elements_=!elements_; updateHover(); }
        return;
    }
    if (k==VK_DELETE && selectedMark_>=0) { canvas_.erase(selectedMark_); selectedMark_=-1; redraw(); return; }
    if ((k==VK_OEM_4 || k==VK_OEM_6 || k=='1' || k=='2') && tool_!=Tool::Select) {
        wheel((k==VK_OEM_4 || k=='1') ? -1 : 1);
        return;
    }
    if (!ctrl && (k=='W' || k=='A' || k=='S' || k=='D')) {
        auto p=cursor();
        SetCursorPos(p.x+(k=='D')-(k=='A'),p.y+(k=='S')-(k=='W'));
        return;
    }
    if (k>=VK_LEFT && k<=VK_DOWN && selectionFinished_) {
        int x=(k==VK_RIGHT)-(k==VK_LEFT),y=(k==VK_DOWN)-(k==VK_UP);
        if (ctrl || shift) {
            int amount=ctrl ? 1 : -1;
            auto b=selection_;
            b.x-=x<0 ? amount : 0; b.y-=y<0 ? amount : 0;
            b.w+=x ? amount : 0; b.h+=y ? amount : 0;
            if (b.valid()) setSelection(b,true);
        } else setSelection(selection_.moved({x,y}),true,true);
    }
}
}
