#pragma once
#include "app.hpp"
#include "capture_toolbar.hpp"

namespace qf {
class Capture {
public:
    Capture(App& app, Request request);
    ~Capture();
    bool show();
    HWND window() const { return window_; }
    const Request& request() const { return request_; }
    void accessible(HoverHierarchy hierarchy, unsigned sequence);
    static LRESULT CALLBACK windowProc(HWND,UINT,WPARAM,LPARAM);

private:
    enum class Drag { None, Region, Move, Edges, Draw, MoveMark, ResizeMark, RotateMark, Duplicate, EraseArea, Text };
    struct Target { HWND hwnd; Box area; };
    struct InlineText {
        HWND window;
        HFONT font;
        Mark mark;
        int index;
        Pt position;
        Box field{}, textArea{};
        std::wstring value;
        bool composing{};
        HBRUSH backdrop{};
        Pt translation{};
    };
    static BOOL CALLBACK addWindow(HWND,LPARAM);
    LRESULT message(UINT,WPARAM,LPARAM);
    void paint(HDC dc, Box changed);
    void paintSelection(HDC dc,Box active,Box shown);
    void paintMagnifier(HDC dc);
    void layoutChrome();
    void layoutToolOptions(Box monitor,UINT dpi);
    const CaptureToolbar::Control* chromeButton(Pt point) const;
    Tool optionTool() const;
    const Style& optionStyle() const;
    void applyStyle(Style style);
    bool styleAction(int command);
    void resizeTool(int value);
    void slideTool(Pt point);
    void hoverToolbar();
    void hideToolHint();
    void showToolHint();
    int labelWidth(std::wstring_view label,UINT dpi=0,HFONT measureFont=nullptr) const;
    UINT monitorDpi(Pt localPoint) const;
    HFONT fontFor(UINT dpi);
    bool effectiveBorder() const;
    bool effectiveShadow() const;
    int selectionEdges(Pt p) const;
    int markToDrag(Pt p) const;
    void move(Pt p);
    void press(Pt p);
    void release(Pt p);
    void setSelection(Box area, bool finished, bool keepSize=false);
    void editMark(Pt point);
    void beginText(Mark mark, int index=-1);
    void layoutText(bool updateBackdrop=false);
    void paintTextFrame(HDC dc) const;
    void paintTextOutline(HDC dc,Box box,float angle) const;
    Mark textPreview() const;
    bool textMouse(UINT message,Pt point);
    bool overText(Pt point) const;
    bool setTextAngle(float angle);
    std::array<Box,5> textGrips() const;
    TextGrip textGripAt(Pt point) const;
    bool onTextBorder(Pt point,Box box,float angle) const;
    Box textFrame() const;
    Box textEditorSpace() const;
    int textGripSize() const;
    bool positionTextEditor();
    void placeTextField(Box field,int pad,bool refresh=false);
    void dragText(Pt point);
    void updateTextBackdrop();
    void refreshTextStyle();
    bool finishText(bool accept);
    LRESULT textColors(HDC dc) const;
    static LRESULT CALLBACK textProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    void selectTool(Tool next);
    void markChanged(Box original);
    void invalidate(Box rect);
    void redraw();
    void act(int command);
    void key(WPARAM key);
    void wheel(int steps);
    void pick();
    void send(Send kind);
    void menu(Pt point);
    void resetMark();
    void updateHover();
    void setHover(Box area);
    void setHoverHierarchy(std::vector<Box> boxes,int preferred=-1);
    bool needsElement() const;
    void scheduleElement();
    void askElement();
    void replay(int direction);
    bool refresh();
    Box adjust(Pt p) const;
    Box selectedArea() const;
    Box markRect(const Mark& mark) const;
    Box magnifier() const;
    bool inToolbar(Pt p) const;

    App& app_;
    Request request_;
    HWND window_{};
    Box desktop_{},selection_{},hover_{},before_{},magPrevious_{},sizeBadge_{},toolHint_{};
    Box eraseArea_{};
    Pt point_{},anchor_{};
    Picture frame_,dim_,buffer_;
    std::unique_ptr<CursorSample> mouse_;
    HFONT font_{},badgeFont_{};
    UINT fontDpi_{};
    CaptureToolbar toolbar_;
    CaptureToolbar toolOptions_;
    std::wstring sizeLabel_;
    std::vector<Target> targets_;
    std::vector<Box> nativeHierarchy_, hierarchy_;
    HWND hoverWindow_{}, hoverChild_{};
    std::optional<Pt> probedPoint_;
    Canvas canvas_;
    std::array<Style,static_cast<size_t>(Tool::Count)> styles_{};
    std::optional<Mark> preview_, stamp_, polyline_;
    std::optional<InlineText> textEdit_;
    Tool tool_=Tool::Select;
    Tool shape_=Tool::Rectangle,path_=Tool::Arrow,effect_=Tool::Pixelate;
    Drag drag_=Drag::None;
    TextGrip activeTextGrip_=TextGrip::None;
    int selectedMark_=-1, resizeEdges_=0, hoveredButton_=-1, historyIndex_=-1, distance_=0;
    int hierarchyIndex_=-1;
    std::optional<Box> wheelArea_;
    int textSizeBeforeDrag_{};
    float textAngleBeforeDrag_{};
    unsigned requestSerial_{};
    bool selectionFinished_{}, showToolbar_=true, elements_=true, modals_{}, rgb_{}, alt_{}, done_{}, alphaBoard_{};
    bool useDip_{}, light_{}, draggingSlider_{}, hoverTimerArmed_{};
    std::optional<History> replay_;
};
}
