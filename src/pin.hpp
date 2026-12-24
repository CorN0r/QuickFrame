#pragma once
#include "app.hpp"

namespace qf {
class Pin {
public:
    explicit Pin(App& app);
    ~Pin();
    bool show(bool fitToMonitor=false);
    void present();
    void appearanceChanged() { display_.reset(); present(); }
    void reset();
    void replace(Picture value, std::wstring source={}, std::optional<Pixel> swatch={});
    void clickThrough(bool enabled);
    void transform(int command);
    void applyCrop(Picture value, bool thumbnailOnly);
    HWND window() const { return hwnd_; }
    Box geometry() const;
    Picture picture();
    void visibility(bool visible);
    void position(Pt point);
    bool isSelected() const { return selected_; }
    void setSelected(bool selected);
    static LRESULT CALLBACK windowProc(HWND,UINT,WPARAM,LPARAM);

    Picture image, thumbnailImage;
    Canvas annotations;
    std::wstring id, group, original;
    std::optional<Pixel> color;
    Pt location{};
    double zoom=1;
    int opacity=255, background=0;
    bool topmost=true, transparent{}, thumb{}, gray{}, negative{}, closed{}, destroyed{}, dirty=true;

private:
    LRESULT message(UINT,WPARAM,LPARAM);
    void menu(Pt point);
    void key(WPARAM key);
    void scale(double amount, std::optional<Pt> around={});
    void changeOpacity(int delta);
    void edit(Send action);
    void showPixel();
    void setZoom();
    void toggleThumb();
    void editColor();
    void replaceText(std::wstring text);
    void drag(Pt to);
    void blend();
    void setActive(bool active);
    void paintEdge();
    bool isTextPin() const { return !original.empty() && !color; }
    BLENDFUNCTION alphaBlend() const;

    App& app_;
    HWND hwnd_{};
    Picture display_;
    std::unique_ptr<Image> surface_;
    Pt pointer_{};
    int edgePadding_{}, resizeMode_{};
    bool moving_{}, pixelTip_{}, drops_{}, active_{}, selected_{};
};
}
