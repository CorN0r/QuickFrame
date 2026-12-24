#include "annotation.hpp"
#include <climits>
#include <cmath>

using namespace Gdiplus;

namespace qf {
std::wstring_view toolName(Tool tool) {
    constexpr std::wstring_view names[]={L"选择与移动标注",L"矩形",L"椭圆",L"直线",L"箭头",L"画笔",L"高亮",
        L"马赛克",L"模糊",L"文字",L"自动编号（依次点击）",L"圆角框",L"放大",L"橡皮",L"折线"};
    return names[static_cast<size_t>(tool)];
}
Pt rotatePoint(Pt point,Pt pivot,float degrees) {
    if (degrees==0) return point;
    float radians=degrees*0.0174532925f;
    float cs=std::cos(radians),sn=std::sin(radians);
    auto delta=point-pivot;
    return pivot+Pt{static_cast<int>(std::lround(delta.x*cs-delta.y*sn)),
        static_cast<int>(std::lround(delta.x*sn+delta.y*cs))};
}
Box Mark::bounds() const {
    if (points.empty()) return {};
    int x0=points[0].x,y0=points[0].y,x1=x0,y1=y0;
    for (auto p:points) {
        x0=std::min(x0,p.x); y0=std::min(y0,p.y);
        x1=std::max(x1,p.x); y1=std::max(y1,p.y);
    }
    if (tool==Tool::Text && points.size()==1) {
        int textSize=style.textSize();
        x1=x0+std::min(600,24+static_cast<int>(label.size())*textSize);
        y1=y0+textSize*(2+static_cast<int>(std::count(label.begin(),label.end(),L'\n')));
    } else if (tool==Tool::Number) {
        int radius=std::max(11,style.width*3);
        int halfWidth=radius+std::max(0,static_cast<int>(label.size())-2)*radius/3;
        return {x0-halfWidth,y0-radius,halfWidth*2,radius*2};
    }
    return {x0,y0,std::max(x1-x0,1),std::max(y1-y0,1)};
}
Box Mark::paintBounds() const {
    auto area=bounds();
    if (!area.valid()) return {};
    int margin=style.width/2+3;
    if (tool==Tool::Arrow) margin=style.width*5+3;
    else if (tool==Tool::Marker) margin=style.width*2+3;
    else if (tool==Tool::Text || tool==Tool::Number) margin=2;
    auto padded=area.pad(margin);
    if (angle==0) return padded;
    auto pivot=center(area);
    const Pt corners[]={{padded.x,padded.y},{padded.right(),padded.y},
        {padded.right(),padded.bottom()},{padded.x,padded.bottom()}};
    Box rotated{};
    for (auto point:corners) {
        auto p=rotatePoint(point,pivot,angle);
        rotated=together(rotated,{p.x,p.y,1,1});
    }
    return rotated.pad(1);
}
void Mark::move(Pt delta) { for (auto& p:points) p=p+delta; }
void Mark::resize(Pt delta) {
    Box b=bounds();
    double sx=static_cast<double>(std::max(1,b.w+delta.x))/b.w;
    double sy=static_cast<double>(std::max(1,b.h+delta.y))/b.h;
    if (tool==Tool::Text && style.fontSize>0) {
        style.fontSize=std::clamp(static_cast<int>(std::lround(style.fontSize*sy)),10,192);
    } else if (tool==Tool::Number || tool==Tool::Text) {
        style.width=std::clamp(static_cast<int>(std::lround(style.width*sy)),1,48);
    }
    for (auto& p:points) {
        p={b.x+static_cast<int>(std::lround((p.x-b.x)*sx)),b.y+static_cast<int>(std::lround((p.y-b.y)*sy))};
    }
}
static float segmentDistance(Pt p,Pt a,Pt b) {
    const auto d=b-a, v=p-a;
    const float length=static_cast<float>(d.x*d.x+d.y*d.y);
    const float t=length>0 ? std::clamp((v.x*d.x+v.y*d.y)/length,0.0f,1.0f) : 0;
    return std::hypot(v.x-t*d.x,v.y-t*d.y);
}
int Canvas::hit(Pt p) const {
    for (size_t i=marks_.size();i>0;--i) {
        const Mark& m=marks_[i-1];
        Box area=m.bounds();
        Pt point=rotatePoint(p,center(area),-m.angle);
        int pad=std::max(7,m.style.width);
        if (!area.pad(pad).has(point)) continue;
        if (m.tool==Tool::Line || m.tool==Tool::Arrow || m.tool==Tool::Pen || m.tool==Tool::Polyline) {
            for (size_t j=1;j<m.points.size();++j) {
                if (segmentDistance(point,m.points[j-1],m.points[j])<=pad) return static_cast<int>(i-1);
            }
            continue;
        }
        return static_cast<int>(i-1);
    }
    return -1;
}
void Canvas::apply(const Edit& edit, bool forward) {
    const auto& before=forward ? edit.before : edit.after;
    const auto& after=forward ? edit.after : edit.before;
    auto at=marks_.begin()+edit.index;
    if (before && after) *at=*after;
    else if (before) marks_.erase(at);
    else if (after) marks_.insert(at,*after);
}
void Canvas::remember(Edit edit) {
    std::vector<Edit> edits;
    edits.push_back(std::move(edit));
    remember(std::move(edits));
}
void Canvas::remember(std::vector<Edit> edits) {
    if (edits.empty()) return;
    for (const auto& edit:edits) apply(edit,true);
    undo_.push_back(std::move(edits));
    if (undo_.size()>96) undo_.erase(undo_.begin());
    redo_.clear();
}
void Canvas::add(Mark mark) { remember({static_cast<int>(marks_.size()),{},std::move(mark)}); }
void Canvas::change(int index, Mark mark) {
    if (index>=0 && index<static_cast<int>(marks_.size())) remember({index,marks_[index],std::move(mark)});
}
void Canvas::erase(int index) {
    if (index>=0 && index<static_cast<int>(marks_.size())) remember({index,marks_[index],{}});
}
void Canvas::erase(std::span<const int> descendingIndices) {
    std::vector<Edit> edits;
    edits.reserve(descendingIndices.size());
    for (int index:descendingIndices) edits.push_back({index,marks_[index],{}});
    remember(std::move(edits));
}
void Canvas::clear() { marks_.clear(); undo_.clear(); redo_.clear(); }
void Canvas::clearUndoable() {
    if (marks_.empty()) return;
    std::vector<Edit> edits;
    edits.reserve(marks_.size());
    for (int i=static_cast<int>(marks_.size())-1;i>=0;--i) edits.push_back({i,marks_[i],{}});
    remember(std::move(edits));
}
void Canvas::undo() {
    if (undo_.empty()) return;
    for (auto edit=undo_.back().rbegin();edit!=undo_.back().rend();++edit) apply(*edit,false);
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
}
void Canvas::redo() {
    if (redo_.empty()) return;
    for (const auto& edit:redo_.back()) apply(edit,true);
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
}
int Canvas::nextNumber() const {
    int next=1;
    for (const auto& mark:marks_) {
        if (mark.tool==Tool::Number) next=std::max(next,1+integer(mark.label,1,INT_MAX-1).value_or(0));
    }
    return next;
}

static RectF rectangle(Box b) {
    return {static_cast<float>(b.x),static_cast<float>(b.y),static_cast<float>(b.w),static_cast<float>(b.h)};
}
static void rounded(GraphicsPath& shape, Box area, int size) {
    auto b=rectangle(area);
    float d=static_cast<float>(std::max(1,std::min({size*2,area.w,area.h})));
    shape.AddArc(b.X,b.Y,d,d,180,90);
    shape.AddArc(b.GetRight()-d,b.Y,d,d,270,90);
    shape.AddArc(b.GetRight()-d,b.GetBottom()-d,d,d,0,90);
    shape.AddArc(b.X,b.GetBottom()-d,d,d,90,90);
    shape.CloseFigure();
}
static void imageEffect(Graphics& g, const Mark& m, const Image& source, Box area, Box part) {
    Box b=m.bounds();
    if (m.tool==Tool::Magnify) {
        int w=std::max(1,b.w/2),h=std::max(1,b.h/2);
        int x=area.x+b.x+(b.w-w)/2,y=area.y+b.y+(b.h-h)/2;
        auto bitmap=source.bitmap();
        g.SetInterpolationMode(InterpolationModeNearestNeighbor);
        g.DrawImage(bitmap.get(),rectangle(b),static_cast<float>(x),static_cast<float>(y),
            static_cast<float>(w),static_cast<float>(h),UnitPixel);
        Pen border(Color(m.style.color),static_cast<float>(m.style.width));
        g.DrawRectangle(&border,rectangle(b));
        return;
    }
    int block=m.style.effectSize();
    int step=m.tool==Tool::Blur ? std::max(2,block/4) : block;
    Box visible=m.angle==0 ? clip(b,part) : b;
    if (!visible.valid()) return;
    if (m.style.round) {
        GraphicsPath mask;
        mask.AddEllipse(rectangle(b));
        g.SetClip(&mask,CombineModeIntersect);
    } else g.SetClip(rectangle(b),CombineModeIntersect);
    // 2D Summed-Area Table (Integral Image) over the clipped mark region: O(1) per tile average!
    const Box srcClip=clip(b.moved({area.x,area.y}),source.bounds());
    if (!srcClip.valid()) return;
    const int sw=srcClip.w,sh=srcClip.h,stride=sw+1;
    std::vector<uint64_t> sumA(static_cast<size_t>(stride)*(sh+1),0);
    std::vector<uint64_t> sumR(sumA.size(),0),sumG(sumA.size(),0),sumB(sumA.size(),0);
    for (int y=0;y<sh;++y) {
        uint64_t ra=0,rr=0,rg=0,rb=0;
        const size_t row=static_cast<size_t>(y+1)*stride;
        const size_t prev=static_cast<size_t>(y)*stride;
        for (int x=0;x<sw;++x) {
            Pixel c=source.at(srcClip.x+x,srcClip.y+y);
            ra+=c>>24; rr+=(c>>16)&255; rg+=(c>>8)&255; rb+=c&255;
            sumA[row+x+1]=sumA[prev+x+1]+ra;
            sumR[row+x+1]=sumR[prev+x+1]+rr;
            sumG[row+x+1]=sumG[prev+x+1]+rg;
            sumB[row+x+1]=sumB[prev+x+1]+rb;
        }
    }
    auto avgFast=[&](Box query) -> Pixel {
        auto q=clip(query,srcClip);
        if (!q.valid()) return 0;
        const int x0=q.x-srcClip.x,y0=q.y-srcClip.y,x1=x0+q.w,y1=y0+q.h;
        const uint64_t n=static_cast<uint64_t>(q.w)*q.h;
        auto boxSum=[&](const std::vector<uint64_t>& s) {
            return s[static_cast<size_t>(y1)*stride+x1]-s[static_cast<size_t>(y0)*stride+x1]-
                s[static_cast<size_t>(y1)*stride+x0]+s[static_cast<size_t>(y0)*stride+x0];
        };
        return (static_cast<Pixel>(boxSum(sumA)/n)<<24)|(static_cast<Pixel>(boxSum(sumR)/n)<<16)|
            (static_cast<Pixel>(boxSum(sumG)/n)<<8)|static_cast<Pixel>(boxSum(sumB)/n);
    };
    int y0=b.y+((visible.y-b.y)/step)*step,x0=b.x+((visible.x-b.x)/step)*step;
    const int radius=m.tool==Tool::Blur ? std::max(3,block/2) : 0;
    for (int y=y0;y<visible.bottom();y+=step) for (int x=x0;x<visible.right();x+=step) {
        auto sample=Box{x-radius,y-radius,step+2*radius,step+2*radius};
        auto color=avgFast(clip(sample,b).moved({area.x,area.y}));
        SolidBrush brush{Color(color)};
        g.FillRectangle(&brush,x,y,step,step);
    }
}
static void drawMark(Graphics& g, const Mark& mark, const Image& source, Box area, Box part) {
    if (mark.points.empty()) return;
    const auto& s=mark.style;
    auto state=g.Save();
    Box bounds=mark.bounds();
    if (mark.angle!=0) {
        auto mid=center(bounds);
        g.TranslateTransform(static_cast<float>(mid.x),static_cast<float>(mid.y));
        g.RotateTransform(mark.angle);
        g.TranslateTransform(static_cast<float>(-mid.x),static_cast<float>(-mid.y));
    }
    Pen pen(Color(s.color),static_cast<float>(s.width));
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    if (s.dash) pen.SetDashStyle(DashStyleDash);
    SolidBrush brush{Color(s.color)};
    RectF b=rectangle(bounds);
    Pt a=mark.points.front(),z=mark.points.back();
    switch (mark.tool) {
    case Tool::Rectangle:
        if (s.fill) g.FillRectangle(&brush,b);
        else g.DrawRectangle(&pen,b);
        break;
    case Tool::RoundBox: {
        GraphicsPath shape;
        rounded(shape,bounds,std::max(6,s.width*2));
        if (s.fill) g.FillPath(&brush,&shape);
        else g.DrawPath(&pen,&shape);
        break;
    }
    case Tool::Ellipse:
        if (s.fill) g.FillEllipse(&brush,b);
        else g.DrawEllipse(&pen,b);
        break;
    case Tool::Arrow: {
        AdjustableArrowCap arrow(3.6f,4.6f,!s.fill);
        pen.SetCustomEndCap(&arrow);
        if (s.both) pen.SetCustomStartCap(&arrow);
        g.DrawLine(&pen,a.x,a.y,z.x,z.y);
        break;
    }
    case Tool::Line:
        g.DrawLine(&pen,a.x,a.y,z.x,z.y);
        break;
    case Tool::Marker:
        if (s.fill) {
            SolidBrush tint{Color((s.color&0xffffffu)|0x53000000u)};
            if (s.round) g.FillEllipse(&tint,b);
            else g.FillRectangle(&tint,b);
            break;
        }
        pen.SetColor(Color((s.color&0xffffffu)|(std::min(s.color>>24,93u)<<24)));
        pen.SetWidth(static_cast<float>(s.width*4));
        [[fallthrough]];
    case Tool::Pen:
    case Tool::Polyline: {
        if (mark.points.size()==1) {
            SolidBrush dot(pen.GetWidth()>s.width ? Color((s.color&0xffffffu)|0x53000000u) : Color(s.color));
            float radius=pen.GetWidth()/2;
            g.FillEllipse(&dot,a.x-radius,a.y-radius,2*radius,2*radius);
            break;
        }
        std::vector<Point> points;
        points.reserve(mark.points.size());
        for (auto p:mark.points) points.emplace_back(p.x,p.y);
        g.DrawLines(&pen,points.data(),static_cast<int>(points.size()));
        break;
    }
    case Tool::Pixelate:
    case Tool::Blur:
    case Tool::Magnify:
        imageEffect(g,mark,source,area,part);
        break;
    case Tool::Text: {
        g.SetClip(b,CombineModeIntersect);
        int size=s.textSize();
        StringFormat formatting;
        formatting.SetTrimming(StringTrimmingEllipsisWord);
        const int weight=(s.bold ? FontStyleBold : 0)|(s.italic ? FontStyleItalic : 0);
        Font font(s.fontFace.c_str(),static_cast<float>(size),weight,UnitPixel);
        if (s.textBackground) {
            SolidBrush backdrop{Color(218,18,24,42)};
            g.FillRectangle(&backdrop,b);
        }
        if (s.textOutline) {
            FontFamily family;
            font.GetFamily(&family);
            GraphicsPath letters;
            letters.AddString(mark.label.c_str(),-1,&family,font.GetStyle(),static_cast<float>(size),b,&formatting);
            Pen edge(Color(230,0,0,0),2);
            edge.SetLineJoin(LineJoinRound);
            g.DrawPath(&edge,&letters);
            g.FillPath(&brush,&letters);
        } else g.DrawString(mark.label.c_str(),-1,&font,b,&formatting,&brush);
        break;
    }
    case Tool::Number: {
        g.FillEllipse(&brush,b);
        const unsigned luma=((s.color>>16)&255)*54+((s.color>>8)&255)*183+(s.color&255)*19;
        SolidBrush label(luma>=163*256 ? Color(255,22,49,51) : Color(255,255,255,255));
        Font font(L"Segoe UI",b.Height*0.54f,FontStyleBold,UnitPixel);
        StringFormat format;
        format.SetAlignment(StringAlignmentCenter);
        format.SetLineAlignment(StringAlignmentCenter);
        g.DrawString(mark.label.c_str(),-1,&font,b,&format,&label);
        break;
    }
    default:
        break;
    }
    g.Restore(state);
}
Picture Canvas::render(const Image& screen, Box area, Box part, const Mark* preview, int replacing) const {
    part=clip(part,{0,0,area.w,area.h});
    if (!part.valid()) return {};
    Box source=part.moved({area.x,area.y});
    auto result=screen.crop(source);
    if (!result) return {};
    if (marks_.empty() && !preview) return result;
    auto dest=result->bitmap();
    Graphics g(dest.get());
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.TranslateTransform(static_cast<float>(-part.x),static_cast<float>(-part.y));
    for (size_t i=0;i<marks_.size();++i) {
        const auto& mark=marks_[i];
        if (static_cast<int>(i)==replacing) continue;
        if (!clip(mark.paintBounds(),part).valid()) continue;
        drawMark(g,mark,screen,area,part);
    }
    if (preview) drawMark(g,*preview,screen,area,part);
    return result;
}
}
