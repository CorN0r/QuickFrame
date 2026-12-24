#include "pin.hpp"
#include "dialog.hpp"
#include "theme.hpp"

#include <oleidl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <cmath>
#include <sstream>

namespace qf {
namespace {
enum Action { PinCopy=1, PinSave, PinQuick, PinPrint, PinAnnotate, PinCrop, PinThumbnail,
    PinThumbnailRegion, PinTop, PinThrough, PinSwap, PinReset, PinSize, PinGroup, PinSolo,
    PinGray, PinInvert, PinLeft, PinRight, PinHorizontal, PinVertical, PinClose, PinDestroy,
    PinColor, PinOcr, PinCode, PinEditor, PinShare, PinText, PinBackground };
constexpr int maxEdgePadding=20;

Pixel premultiply(Pixel color,unsigned alpha) {
    auto channel=[=](unsigned shift) { return (((color>>shift)&255)*alpha+127)/255; };
    return (alpha<<24)|(channel(16)<<16)|(channel(8)<<8)|channel(0);
}

class ImageDrop final : public IDropTarget {
public:
    explicit ImageDrop(App& app) : app_(app) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override {
        if (iid!=IID_IUnknown && iid!=IID_IDropTarget) { *out=nullptr; return E_NOINTERFACE; }
        *out=static_cast<IDropTarget*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++count_; }
    ULONG STDMETHODCALLTYPE Release() override { auto n=--count_; if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data,DWORD,POINTL,DWORD* effects) override {
        allowed_=query(data,CF_HDROP) || query(data,urlFormat()) || query(data,pngFormat());
        *effects=allowed_ ? *effects&DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD,POINTL,DWORD* effects) override {
        *effects=allowed_ ? *effects&DROPEFFECT_COPY : DROPEFFECT_NONE; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override { allowed_=false; return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data,DWORD,POINTL where,DWORD* effects) override {
        Pt at{where.x,where.y};
        *effects=DROPEFFECT_NONE;
        try {
            if (auto png=get(data,pngFormat());png.tymed==TYMED_HGLOBAL) {
                auto size=GlobalSize(png.hGlobal);
                auto* bytes=static_cast<const std::byte*>(GlobalLock(png.hGlobal));
                Picture picture;
                if (bytes && size<=64ull*1024*1024) {
                    try { picture=decode(std::span(bytes,size)); } catch (const std::exception&) {}
                }
                if (bytes) GlobalUnlock(png.hGlobal);
                ReleaseStgMedium(&png);
                if (picture) { app_.pinImage(picture,at); *effects=DROPEFFECT_COPY; return S_OK; }
            }
            if (auto files=get(data,CF_HDROP);files.tymed==TYMED_HGLOBAL) {
                HDROP h=static_cast<HDROP>(files.hGlobal);
                UINT n=std::min(DragQueryFileW(h,0xffffffff,nullptr,0),30u);
                std::vector<fs::path> paths;
                for (UINT i=0;i<n;++i) {
                    std::wstring file(32768,L'\0');
                    auto length=DragQueryFileW(h,i,file.data(),static_cast<UINT>(file.size()));
                    if (length) paths.emplace_back(file.substr(0,length));
                }
                ReleaseStgMedium(&files);
                for (const auto& path:paths) { app_.pasteFile(path,at); at=at+Pt{24,24}; }
                if (!paths.empty()) { *effects=DROPEFFECT_COPY; return S_OK; }
            }
            if (auto url=get(data,urlFormat());url.tymed==TYMED_HGLOBAL) {
                auto size=GlobalSize(url.hGlobal)/sizeof(wchar_t);
                const auto* raw=static_cast<const wchar_t*>(GlobalLock(url.hGlobal));
                std::wstring value;
                if (raw) {
                    auto n=wcsnlen(raw,std::min(size,static_cast<size_t>(8192)));
                    value.assign(raw,n);
                    GlobalUnlock(url.hGlobal);
                }
                ReleaseStgMedium(&url);
                if (!value.empty()) { app_.pasteUrl(value,at,value); *effects=DROPEFFECT_COPY; }
            }
        } catch (const std::exception&) {}
        return S_OK;
    }
private:
    static CLIPFORMAT urlFormat() { return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"UniformResourceLocatorW")); }
    static CLIPFORMAT pngFormat() { return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"PNG")); }
    static FORMATETC format(CLIPFORMAT f) { return {f,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL}; }
    static bool query(IDataObject* data,CLIPFORMAT f) { auto requested=format(f); return SUCCEEDED(data->QueryGetData(&requested)); }
    static STGMEDIUM get(IDataObject* data,CLIPFORMAT f) {
        STGMEDIUM storage{};
        auto requested=format(f);
        if (FAILED(data->GetData(&requested,&storage))) return {};
        if (storage.tymed!=TYMED_HGLOBAL) { ReleaseStgMedium(&storage); return {}; }
        return storage;
    }
    App& app_;
    ULONG count_=1;
    bool allowed_{};
};
}

