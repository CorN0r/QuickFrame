#pragma once
#include "core.hpp"

namespace qf {
enum class Tool { Select, Rectangle, Ellipse, Line, Arrow, Pen, Marker, Pixelate,
    Blur, Text, Number, RoundBox, Magnify, Erase, Polyline, Count };

std::wstring_view toolName(Tool tool);
Pt rotatePoint(Pt point,Pt pivot,float degrees);
inline constexpr int minEffectSize=6,maxEffectSize=96,defaultMosaicSize=16;
inline constexpr int defaultNumberWidth=7;

struct Style {
    Pixel color=solid(241,76,92);
    int width=4;
    bool fill{}, dash{}, round{}, both{}, textBackground{}, textOutline{};
    int fontSize{};
    bool bold{},italic{};
    std::wstring fontFace=L"Microsoft YaHei UI";
    int textSize() const { return fontSize>0 ? fontSize : std::max(width*4,14); }
    int effectSize() const { return std::clamp(width*2,minEffectSize,maxEffectSize); }
    bool operator==(const Style&) const = default;
};

struct Mark {
    Tool tool=Tool::Rectangle;
    Style style;
    std::vector<Pt> points;
    std::wstring label;
    float angle{};
    Box bounds() const;
    Box paintBounds() const;
    void move(Pt delta);
    void resize(Pt delta);
};

class Canvas {
public:
    const std::vector<Mark>& marks() const { return marks_; }
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    int hit(Pt p) const;
    void add(Mark mark);
    void change(int index, Mark mark);
    void erase(int index);
    void erase(std::span<const int> descendingIndices);
    void clear();
    void clearUndoable();
    void undo();
    void redo();
    int nextNumber() const;
    Picture render(const Image& screen, Box area, Box part, const Mark* preview=nullptr, int replacing=-1) const;

private:
    struct Edit { int index; std::optional<Mark> before,after; };
    std::vector<Mark> marks_;
    std::vector<std::vector<Edit>> undo_,redo_;
    void apply(const Edit& edit, bool forward);
    void remember(Edit edit);
    void remember(std::vector<Edit> edits);
};
}
