#pragma once

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace qf {
namespace fs = std::filesystem;

struct Pt {
    int x{}, y{};
    Pt operator+(Pt p) const { return {x + p.x, y + p.y}; }
    Pt operator-(Pt p) const { return {x - p.x, y - p.y}; }
};

struct Box {
    int x{}, y{}, w{}, h{};
    int right() const { return x + w; }
    int bottom() const { return y + h; }
    bool valid() const { return w > 0 && h > 0; }
    bool has(Pt p) const { return p.x >= x && p.x < right() && p.y >= y && p.y < bottom(); }
    RECT win() const { return {x, y, right(), bottom()}; }
    Box moved(Pt d) const { return {x + d.x, y + d.y, w, h}; }
    Box pad(int d) const { return {x - d, y - d, w + 2*d, h + 2*d}; }
};

Box rect(RECT r);
Box between(Pt a, Pt b);
Box clip(Box a, Box b);
Box together(Box a, Box b);
Box desktop();
Box monitorAt(Pt p, bool workArea = false);
Box windowBox(HWND hwnd, bool frame = false);
Pt cursor();
Pt center(Box box);
bool down(int key);
bool systemLightTheme();
bool systemLightTaskbar();
UINT dpiAt(Pt screenPoint);
int dpiScale(UINT dpi, int pixels);
int dpiScale(HWND window, int pixels);
std::wstring lower(std::wstring s);
std::wstring trim(std::wstring_view s);
std::wstring readText(const fs::path& path);
bool writeText(const fs::path& path, std::wstring_view text);
std::string utf8(std::wstring_view value);
std::wstring fromUtf8(std::string_view value);
std::wstring stamp();
std::wstring uniqueName();
std::wstring quote(std::wstring_view value);
std::vector<std::wstring> arguments(std::wstring_view command);
std::optional<int> integer(std::wstring_view value, int min, int max);
std::optional<double> number(std::wstring_view value, double min, double max);
void openFolder(const fs::path& path);

using Pixel = uint32_t; // 0xAARRGGBB, straight alpha
constexpr Pixel solid(unsigned r, unsigned g, unsigned b) {
    return 0xff000000u | (r << 16) | (g << 8) | b;
}
std::optional<Pixel> parseColor(std::wstring_view text);
std::wstring colorText(Pixel value, bool rgb, bool withAlpha=false);

class Image {
public:
    Image(int width, int height);
    ~Image();
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    int width() const { return size_.w; }
    int height() const { return size_.h; }
    Box bounds() const { return size_; }
    HDC dc() const { return dc_; }
    Pixel* pixels() const { return bits_; }
    size_t count() const { return static_cast<size_t>(width()) * height(); }
    Pixel at(int x, int y) const { return bits_[static_cast<size_t>(y) * width() + x]; }
    void fill(Pixel color);
    void opaque();
    void copy(const Image& other, Box region, Pt at = {});
    std::unique_ptr<Image> crop(Box region) const;
    std::unique_ptr<Gdiplus::Bitmap> bitmap() const;
    std::unique_ptr<Image> scaled(int width, int height, bool smooth) const;

private:
    Box size_;
    HDC dc_{};
    HBITMAP dib_{};
    HGDIOBJ old_{};
    Pixel* bits_{};
};

using Picture = std::shared_ptr<Image>;

struct CursorSample {
    CursorSample();
    ~CursorSample();
    CursorSample(const CursorSample&) = delete;
    CursorSample& operator=(const CursorSample&) = delete;
    void draw(Image& image, Box screenBox) const;
    Pt at{};
    Pt hotspot{};
    Pt size{};
    HICON icon{};
};

bool grabInto(Image& image, Box screenBox, bool includeCursor = false);
Picture grab(Box screenBox, bool includeCursor = false);
Picture decode(const fs::path& file);
Picture decode(std::span<const std::byte> data);
bool saveImage(const Image& image, const fs::path& file, int quality = 92);
std::vector<std::byte> encodePng(const Image& image);
inline constexpr int minTextCardFontSize=12, defaultTextCardFontSize=16, maxTextCardFontSize=32;
struct TextCardStyle {
    int fontSize=defaultTextCardFontSize;
    UINT dpi=96;
    bool light=true;
    int maxWidth=4096, maxHeight=4096;
};
Picture textCard(std::wstring_view text, std::optional<Pixel> color = {}, TextCardStyle style = {});
Picture decorate(const Picture& image, int radius, bool border, bool shadow);
bool printImage(HWND owner, const Image& image);

struct Clip {
    Picture image;
    std::vector<fs::path> files;
    std::wstring text;
    std::wstring imageUrl;
    DWORD sequence{};
};

Clip readClipboard(HWND owner);
bool copyText(HWND owner, std::wstring_view value);
bool copyImage(HWND owner, const Image& image, const fs::path& asFile = {});
bool copyFile(HWND owner, const fs::path& file);
std::wstring stripHtml(std::wstring_view html);
std::wstring htmlImageUrl(std::wstring_view html);

class Worker {
public:
    Worker();
    ~Worker();
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    void post(std::function<void()> job);
    void finish();

private:
    void run();
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_;
    bool closing_{};
    std::thread thread_;
};

void fillRect(HDC dc, Box box, COLORREF color);
void outline(HDC dc, Box box, COLORREF color, int width = 1);
void text(HDC dc, Box box, std::wstring_view s, COLORREF color, UINT flags);
HFONT uiFont(int size, int weight = FW_NORMAL, UINT dpi = 96, bool grayscale = false, const wchar_t* face = nullptr);
std::optional<Pixel> chooseColor(HWND owner, Pixel color);
std::optional<fs::path> saveDialog(HWND owner, std::wstring_view suggestion, bool animated=false);
std::optional<fs::path> openDialog(HWND owner);

inline constexpr COLORREF ink = RGB(22, 28, 50);
inline constexpr COLORREF panel = RGB(34, 45, 92);
inline constexpr COLORREF blue = RGB(62, 91, 224);
inline constexpr COLORREF lemon = RGB(235, 251, 139);
inline constexpr COLORREF white = RGB(248, 249, 255);
}