void registerPin(HINSTANCE instance) {
    WNDCLASSW wc{};
    wc.style=CS_DBLCLKS;
    wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,IDC_SIZEALL);
    wc.lpfnWndProc=Pin::windowProc;
    wc.lpszClassName=L"QuickFrame.Pin";
    RegisterClassW(&wc);
}
Pin::Pin(App& app) : id(uniqueName()), group(app.activeGroup()), background(app.opts.background), app_(app) {}
Pin::~Pin() {
    if (hwnd_) {
        if (drops_) RevokeDragDrop(hwnd_);
        DestroyWindow(hwnd_);
    }
}
bool Pin::show(bool fitToMonitor) {
    if (hwnd_) { visibility(true); return true; }
    if (!image && original.empty()) return false;
    const auto monitor=monitorAt(location,true);
    auto origin=location;
    if (fitToMonitor && monitor.valid()) {
        origin.x=std::clamp(origin.x,monitor.x,monitor.right()-1);
        origin.y=std::clamp(origin.y,monitor.y,monitor.bottom()-1);
    }
    DWORD style=WS_EX_TOOLWINDOW|WS_EX_LAYERED|(topmost ? WS_EX_TOPMOST : 0)|(transparent ? WS_EX_TRANSPARENT : 0);
    hwnd_=CreateWindowExW(style,L"QuickFrame.Pin",L"QuickFrame · 贴图",WS_POPUP,
        origin.x,origin.y,1,1,nullptr,nullptr,app_.instance(),this);
    if (!hwnd_) return false;
    const double fittedWidth=monitor.w*0.88,fittedHeight=monitor.h*0.84;
    if (!image) {
        auto cardStyle=app_.opts.textPinStyle(GetDpiForWindow(hwnd_));
        if (monitor.valid()) {
            cardStyle.maxWidth=std::max(1,static_cast<int>(fittedWidth));
            cardStyle.maxHeight=std::max(1,static_cast<int>(fittedHeight));
        }
        image=textCard(original,color,cardStyle);
        if (!image) { DestroyWindow(hwnd_); return false; }
    }
    if (fitToMonitor && monitor.valid()) {
        zoom=std::min({1.0,fittedWidth/image->width(),fittedHeight/image->height()});
        int width=std::min(monitor.w,static_cast<int>(image->width()*zoom));
        int height=std::min(monitor.h,static_cast<int>(image->height()*zoom));
        location.x=std::clamp(origin.x,monitor.x,monitor.right()-width);
        location.y=std::clamp(origin.y,monitor.y,monitor.bottom()-height);
    }
    auto* drop=new ImageDrop(app_);
    drops_=SUCCEEDED(RegisterDragDrop(hwnd_,drop));
    drop->Release();
    present();
    ShowWindow(hwnd_,SW_SHOWNOACTIVATE);
    return true;
}
Box Pin::geometry() const {
    if (!hwnd_ || !surface_) return {};
    return surface_->bounds().pad(-edgePadding_).moved({location.x-edgePadding_,location.y-edgePadding_});
}
void Pin::visibility(bool visible) {
    if (!hwnd_ && visible) { show(); return; }
    if (hwnd_) {
        ShowWindow(hwnd_,visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (!visible) setActive(false);
    }
}
void Pin::position(Pt p) {
    location=p;
    if (hwnd_) SetWindowPos(hwnd_,nullptr,p.x-edgePadding_,p.y-edgePadding_,0,0,SWP_NOZORDER|SWP_NOSIZE|SWP_NOACTIVATE);
}
Picture Pin::picture() {
    if (!image) return {};
    if (display_) return display_;
    if (!annotations.marks().empty()) display_=annotations.render(*image,image->bounds(),image->bounds());
    else if (gray || negative) display_=image->crop(image->bounds());
    else display_=image;
    if (gray || negative) {
        for (size_t i=0;i<display_->count();++i) {
            Pixel value=display_->pixels()[i];
            unsigned r=(value>>16)&255,g=(value>>8)&255,b=value&255;
            if (gray) r=g=b=(r*54+g*183+b*19)>>8;
            if (negative) { r=255-r;g=255-g;b=255-b; }
            display_->pixels()[i]=(value&0xff000000u)|(r<<16)|(g<<8)|b;
        }
    }
    return display_;
}
void Pin::present() {
    if (!hwnd_ || !image) return;
    auto source=thumb && thumbnailImage ? thumbnailImage : picture();
    if (!source) return;
    auto monitor=monitorAt(location,true);
    double fit=std::min({zoom,4096.0/source->width(),4096.0/source->height()});
    if (thumb) fit=std::min({fit,175.0/source->width(),130.0/source->height()});
    int w=std::clamp(static_cast<int>(std::lround(source->width()*fit)),8,4096);
    int h=std::clamp(static_cast<int>(std::lround(source->height()*fit)),8,4096);
    if (!clip({location.x,location.y,w,h},desktop()).valid()) location=center(monitor)-Pt{w/2,h/2};
    const bool textPin=isTextPin();
    int padding=std::clamp(dpiScale(hwnd_,textPin ? 6 : 11),textPin ? 4 : 7,maxEdgePadding);
    int width=w+2*padding,height=h+2*padding;
    if (!surface_ || surface_->width()!=width || surface_->height()!=height) surface_=std::make_unique<Image>(width,height);
    edgePadding_=padding;
    auto resized=w==source->width() && h==source->height() ? nullptr : source->scaled(w,h,app_.opts.smooth);
    auto& content=resized ? *resized : *source;
    surface_->copy(content,content.bounds(),{padding,padding});
    Pixel* pixels=surface_->pixels();
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        Pixel& p=pixels[static_cast<size_t>(y+padding)*width+x+padding];
        unsigned a=p>>24;
        if (background>=2 && a!=255) {
            unsigned square=((x/12+y/12)&1) ? (background==2 ? 46 : 224) : (background==2 ? 74 : 250);
            unsigned r=(((p>>16)&255)*a+square*(255-a)+127)/255;
            unsigned g=(((p>>8)&255)*a+square*(255-a)+127)/255;
            unsigned b=((p&255)*a+square*(255-a)+127)/255;
            p=solid(r,g,b);
        } else if (a!=255) {
            p=premultiply(p,a);
            if (background==1 && a==0) p=0x01000000u;
        }
    }
    paintEdge();
    blend();
    SetWindowPos(hwnd_,topmost ? HWND_TOPMOST : HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
}
void Pin::paintEdge() {
    if (!surface_) return;
    bool highlighted=active_ || selected_;
    const bool textPin=isTextPin();
    int padding=edgePadding_;
    int rim=std::clamp(dpiScale(hwnd_,1),1,textPin ? 2 : 3);
    int falloff=std::max(1,padding-rim);
    std::array<Pixel,maxEdgePadding+1> shades{};
    if (textPin) {
        Pixel edge=highlighted ? solid(116,139,181) : solid(132,138,150);
        Pixel shadow=solid(10,13,18);
        unsigned borderOpacity=highlighted ? 212 : 94;
        unsigned shadowOpacity=48;
        for (int d=1;d<=padding;++d) {
            int remaining=padding-d+1;
            if (d<=rim) shades[d]=premultiply(edge,borderOpacity);
            else shades[d]=premultiply(shadow,(shadowOpacity*remaining*remaining)/(falloff*falloff));
        }
    } else if (highlighted) {
        Pixel edge=uiPixel(uiTheme(app_.opts.lightUi()).focus);
        for (int d=1;d<=padding;++d) {
            int remaining=padding-d+1;
            if (d<=rim) shades[d]=premultiply(edge,250);
            else shades[d]=premultiply(edge,(128*remaining*remaining)/(falloff*falloff));
        }
    } else {
        // Dual-layer unselected edge: crisp white inner hairline (pops on dark desktops)
        // + subtle dark outer hairline + neutral ambient drop shadow (pops on white desktops!).
        const int outerRim=std::min(padding,rim+std::max(1,dpiScale(hwnd_,1)));
        const int shadowFalloff=std::max(1,padding-outerRim);
        for (int d=1;d<=padding;++d) {
            if (d<=rim) shades[d]=premultiply(solid(255,255,255),228);
            else if (d<=outerRim) shades[d]=premultiply(solid(24,30,44),138);
            else {
                int remaining=padding-d+1;
                shades[d]=premultiply(solid(12,16,28),(86*remaining*remaining)/(shadowFalloff*shadowFalloff));
            }
        }
    }
    auto inner=surface_->bounds().pad(-padding);
    auto span=[&](Pixel* row,int x0,int x1,int dy) {
        for (int x=x0;x<x1;++x) {
            int dx=std::max(inner.x-x,x-inner.right()+1);
            int index=std::max(dx,dy)+std::min(dx,dy)/2;
            row[x]=index<=padding ? shades[index] : 0;
        }
    };
    for (int y=0;y<surface_->height();++y) {
        int dy=std::max({0,inner.y-y,y-inner.bottom()+1});
        auto* row=surface_->pixels()+static_cast<size_t>(y)*surface_->width();
        if (dy) std::fill(row+inner.x,row+inner.right(),shades[dy]);
        span(row,0,inner.x,dy);
        span(row,inner.right(),surface_->width(),dy);
    }
}
void Pin::setSelected(bool selected) {
    if (selected_==selected) return;
    selected_=selected;
    if (!active_) { paintEdge(); blend(); }
}
void Pin::setActive(bool active) {
    if (active_==active) return;
    active_=active;
    if (!selected_) { paintEdge(); blend(); }
}
BLENDFUNCTION Pin::alphaBlend() const {
    return {AC_SRC_OVER,0,static_cast<BYTE>(std::clamp(opacity,32,255)),AC_SRC_ALPHA};
}
void Pin::blend() {
    if (!hwnd_ || !surface_) return;
    POINT dest{location.x-edgePadding_,location.y-edgePadding_},src{};
    SIZE size{surface_->width(),surface_->height()};
    auto blend=alphaBlend();
    UpdateLayeredWindow(hwnd_,nullptr,&dest,&size,surface_->dc(),&src,0,&blend,ULW_ALPHA);
}
void Pin::reset() {
    opacity=255; zoom=1; thumb=false;
    present();
    app_.savePinsSoon();
}
void Pin::replace(Picture value,std::wstring source,std::optional<Pixel> swatch) {
    if (!value) return;
    image=std::move(value);
    original=std::move(source);
    color=swatch;
    thumbnailImage.reset();
    display_.reset();
    annotations.clear();
    gray=negative=thumb=false;
    dirty=true;
    present();
    app_.savePinsSoon();
}
void Pin::replaceText(std::wstring value) {
    auto swatch=parseColor(value);
    auto card=textCard(value,swatch,app_.opts.textPinStyle(GetDpiForWindow(hwnd_)));
    replace(std::move(card),std::move(value),swatch);
}
void Pin::applyCrop(Picture value,bool thumbnailOnly) {
    if (thumbnailOnly) { thumbnailImage=std::move(value); thumb=true; dirty=true; present(); app_.savePinsSoon(); }
    else replace(std::move(value));
}
void Pin::clickThrough(bool enabled) {
    transparent=enabled;
    if (hwnd_) {
        auto style=GetWindowLongPtrW(hwnd_,GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd_,GWL_EXSTYLE,enabled ? style|WS_EX_TRANSPARENT : style&~WS_EX_TRANSPARENT);
    }
    app_.savePinsSoon();
}
void Pin::transform(int command) {
    auto source=picture();
    if (!source) return;
    bool rotate=command==PinLeft || command==PinRight;
    auto dest=std::make_shared<Image>(rotate ? source->height() : source->width(),
        rotate ? source->width() : source->height());
    for (int y=0;y<source->height();++y) for (int x=0;x<source->width();++x) {
        Pt p{x,y};
        if (command==PinRight) p={source->height()-1-y,x};
        else if (command==PinLeft) p={y,source->width()-1-x};
        else if (command==PinHorizontal) p.x=source->width()-1-x;
        else if (command==PinVertical) p.y=source->height()-1-y;
        dest->pixels()[static_cast<size_t>(p.y)*dest->width()+p.x]=source->at(x,y);
    }
    replace(dest,original,color);
}
void Pin::scale(double factor,std::optional<Pt> around) {
    zoom=std::clamp(zoom*factor,0.03,12.0);
    thumb=false;
    if (around) {
        auto previous=geometry();
        double ratio=std::min({zoom,4096.0/image->width(),4096.0/image->height()});
        double horizontal=previous.w>0 ? (around->x-location.x)/static_cast<double>(previous.w) : 0;
        double vertical=previous.h>0 ? (around->y-location.y)/static_cast<double>(previous.h) : 0;
        location={around->x-static_cast<int>(image->width()*ratio*horizontal),
            around->y-static_cast<int>(image->height()*ratio*vertical)};
    }
    present();
    app_.savePinsSoon();
}
void Pin::changeOpacity(int amount) {
    auto apply=[amount](Pin& p) {
        p.opacity=std::clamp(p.opacity+amount,32,255);
        p.blend();
    };
    if (selected_) { for (const auto& p:app_.pins_) if (p->isSelected() && !p->closed) apply(*p); }
    else apply(*this);
    app_.savePinsSoon();
}
void Pin::edit(Send action) {
    Request request;
    request.pin=this;
    request.send=action;
    request.holds=true;
    app_.start(request);
}
void Pin::toggleThumb() { thumb=!thumb; present(); app_.savePinsSoon(); }
void Pin::editColor() {
    if (auto value=prompt(hwnd_,L"编辑色卡",L"输入十六进制或 RGB 值",
        color ? colorText(*color,false) : L"#315ABC",app_.opts.lightUi())) {
        if (auto swatch=parseColor(*value)) replace(textCard({},swatch),*value,swatch);
    }
}
void Pin::setZoom() {
    auto value=prompt(hwnd_,L"贴图尺寸",L"输入缩放百分比，或输入宽 × 高中的宽度后加 px",
        std::to_wstring(static_cast<int>(std::lround(zoom*100)))+L"%",app_.opts.lightUi());
    if (!value) return;
    auto s=lower(trim(*value));
    if (s.ends_with(L"px")) {
        if (auto width=number(s.substr(0,s.size()-2),8,4096))
            scale(*width/image->width()/zoom);
    } else {
        if (s.ends_with(L"%")) s.pop_back();
        if (auto ratio=number(s,3,1200)) scale(*ratio/100/zoom);
    }
}
void Pin::showPixel() {
    auto b=geometry();
    auto screen=cursor();
    auto source=picture();
    if (!source || !b.has(screen)) return;
    int x=std::clamp((screen.x-b.x)*source->width()/b.w,0,source->width()-1);
    int y=std::clamp((screen.y-b.y)*source->height()/b.h,0,source->height()-1);
    auto p=source->at(x,y);
    app_.pick(p,down(VK_SHIFT));
}
void Pin::drag(Pt to) {
    auto delta=to-pointer_;
    pointer_=to;
    if (resizeMode_) {
        auto b=geometry();
        double ratio=1.0;
        if (resizeMode_==1 && b.w>0 && delta.x) ratio=static_cast<double>(std::max(8,b.w+delta.x))/b.w;
        else if (resizeMode_==2 && b.h>0 && delta.y) ratio=static_cast<double>(std::max(8,b.h+delta.y))/b.h;
        else if (resizeMode_==3 && b.w>0 && b.h>0) {
            double rx=static_cast<double>(std::max(8,b.w+delta.x))/b.w;
            double ry=static_cast<double>(std::max(8,b.h+delta.y))/b.h;
            ratio=std::abs(rx-1.0)>=std::abs(ry-1.0) ? rx : ry;
        }
        if (ratio!=1.0) scale(ratio);
        return;
    }
    if (selected_) {
        for (auto& p:app_.pins_) if (p->isSelected() && !p->closed) p->position(p->location+delta);
    } else position(location+delta);
}
LRESULT CALLBACK Pin::windowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto* pin=reinterpret_cast<Pin*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        pin=static_cast<Pin*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        pin->hwnd_=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(pin));
    }
    if (!pin) return DefWindowProcW(hwnd,msg,wp,lp);
    try { return pin->message(msg,wp,lp); }
    catch (const std::exception&) { pin->app_.notify(L"贴图操作未完成"); return 0; }
}
LRESULT Pin::message(UINT msg,WPARAM wp,LPARAM lp) {
    switch (msg) {
    case WM_NCDESTROY: SetWindowLongPtrW(hwnd_,GWLP_USERDATA,0); hwnd_=nullptr; return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT:
        if (wp && surface_) {
            auto w=surface_->width(),h=surface_->height();
            AlphaBlend(reinterpret_cast<HDC>(wp),0,0,w,h,surface_->dc(),0,0,w,h,alphaBlend());
        }
        return 0;
    case WM_ACTIVATE: setActive(LOWORD(wp)!=WA_INACTIVE && !HIWORD(wp)); break;
    case WM_NCHITTEST:
        if (transparent || !geometry().pad(2).has({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)})) return HTTRANSPARENT;
        break;
    case WM_DPICHANGED: {
        UINT newDpi=LOWORD(wp);
        if (isTextPin() && newDpi) {
            auto style=app_.opts.textPinStyle(newDpi);
            if (auto card=textCard(original,color,style)) {
                image=std::move(card);
                display_.reset();
            }
        }
        present();
        return 0;
    }
    case WM_SETCURSOR: {
        auto p=cursor();
        auto area=geometry();
        int edgeHit=std::max(7,dpiScale(hwnd_,7));
        bool onRight=p.x>=area.right()-edgeHit && p.x<=area.right()+2;
        bool onBottom=p.y>=area.bottom()-edgeHit && p.y<=area.bottom()+2;
        int mode=moving_ ? resizeMode_ : ((onRight ? 1 : 0)|(onBottom ? 2 : 0));
        LPCWSTR cursorId=mode==3 ? IDC_SIZENWSE : mode==1 ? IDC_SIZEWE : mode==2 ? IDC_SIZENS : IDC_SIZEALL;
        SetCursor(LoadCursorW(nullptr,cursorId));
        return TRUE;
    }
    case WM_LBUTTONDOWN: {
        if (down(VK_CONTROL)) {
            setActive(false);
            setSelected(!selected_);
            return 0;
        }
        SetFocus(hwnd_);
        setActive(true);
        pointer_=cursor();
        auto area=geometry();
        int edgeHit=std::max(7,dpiScale(hwnd_,7));
        bool onRight=pointer_.x>=area.right()-edgeHit;
        bool onBottom=pointer_.y>=area.bottom()-edgeHit;
        resizeMode_=(onRight ? 1 : 0)|(onBottom ? 2 : 0);
        moving_=true;
        SetCapture(hwnd_);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (moving_) drag(cursor());
        return 0;
    case WM_CAPTURECHANGED:
        if (moving_) { moving_=false; resizeMode_=0; app_.savePinsSoon(); }
        return 0;
    case WM_LBUTTONUP:
        if (moving_) { moving_=false; resizeMode_=0; ReleaseCapture(); app_.savePinsSoon(); }
        return 0;
    case WM_LBUTTONDBLCLK:
        if (down(VK_SHIFT)) toggleThumb();
        else if (down(VK_CONTROL)) { setActive(false); setSelected(!selected_); }
        else app_.closePins(this,false);
        return 0;
    case WM_MBUTTONUP: reset(); return 0;
    case WM_RBUTTONUP: menu(cursor()); return 0;
    case WM_CONTEXTMENU: if (lp==-1) { menu(center(geometry())); return 0; } break;
    case WM_MOUSEWHEEL: {
        int steps=GET_WHEEL_DELTA_WPARAM(wp)/WHEEL_DELTA;
        if (down(VK_CONTROL)) {
            changeOpacity(steps*13);
            app_.showHud(L"透明度 "+std::to_wstring(std::lround(opacity*100.0/255.0))+L"%",900);
        } else {
            scale(std::pow(1.15,steps),Pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            app_.showHud(L"缩放 "+std::to_wstring(static_cast<int>(std::lround(zoom*100.0)))+L"%",900);
        }
        return 0;
    }
    case WM_KEYDOWN: key(wp); return 0;
    case WM_SYSKEYDOWN:
        if (wp==VK_MENU) { pixelTip_=true; return 0; }
        if (wp==VK_F4) { app_.closePins(this,false); return 0; }
        break;
    case WM_SYSKEYUP: if (wp==VK_MENU) { pixelTip_=false; return 0; } break;
    case WM_CLOSE: app_.closePins(this,false); return 0;
    }
    return DefWindowProcW(hwnd_,msg,wp,lp);
}
void Pin::key(WPARAM k) {
    bool ctrl=down(VK_CONTROL),shift=down(VK_SHIFT);
    if (k==VK_ESCAPE || (ctrl && k=='W')) { app_.closePins(this,shift); return; }
    if (pixelTip_ && k=='C') { showPixel(); return; }
    if (ctrl && shift && k=='C' && !original.empty()) { copyText(hwnd_,original); return; }
    if (ctrl && k=='A') {
        for (auto& p:app_.pins_) if (!p->closed && p->group==group) p->setSelected(true);
        return;
    }
    if (ctrl && k=='V') {
        auto content=readClipboard(hwnd_);
        if (content.image) replace(content.image);
        else if (!content.files.empty()) { if (auto picture=decode(content.files.front())) replace(picture); }
        else if (!content.text.empty()) replaceText(std::move(content.text));
        return;
    }
    if (app_.opts.pressed(L"copy",k)) { app_.useResult(picture(),Send::Clipboard,hwnd_); return; }
    if (app_.opts.pressed(L"save",k)) { app_.useResult(picture(),Send::File,hwnd_); return; }
    if (app_.opts.pressed(L"quick",k)) { app_.useResult(picture(),Send::Quick,hwnd_); return; }
    if (app_.opts.pressed(L"print",k)) { app_.useResult(picture(),Send::Print,hwnd_); return; }
    if (app_.opts.pressed(L"ocr",k)) { app_.useResult(picture(),Send::Ocr,hwnd_); return; }
    if (k==VK_SPACE) { edit(Send::Apply); return; }
    if (!ctrl && k>='1' && k<='4') { transform(k=='1' ? PinRight : k=='2' ? PinLeft : k=='3' ? PinHorizontal : PinVertical); return; }
    if (k=='5' || k=='6') {
        if (k=='5') gray=!gray; else negative=!negative;
        appearanceChanged(); app_.savePinsSoon(); return;
    }
    if (k==VK_OEM_PLUS || k==VK_ADD || k==VK_OEM_MINUS || k==VK_SUBTRACT) {
        bool plus=k==VK_OEM_PLUS || k==VK_ADD;
        if (ctrl) changeOpacity(plus ? 13 : -13);
        else scale(plus ? 1.15 : 1/1.15);
        return;
    }
    if (k>=VK_LEFT && k<=VK_DOWN) {
        position(location+Pt{(k==VK_RIGHT)-(k==VK_LEFT),(k==VK_DOWN)-(k==VK_UP)});
        app_.savePinsSoon();
    }
}
void Pin::menu(Pt p) {
    auto menu=CreatePopupMenu();
    auto add=[&](int action,const wchar_t* label,bool checked=false) {
        AppendMenuW(menu,MF_STRING|(checked ? MF_CHECKED : 0),action,label);
    };
    add(PinCopy,L"复制图像\tCtrl+C");
    if (!original.empty()) add(PinText,L"复制原始文本\tCtrl+Shift+C");
    add(PinSave,L"另存为…\tCtrl+S");
    add(PinQuick,L"快速保存\tCtrl+Shift+S");
    add(PinAnnotate,L"编辑标注\tSpace");
    add(PinCrop,L"裁剪贴图…");
    add(PinSwap,L"以剪贴板替换\tCtrl+V");
    add(PinOcr,L"提取文字\tCtrl+O");
    add(PinCode,L"识别二维码 / 条码");
    if (color) add(PinColor,L"编辑色卡…");
    HMENU view=CreatePopupMenu();
    AppendMenuW(view,MF_STRING,PinSize,L"尺寸与缩放…");
    AppendMenuW(view,MF_STRING,PinReset,L"重置大小和不透明度");
    AppendMenuW(view,MF_STRING|(thumb ? MF_CHECKED : 0),PinThumbnail,L"缩略图");
    AppendMenuW(view,MF_STRING,PinThumbnailRegion,L"局部缩略图…");
    AppendMenuW(view,MF_STRING,PinLeft,L"逆时针旋转");
    AppendMenuW(view,MF_STRING,PinRight,L"顺时针旋转");
    AppendMenuW(view,MF_STRING,PinHorizontal,L"水平翻转");
    AppendMenuW(view,MF_STRING,PinVertical,L"垂直翻转");
    AppendMenuW(view,MF_STRING|(gray ? MF_CHECKED : 0),PinGray,L"灰度");
    AppendMenuW(view,MF_STRING|(negative ? MF_CHECKED : 0),PinInvert,L"反色");
    AppendMenuW(view,MF_STRING,PinBackground,L"切换透明背景样式");
    AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(view),L"显示方式");
    add(PinTop,L"保持置顶",topmost);
    add(PinThrough,L"鼠标穿透",transparent);
    add(PinSolo,L"只显示所选贴图",app_.solo_);
    add(PinGroup,L"移到贴图组…");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(PinPrint,L"打印…");
    add(PinShare,L"系统分享…");
    add(PinEditor,L"交给外部编辑器");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(PinClose,L"关闭并允许恢复\tEsc");
    add(PinDestroy,L"永久移除此贴图\tShift+Esc");
    SetForegroundWindow(hwnd_);
    int command=showUiMenu(menu,hwnd_,p,app_.opts.lightUi());
    switch (command) {
    case PinCopy: app_.useResult(picture(),Send::Clipboard,hwnd_); break;
    case PinText: copyText(hwnd_,original); break;
    case PinSave: app_.useResult(picture(),Send::File,hwnd_); break;
    case PinQuick: app_.useResult(picture(),Send::Quick,hwnd_); break;
    case PinPrint: app_.useResult(picture(),Send::Print,hwnd_); break;
    case PinOcr: app_.useResult(picture(),Send::Ocr,hwnd_); break;
    case PinCode: app_.useResult(picture(),Send::Code,hwnd_); break;
    case PinEditor: app_.useResult(picture(),Send::Editor,hwnd_); break;
    case PinShare: app_.useResult(picture(),Send::Share,hwnd_); break;
    case PinAnnotate: edit(Send::Apply); break;
    case PinCrop: edit(Send::PinCrop); break;
    case PinThumbnailRegion: edit(Send::PinThumb); break;
    case PinThumbnail: toggleThumb(); break;
    case PinTop: topmost=!topmost; present(); app_.savePinsSoon(); break;
    case PinThrough: clickThrough(!transparent); break;
    case PinReset: reset(); break;
    case PinSize: setZoom(); break;
    case PinGroup: app_.setPinGroup(this); break;
    case PinSolo: setSelected(true); app_.solo_=!app_.solo_; app_.updateVisibility(); break;
    case PinGray: gray=!gray; appearanceChanged(); app_.savePinsSoon(); break;
    case PinInvert: negative=!negative; appearanceChanged(); app_.savePinsSoon(); break;
    case PinLeft: case PinRight: case PinHorizontal: case PinVertical: transform(command); break;
    case PinColor: editColor(); break;
    case PinSwap: { auto contents=readClipboard(hwnd_); if (contents.image) replace(contents.image);
        else if (!contents.files.empty()) replace(decode(contents.files.front()));
        else if (!contents.text.empty()) replaceText(std::move(contents.text));
        break; }
    case PinBackground: background=(background+1)%4; present(); app_.savePinsSoon(); break;
    case PinClose: app_.closePins(this,false); break;
    case PinDestroy:
        if (confirm(hwnd_,L"移除贴图",L"永久移除选中的贴图？",L"移除",app_.opts.lightUi())) app_.closePins(this,true);
        break;
    }
}
}
