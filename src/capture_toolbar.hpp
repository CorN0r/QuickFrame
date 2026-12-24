#pragma once

#include "core.hpp"

namespace qf {
enum class CaptureIcon {
    Rectangle, Pen, Mosaic, Text, Erase, Undo, Redo, Pin, Save, Copy, Apply,
    RecordGif, RecordTime, StopSave, StopCopy, More, Close,
    Ellipse, RoundBox, Arrow, Line, Polyline, Marker, Blur, Swatch, ColorWheel, Label, Slider, Number, Ocr, Select
};
enum class TextGrip { TopLeft, TopRight, BottomLeft, BottomRight, Rotate, Move, None };

struct CaptureSlider { int min,max,value; };

struct CaptureButton {
    int command;
    CaptureIcon icon;
    std::wstring_view hint;
    int width=29;
    bool newGroup=false;
    std::wstring_view label={};
    bool checked=false;
    Pixel swatch{};
    CaptureSlider slider{};
    bool primary=false;
};

struct CaptureToolbar {
    struct Control {
        CaptureButton button;
        Box bounds;
        int dividerX;
    };
    Box bounds;
    std::vector<Control> controls;
    const Control* hit(Pt point) const;
};

struct CaptureToolbarState {
    bool light;
    int currentTool;
    int hovered;
    bool canUndo;
    bool canRedo=false;
    bool pulseOn=true;
};

inline constexpr COLORREF hudSurface=RGB(22,25,33);
inline constexpr COLORREF hudBorder=RGB(58,64,78);
inline constexpr COLORREF hudDivider=RGB(50,56,69);
inline constexpr COLORREF hudInk=RGB(222,228,239);
inline constexpr COLORREF hudHover=RGB(40,45,58);
inline constexpr COLORREF hudDisabled=RGB(86,94,110);
inline constexpr COLORREF hudAccent=RGB(242,179,76);
inline constexpr COLORREF hudAccentBg=RGB(58,45,25);
inline constexpr COLORREF hudSelection=RGB(248,250,253);
inline constexpr COLORREF hudSelectionShadow=RGB(14,17,23);

constexpr int capturePanelRadius(int height) { return std::max(1,height*22/100); }
inline constexpr int captureToolbarHeight=34,captureToolbarGap=6;
inline constexpr int captureOptionsHeight=30,captureOptionsGap=4;
inline constexpr int captureSizeBadgeHeight=23;
CaptureToolbar placeCaptureToolbar(Box selection, Box monitor, UINT dpi, std::span<const CaptureButton> buttons,
    bool reserveOptions=false);
CaptureToolbar placeToolOptions(Box primary,Box monitor,UINT dpi,std::span<const CaptureButton> buttons);
Box captureSliderTrack(Box control);
Box placeSizeBadge(Box selection, Box monitor, int width, int height, int gap);
void drawCaptureToolbar(HDC dc, const CaptureToolbar& toolbar, const CaptureToolbarState& state, HFONT font);
void drawCaptureBadge(HDC dc,Box bounds,std::wstring_view label,HFONT font,bool light);
void drawCaptureHint(HDC dc,Box bounds,int anchor,bool above,std::wstring_view label,HFONT font);
void drawCaptureSelection(HDC dc,Box selection,bool handles,int handleSize,bool light);
void drawTextGrip(HDC dc,Box bounds,TextGrip grip,bool light,bool highlighted,float angle=0.f);
void drawCaptureGlyph(HDC dc,Box bounds,CaptureIcon icon,COLORREF color);
}
