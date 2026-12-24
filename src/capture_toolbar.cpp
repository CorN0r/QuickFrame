#include "capture_toolbar.hpp"
#include "theme.hpp"

#include <initializer_list>

using namespace Gdiplus;

namespace qf {
const CaptureToolbar::Control* CaptureToolbar::hit(Pt point) const {
    if (!bounds.has(point)) return nullptr;
    auto it=std::find_if(controls.begin(),controls.end(),[point](const Control& control) {
        return control.bounds.has(point);
    });
    return it==controls.end() ? nullptr : &*it;
}

namespace {
int scaled(UINT dpi,int value) { return std::max(1,MulDiv(value,dpi ? dpi : 96,96)); }

Box safeArea(Box monitor,UINT dpi) {
    return monitor.pad(-std::max(1,std::min({scaled(dpi,7),monitor.w/8,monitor.h/8})));
}

CaptureToolbar placeBar(Box anchor,Box safe,UINT dpi,std::span<const CaptureButton> buttons,int optionsHeight,bool options) {
    CaptureToolbar result;
    if (!anchor.valid() || !safe.valid() || buttons.empty()) return result;
    const auto px=[dpi](int value) { return scaled(dpi,value); };
    const int padding=4, groupGap=8;
    int units=padding*2;
    for (const auto& button:buttons) units+=button.width+(button.newGroup ? groupGap : 0);
    int width=std::min(px(units),safe.w);
    int height=options ? std::min(px(captureOptionsHeight),safe.bottom()-anchor.bottom()-px(captureOptionsGap)) :
        std::min(px(captureToolbarHeight),safe.h);
    if (width<static_cast<int>(buttons.size())*2 || height<8) return result;
    int gap=px(captureToolbarGap);
    int total=std::min(height+optionsHeight,safe.h);
    int below=anchor.bottom()+gap,above=anchor.y-total-gap;
    int y=options ? anchor.bottom()+px(captureOptionsGap) :
        below+total<=safe.bottom() ? below : above>=safe.y ? above : anchor.bottom()-total-gap;
    int x=options ? anchor.x : anchor.right()-width;
    result.bounds={std::clamp(x,safe.x,safe.right()-width),std::clamp(y,safe.y,safe.bottom()-total),width,height};
    auto toX=[&](int position) { return result.bounds.x+MulDiv(position,width,units); };
    int inset=std::min(px(3),height/4);
    int position=padding;
    result.controls.reserve(buttons.size());
    for (const auto& button:buttons) {
        int divider=button.newGroup ? toX(position+groupGap/2) : 0;
        if (button.newGroup) position+=groupGap;
        int left=toX(position);
        position+=button.width;
        result.controls.push_back({button,{left,result.bounds.y+inset,toX(position)-left,height-inset*2},divider});
    }
    return result;
}
}

CaptureToolbar placeCaptureToolbar(Box selection,Box monitor,UINT dpi,std::span<const CaptureButton> buttons,bool reserveOptions) {
    int extra=reserveOptions ? scaled(dpi,captureOptionsHeight)+scaled(dpi,captureOptionsGap) : 0;
    return placeBar(selection,safeArea(monitor,dpi),dpi,buttons,extra,false);
}
CaptureToolbar placeToolOptions(Box primary,Box monitor,UINT dpi,std::span<const CaptureButton> buttons) {
    return placeBar(primary,safeArea(monitor,dpi),dpi,buttons,0,true);
}

Box captureSliderTrack(Box b) {
    const int padding=std::max(4,b.h/4);
    return {b.x+padding,b.y+b.h/2-1,std::max(1,b.w-b.h-padding),3};
}

Box placeSizeBadge(Box selection,Box monitor,int width,int height,int gap) {
    if (!selection.valid() || !monitor.valid()) return {};
    auto safe=monitor.pad(-std::max(1,std::min({gap,monitor.w/8,monitor.h/8})));
    width=std::min(width,safe.w);
    height=std::min(height,safe.h);
    int above=selection.y-height-gap;
    int y=above>=safe.y ? above : selection.y+gap;
    return {std::clamp(selection.x,safe.x,safe.right()-width),
        std::clamp(y,safe.y,safe.bottom()-height),width,height};
}

namespace {
void floatingPanel(Graphics& g,Box bounds) {
    if (!bounds.valid()) return;
    auto radius=static_cast<float>(capturePanelRadius(bounds.h));
    // Machined obsidian viewfinder elevation shadow
    roundFill(g,bounds.moved({0,4}).pad(1),radius+1.f,Color(24,0,0,0));
    roundFill(g,bounds.moved({0,2}),radius+0.5f,Color(38,0,0,0));
    roundFill(g,bounds.moved({0,1}),radius,Color(48,0,0,0));
    Pen rim(uiColor(hudBorder));
    roundFill(g,bounds,radius,uiColor(hudSurface),&rim);
    // Subtle top specular inner highlight (anodized aluminum sheen)
    int hiInset=static_cast<int>(radius)+2;
    if (bounds.w>hiInset*2+4) {
        Pen specular(Color(24,255,255,255),1.f);
        g.DrawLine(&specular,bounds.x+hiInset,bounds.y+1,bounds.right()-hiInset,bounds.y+1);
    }
}

void drawIcon(Graphics& g,CaptureIcon icon,Box box,Color color,Pixel swatch,bool checked=false,bool pulseOn=true,
    COLORREF accentColor=hudAccent,COLORREF surfaceColor=hudSurface) {
    if (!box.valid()) return;
    auto state=g.Save();
    g.TranslateTransform(static_cast<float>(box.x),static_cast<float>(box.y));
    g.ScaleTransform(box.w/20.f,box.h/20.f);
    Pen pen(color,1.45f);
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    SolidBrush stroke(color);
    auto line=[&](std::initializer_list<PointF> points) {
        g.DrawLines(&pen,points.begin(),static_cast<INT>(points.size()));
    };
    auto dot=[&](float x,float y,float size) {
        g.FillEllipse(&stroke,x-size/2,y-size/2,size,size);
    };
    switch (icon) {
    case CaptureIcon::Select:
        line({{4.5f,3.f},{15.8f,10.7f},{10.4f,11.5f},{8.1f,16.9f},{4.5f,3.f}});
        line({{10.5f,11.5f},{13.5f,16.1f}});
        break;
    case CaptureIcon::Rectangle:
        g.DrawRectangle(&pen,3,5,14,10);
        break;
    case CaptureIcon::Pen:
        line({{4,16},{5,12},{14,3},{17,6},{8,15},{4,16}});
        line({{12.3f,4.8f},{15.2f,7.8f}});
        break;
    case CaptureIcon::Ellipse:
        g.DrawEllipse(&pen,3,5,14,10);
        break;
    case CaptureIcon::RoundBox: {
        g.DrawArc(&pen,3,5,6,6,180,90);
        g.DrawArc(&pen,11,5,6,6,270,90);
        g.DrawArc(&pen,11,9,6,6,0,90);
        g.DrawArc(&pen,3,9,6,6,90,90);
        line({{6,5},{14,5}});
        line({{6,15},{14,15}});
        line({{3,8},{3,12}});
        line({{17,8},{17,12}});
        break;
    }
    case CaptureIcon::Arrow:
        line({{4,15},{15.5f,4.5f},{10.3f,4.5f}});
        line({{15.5f,4.5f},{15.5f,9.7f}});
        break;
    case CaptureIcon::Line:
        line({{4,15},{16,5}});
        break;
    case CaptureIcon::Polyline:
        line({{3,14},{8,6},{12,12},{17,5}});
        break;
    case CaptureIcon::Marker:
        line({{4,15},{6,11},{14,3},{17,6},{9,14},{4,15}});
        line({{6,11},{9,14}});
        line({{4,18},{14,18}});
        break;
    case CaptureIcon::Blur:
        for (float x:{5.f,10.f,15.f}) for (float y:{5.f,10.f,15.f}) dot(x,y,x==10.f || y==10.f ? 2.8f : 1.4f);
        break;
    case CaptureIcon::Mosaic:
        g.DrawRectangle(&pen,4,4,12,12);
        g.FillRectangle(&stroke,4,4,6,6);
        g.FillRectangle(&stroke,10,10,6,6);
        break;
    case CaptureIcon::Text:
        line({{4,5},{16,5}});
        line({{10,5},{10,16}});
        line({{7,16},{13,16}});
        break;
    case CaptureIcon::Number:
        g.DrawEllipse(&pen,2.9f,2.9f,14.2f,14.2f);
        line({{7.9f,8},{10,6.5f},{10,13.6f}});
        line({{8.1f,13.6f},{12,13.6f}});
        break;
    case CaptureIcon::Ocr: {
        line({{3,7},{3,3},{6.8f,3}});
        line({{13.2f,3},{17,3},{17,7}});
        line({{3,13},{3,17},{6.8f,17}});
        line({{13.2f,17},{17,17},{17,13}});
        line({{6.7f,7.5f},{13.2f,7.5f}});
        line({{6.7f,10.6f},{11.2f,10.6f}});
        line({{6.7f,13.7f},{12,13.7f}});
        SolidBrush scan(color);
        g.FillEllipse(&scan,14.6f,9.1f,2.8f,2.8f);
        break;
    }
    case CaptureIcon::Erase:
        line({{3.5f,12},{11.7f,4},{17,9.3f},{10.3f,16},{7.5f,16},{3.5f,12}});
        line({{7.2f,8.4f},{13.3f,14.5f}});
        line({{10.5f,16},{17,16}});
        break;
    case CaptureIcon::Undo:
        line({{8,4.6f},{3.8f,8.5f},{8,12.4f}});
        g.DrawBezier(&pen,4.2f,8.5f,10.f,8.5f,15.8f,8.1f,16.1f,15.2f);
        break;
    case CaptureIcon::Redo:
        line({{12,4.6f},{16.2f,8.5f},{12,12.4f}});
        g.DrawBezier(&pen,15.8f,8.5f,10.f,8.5f,4.2f,8.1f,3.9f,15.2f);
        break;
    case CaptureIcon::Pin:
        line({{7,4},{13,4},{12.6f,8.5f},{15.3f,12},{4.7f,12},{7.4f,8.5f},{7,4}});
        line({{10,12},{10,17.5f}});
        break;
    case CaptureIcon::Save:
    case CaptureIcon::StopSave:
        line({{10,3},{10,12},{6.5f,8.8f}});
        line({{10,12},{13.5f,8.8f}});
        line({{3.5f,12},{3.5f,16.5f},{16.5f,16.5f},{16.5f,12}});
        break;
    case CaptureIcon::Copy:
    case CaptureIcon::StopCopy:
        line({{5.5f,13.5f},{3.5f,13.5f},{3.5f,3.5f},{13.5f,3.5f},{13.5f,5.5f}});
        g.DrawRectangle(&pen,7.f,7.f,9.5f,9.5f);
        break;
    case CaptureIcon::Apply:
        line({{4,10},{8.2f,14.1f},{16,6}});
        break;
    case CaptureIcon::RecordGif: {
        // Calm monochrome viewfinder glyph on capture bar (no red glare until recording starts)
        g.DrawRectangle(&pen,2.9f,4.9f,14.2f,10.2f);
        g.FillEllipse(&stroke,7.4f,7.4f,5.2f,5.2f);
        break;
    }
    case CaptureIcon::RecordTime: {
        SolidBrush record(uiColor(recordingRed,pulseOn ? 255 : 115));
        float d=pulseOn ? 8.f : 6.8f;
        g.FillEllipse(&record,10.f-d/2.f,10.f-d/2.f,d,d);
        break;
    }
    case CaptureIcon::More:
        for (float x:{4.5f,10.f,15.5f}) dot(x,10,2.65f);
        break;
    case CaptureIcon::Close:
        line({{6,6},{14,14}});
        line({{14,6},{6,14}});
        break;
    case CaptureIcon::Swatch: {
        // Circular color dot with concentric selection ring (eliminates flat square look)
        if (checked) {
            Pen ring(uiColor(accentColor),1.7f);
            g.DrawEllipse(&ring,1.5f,1.5f,17.f,17.f);
            Pen spacer(uiColor(surfaceColor),1.3f);
            g.DrawEllipse(&spacer,3.1f,3.1f,13.8f,13.8f);
        }
        float inset=checked ? 4.f : 3.2f;
        float d=20.f-inset*2.f;
        SolidBrush fill{Color(swatch|0xff000000u)};
        g.FillEllipse(&fill,inset,inset,d,d);
        Pen rim(Color(78,255,255,255),0.9f);
        g.DrawEllipse(&rim,inset,inset,d,d);
        break;
    }
    case CaptureIcon::ColorWheel: {
        // Multi-hue color-wheel ring + active color center dot (clearly distinct from preset swatches)
        const Color hues[]={
            Color(255,241,76,92),Color(255,255,176,58),Color(255,62,205,173),
            Color(255,63,113,255),Color(255,168,85,247),Color(255,236,72,153)
        };
        for (int i=0;i<6;++i) {
            Pen arc(hues[i],2.8f);
            g.DrawArc(&arc,2.4f,2.4f,15.2f,15.2f,static_cast<float>(i*60-90),64.f);
        }
        SolidBrush centerFill{Color(swatch|0xff000000u)};
        g.FillEllipse(&centerFill,6.2f,6.2f,7.6f,7.6f);
        Pen centerRim(uiColor(surfaceColor),1.2f);
        g.DrawEllipse(&centerRim,6.2f,6.2f,7.6f,7.6f);
        break;
    }
    case CaptureIcon::Label:
    case CaptureIcon::Slider:
        break;
    }
    if (icon==CaptureIcon::StopSave || icon==CaptureIcon::StopCopy) {
        SolidBrush record(uiColor(recordingRed));
        g.FillRectangle(&record,15.f,1.f,5.f,5.f);
    }
    g.Restore(state);
}

bool enabled(CaptureIcon icon,const CaptureToolbarState& state) {
    if (icon==CaptureIcon::Undo) return state.canUndo;
    if (icon==CaptureIcon::Redo) return state.canRedo;
    return true;
}
Box glyphBox(const CaptureToolbar::Control& control) {
    Box b=control.bounds;
    int size=std::max(1,std::min(b.w-3,MulDiv(b.h,20,28)));
    bool label=!control.button.label.empty() && b.w>b.h+8;
    return {label ? b.x+std::max(2,(b.h-size)/2) : b.x+(b.w-size)/2,b.y+(b.h-size)/2,size,size};
}
}

void drawCaptureToolbar(HDC dc,const CaptureToolbar& toolbar,const CaptureToolbarState& state,HFONT font) {
    if (!toolbar.bounds.valid()) return;
    const Color foreground=uiColor(hudInk);
    const Color border=uiColor(hudBorder);
    const Color faded=uiColor(hudDisabled);
    const float outerR=static_cast<float>(capturePanelRadius(toolbar.bounds.h));
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        floatingPanel(g,toolbar.bounds);
        SolidBrush separator(uiColor(hudDivider));
        for (const auto& control:toolbar.controls) {
            auto b=control.bounds;
            if (control.button.newGroup) {
                g.FillRectangle(&separator,control.dividerX,b.y+b.h/5,1,std::max(1,b.h*3/5));
            }
            auto icon=control.button.icon;
            bool isEnabled=enabled(icon,state);
            bool hot=control.button.command>0 && isEnabled && control.button.command==state.hovered;
            bool active=control.button.checked || control.button.command==state.currentTool;
            int inset=std::max(0,b.y-toolbar.bounds.y);
            float radius=std::max(2.f,outerR-static_cast<float>(inset));
            Color iconColor=isEnabled ? foreground : faded;
            if (control.button.primary && isEnabled) {
                // Restrained warm amber pill only for explicit Apply confirmation on pin editing
                roundFill(g,b,radius,uiColor(hot ? hudAccent : hudAccentBg));
                iconColor=uiColor(hot ? hudSelectionShadow : hudAccent);
            } else if ((active && icon!=CaptureIcon::Swatch) || hot) {
                roundFill(g,b,radius,uiColor(active ? hudAccentBg : hudHover));
                if (active && isEnabled) iconColor=uiColor(hudAccent);
                else if (hot && isEnabled) iconColor=uiColor(hudSelection);
            }
            if (icon==CaptureIcon::Slider) {
                const auto slider=control.button.slider;
                auto track=captureSliderTrack(b);
                int width=MulDiv(slider.value-slider.min,track.w,slider.max-slider.min);
                auto tint=uiColor(hudAccent);
                roundFill(g,track,1.f,border);
                roundFill(g,{track.x,track.y,width,track.h},1.f,tint);
                int knob=std::max(6,b.h/3);
                roundFill(g,{track.x+width-knob/2,center(track).y-knob/2,knob,knob},knob/2.f,tint);
            } else {
                drawIcon(g,icon,glyphBox(control),iconColor,control.button.swatch,active,state.pulseOn,
                    hudAccent,hudSurface);
            }
        }
    }
    HGDIOBJ previous=SelectObject(dc,font);
    for (const auto& control:toolbar.controls) {
        auto b=control.bounds;
        if (control.button.icon==CaptureIcon::Slider) {
            auto value=std::to_wstring(control.button.slider.value);
            text(dc,{b.right()-b.h,b.y,b.h,b.h},value,hudInk,DT_VCENTER|DT_CENTER|DT_SINGLELINE);
            continue;
        }
        if (control.button.label.empty()) continue;
        bool isEnabled=enabled(control.button.icon,state);
        bool hot=control.button.command>0 && isEnabled && control.button.command==state.hovered;
        bool active=control.button.checked || control.button.command==state.currentTool;
        COLORREF labelColor=control.button.primary ? (hot ? hudSelectionShadow : hudAccent) : active ? hudAccent : hudInk;
        if (control.button.icon==CaptureIcon::Label) {
            text(dc,b.pad(-2),control.button.label,labelColor,
                DT_VCENTER|DT_CENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
            continue;
        }
        if (b.w<=b.h+8) continue;
        auto icon=glyphBox(control);
        int x=icon.right()+2;
        text(dc,{x,control.bounds.y,control.bounds.right()-x-2,control.bounds.h},control.button.label,labelColor,
            DT_VCENTER|DT_CENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
    }
    SelectObject(dc,previous);
}

void drawCaptureBadge(HDC dc,Box bounds,std::wstring_view label,HFONT font,bool) {
    if (!bounds.valid() || label.empty()) return;
    {
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        auto radius=static_cast<float>(capturePanelRadius(bounds.h));
        roundFill(g,bounds.moved({0,2}),radius,Color(40,0,0,0));
        Pen rim(Color(54,255,255,255),1.f);
        roundFill(g,bounds,radius,Color(226,20,23,30),&rim);
    }
    auto previous=SelectObject(dc,font);
    text(dc,bounds,label,hudInk,DT_VCENTER|DT_CENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
    SelectObject(dc,previous);
}

void drawCaptureHint(HDC dc,Box bounds,int anchor,bool above,std::wstring_view label,HFONT font) {
    if (!bounds.valid() || label.empty()) return;
    int pointer=std::max(2,bounds.h/6);
    Box body{bounds.x,bounds.y+(above ? 0 : pointer),bounds.w,bounds.h-pointer};
    int inset=std::min(bounds.w/2,body.h/2);
    int x=std::clamp(anchor,bounds.x+inset,bounds.right()-inset);
    {
        Graphics graphics(dc);
        graphics.SetSmoothingMode(SmoothingModeAntiAlias);
        float radius=std::max(3.f,body.h*0.24f);
        auto fill=uiColor(hudSurface);
        Pen rim(uiColor(hudBorder),1.f);
        roundFill(graphics,body.moved({0,2}),radius,Color(56,0,0,0));
        roundFill(graphics,body,radius,fill,&rim);
        int base=above ? body.bottom()-2 : body.y+1;
        const Point points[]={{x-pointer,base},{x,above ? bounds.bottom()-1 : bounds.y},{x+pointer,base}};
        SolidBrush brush(fill);
        graphics.FillPolygon(&brush,points,3);
    }
    auto previous=SelectObject(dc,font);
    text(dc,body.pad(-2),label,hudInk,DT_VCENTER|DT_CENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
    SelectObject(dc,previous);
}

void drawCaptureGlyph(HDC dc,Box bounds,CaptureIcon icon,COLORREF color) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    Color foreground;
    foreground.SetFromCOLORREF(color);
    drawIcon(g,icon,bounds,foreground,0);
}

void drawTextGrip(HDC dc,Box bounds,TextGrip grip,bool,bool highlighted,float angle) {
    if (!bounds.valid()) return;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    Pen rim(uiColor(highlighted ? hudAccent : hudBorder),1.f);
    roundFill(g,bounds.moved({0,1}),bounds.w*0.5f,Color(85,0,0,0));
    roundFill(g,bounds,bounds.w*0.5f,uiColor(highlighted ? hudAccentBg : hudSurface),&rim);
    g.TranslateTransform(bounds.x+bounds.w*0.5f,bounds.y+bounds.h*0.5f);
    g.ScaleTransform(bounds.w/20.f,bounds.h/20.f);
    Pen pen(uiColor(highlighted ? hudAccent : hudInk),1.45f);
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    if (grip==TextGrip::Rotate) {
        g.DrawArc(&pen,-4.6f,-4.6f,9.2f,9.2f,-33.f,294.f);
        g.DrawLine(&pen,-0.7f,-4.55f,2.7f,-4.6f);
        const PointF arrow[]={{-0.9f,-6.9f},{2.7f,-4.6f},{-0.9f,-2.3f}};
        g.DrawLines(&pen,arrow,3);
    } else {
        if (angle!=0.f) g.RotateTransform(angle);
        if (grip==TextGrip::BottomLeft || grip==TextGrip::TopRight) g.ScaleTransform(-1.f,1.f);
        g.DrawLine(&pen,-4.f,-4.f,4.f,4.f);
        const PointF upper[]={{-4.f,0.f},{-4.f,-4.f},{0.f,-4.f}};
        const PointF lower[]={{0.f,4.f},{4.f,4.f},{4.f,0.f}};
        g.DrawLines(&pen,upper,3);
        g.DrawLines(&pen,lower,3);
    }
}

void drawCaptureSelection(HDC dc,Box b,bool handles,int size,bool) {
    if (!b.valid()) return;
    // Dual-layer Leica optical frame: dark outer halo + crisp optical white line (visible on any color/brightness)
    const int stroke=size>=12 ? 2 : 2;
    outline(dc,b.pad(1),hudSelectionShadow,1);
    outline(dc,b,hudSelection,stroke);
    if (!handles) return;
    const int left=b.x,right=b.right()-1,top=b.y,bottom=b.bottom()-1;
    const int midX=b.x+b.w/2,midY=b.y+b.h/2;
    const Pt anchors[]={{left,top},{midX,top},{right,top},{right,midY},
        {right,bottom},{midX,bottom},{left,bottom},{left,midY}};
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    const float d=static_cast<float>(std::clamp(size,8,16));
    const float r=d*0.5f;
    const float ringW=std::max(1.6f,d*0.21f);
    SolidBrush shadow(Color(125,0,0,0));
    SolidBrush core(uiColor(hudSurface));
    Pen ring(uiColor(hudSelection),ringW);
    for (Pt p:anchors) {
        const float x=static_cast<float>(p.x)-r;
        const float y=static_cast<float>(p.y)-r;
        g.FillEllipse(&shadow,x,y+1.f,d,d);
        g.FillEllipse(&core,x,y,d,d);
        g.DrawEllipse(&ring,x+ringW*0.5f,y+ringW*0.5f,d-ringW,d-ringW);
    }
}
}
