#include "core.hpp"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windowsx.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <type_traits>

using Microsoft::WRL::ComPtr;
using namespace Gdiplus;

namespace qf {
Box rect(RECT r) { return {r.left, r.top, r.right-r.left, r.bottom-r.top}; }
Box between(Pt a, Pt b) {
    return {std::min(a.x,b.x), std::min(a.y,b.y), std::abs(a.x-b.x), std::abs(a.y-b.y)};
}
Box clip(Box a, Box b) {
    int x = std::max(a.x,b.x), y = std::max(a.y,b.y);
    return {x, y, std::max(0,std::min(a.right(),b.right())-x),
        std::max(0,std::min(a.bottom(),b.bottom())-y)};
}
Box together(Box a, Box b) {
    if (!a.valid()) return b;
    if (!b.valid()) return a;
    int x = std::min(a.x,b.x), y = std::min(a.y,b.y);
    return {x,y,std::max(a.right(),b.right())-x,std::max(a.bottom(),b.bottom())-y};
}
Box desktop() {
    return {GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_YVIRTUALSCREEN),
        GetSystemMetrics(SM_CXVIRTUALSCREEN),GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}
Box monitorAt(Pt p, bool workArea) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromPoint({p.x,p.y},MONITOR_DEFAULTTONEAREST),&info)) return desktop();
    return rect(workArea ? info.rcWork : info.rcMonitor);
}
Box windowBox(HWND hwnd, bool frame) {
    RECT area{};
    if (!hwnd || IsIconic(hwnd)) return {};
    if (!frame && SUCCEEDED(DwmGetWindowAttribute(hwnd,DWMWA_EXTENDED_FRAME_BOUNDS,&area,sizeof(area)))) return rect(area);
    return GetWindowRect(hwnd,&area) ? rect(area) : Box{};
}
Pt cursor() {
    POINT p{};
    GetCursorPos(&p);
    return {p.x,p.y};
}
Pt center(Box b) { return {b.x+b.w/2,b.y+b.h/2}; }
bool down(int key) { return (GetKeyState(key) & 0x8000) != 0; }
bool systemLightTheme() {
    DWORD value=1,bytes=sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&value,&bytes);
    return value!=0;
}
bool systemLightTaskbar() {
    DWORD value=1,bytes=sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme",RRF_RT_REG_DWORD,nullptr,&value,&bytes);
    return value!=0;
}
UINT dpiAt(Pt screenPoint) {
    using GetDpiForMonitorFn=HRESULT(WINAPI*)(HMONITOR,int,UINT*,UINT*);
    static const auto fn=[]() -> GetDpiForMonitorFn {
        if (auto shcore=LoadLibraryW(L"Shcore.dll"))
            return reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore,"GetDpiForMonitor"));
        return nullptr;
    }();
    if (fn) {
        if (auto mon=MonitorFromPoint({screenPoint.x,screenPoint.y},MONITOR_DEFAULTTONEAREST)) {
            UINT dx=96,dy=96;
            if (SUCCEEDED(fn(mon,0,&dx,&dy)) && dx) return dx;
        }
    }
    UINT sys=GetDpiForSystem();
    return sys ? sys : 96u;
}
int dpiScale(UINT dpi, int pixels) {
    return MulDiv(pixels,dpi ? dpi : 96u,96);
}
int dpiScale(HWND hwnd, int pixels) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : GetDpiForSystem();
    return MulDiv(pixels,dpi ? dpi : 96u,96);
}

std::wstring lower(std::wstring s) {
    std::transform(s.begin(),s.end(),s.begin(),[](wchar_t ch){return static_cast<wchar_t>(towlower(ch));});
    return s;
}
std::wstring trim(std::wstring_view s) {
    while (!s.empty() && iswspace(s.front())) s.remove_prefix(1);
    while (!s.empty() && iswspace(s.back())) s.remove_suffix(1);
    return std::wstring(s);
}
std::string utf8(std::wstring_view s) {
    if (s.empty()) return {};
    int count = WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);
    std::string out(count,'\0');
    if (count) WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),out.data(),count,nullptr,nullptr);
    return out;
}
std::wstring fromUtf8(std::string_view s) {
    if (s.empty()) return {};
    int count = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if (!count) return {};
    std::wstring out(count,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),out.data(),count);
    return out;
}
std::wstring readText(const fs::path& path) {
    std::error_code error;
    if (fs::file_size(path,error)>4*1024*1024 || error) return {};
    std::ifstream file(path,std::ios::binary);
    if (!file) return {};
    return fromUtf8(std::string(std::istreambuf_iterator<char>(file),{}));
}
bool writeText(const fs::path& path, std::wstring_view value) {
    std::error_code error;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(),error);
    fs::path temp = path;
    temp += L"." + uniqueName() + L".tmp";
    auto bytes = utf8(value);
    std::ofstream file(temp,std::ios::binary);
    file.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (file && MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    fs::remove(temp,error);
    return false;
}
std::wstring stamp() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t out[40]{};
    swprintf_s(out,L"%04hu%02hu%02hu-%02hu%02hu%02hu-%03hu",time.wYear,time.wMonth,
        time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds);
    return out;
}
std::wstring uniqueName() {
    static std::atomic<unsigned> sequence{};
    return stamp() + L"-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(sequence++);
}
std::wstring quote(std::wstring_view s) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : s) {
        if (ch == L'\\') { ++slashes; continue; }
        out.append(ch == L'"' ? slashes*2+1 : slashes,L'\\');
        slashes = 0;
        out += ch;
    }
    out.append(slashes*2,L'\\');
    out += L'"';
    return out;
}
std::vector<std::wstring> arguments(std::wstring_view input) {
    int count = 0;
    auto command = L"QuickFrame " + std::wstring(input);
    LPWSTR* parsed = CommandLineToArgvW(command.c_str(),&count);
    std::vector<std::wstring> result;
    if (parsed) {
        for (int i=1;i<count;++i) result.emplace_back(parsed[i]);
        LocalFree(parsed);
    }
    return result;
}
std::optional<int> integer(std::wstring_view s, int min, int max) {
    try {
        const auto value = trim(s);
        size_t end = 0;
        long n = std::stol(value,&end);
        if (end==value.size() && n>=min && n<=max) return static_cast<int>(n);
    } catch (const std::exception&) {}
    return {};
}
std::optional<double> number(std::wstring_view s, double min, double max) {
    try {
        const auto value = trim(s);
        size_t end = 0;
        double n = std::stod(value,&end);
        if (end==value.size() && n>=min && n<=max) return n;
    } catch (const std::exception&) {}
    return {};
}
void openFolder(const fs::path& path) {
    ShellExecuteW(nullptr,L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}

std::optional<Pixel> parseColor(std::wstring_view input) {
    auto s = lower(trim(input));
    if (s.empty()) return {};
    if (s.starts_with(L"#")) {
        s.erase(0,1);
        if ((s.size()!=3 && s.size()!=6 && s.size()!=8) ||
            s.find_first_not_of(L"0123456789abcdef")!=s.npos) return {};
        if (s.size()==3) {
            std::wstring longForm;
            for (auto ch : s) longForm.append(2,ch);
            s = longForm;
        }
        auto hex = static_cast<Pixel>(std::stoul(s,nullptr,16));
        if (s.size()==8) return (hex >> 8) | (hex << 24); // CSS #RRGGBBAA
        return 0xff000000u | hex;
    }
    if (s.starts_with(L"rgb(") && s.ends_with(L")")) s = s.substr(4,s.size()-5);
    bool fractional = s.find(L'.')!=s.npos;
    std::replace(s.begin(),s.end(),L',',L' ');
    std::wistringstream stream(s);
    double r=0,g=0,b=0;
    wchar_t extra{};
    if (!(stream>>r>>g>>b) || stream>>extra) return {};
    const double max = fractional ? 1 : 255;
    if (r<0 || r>max || g<0 || g>max || b<0 || b>max) return {};
    return solid(static_cast<unsigned>(std::lround(r*255/max)),
        static_cast<unsigned>(std::lround(g*255/max)),static_cast<unsigned>(std::lround(b*255/max)));
}
std::wstring colorText(Pixel value, bool rgb, bool withAlpha) {
    wchar_t out[40]{};
    const unsigned r=(value>>16)&255, g=(value>>8)&255, b=value&255;
    if (rgb) swprintf_s(out,L"%u, %u, %u",r,g,b);
    else if (withAlpha && (value>>24)!=255) swprintf_s(out,L"#%02X%02X%02X%02X",r,g,b,value>>24);
    else swprintf_s(out,L"#%02X%02X%02X",r,g,b);
    return out;
}

Image::Image(int width, int height) : size_{0,0,width,height} {
    if (width<1 || height<1 || width>32768 || height>32768 || count()>64ull*1024*1024)
        throw std::runtime_error("Unsupported image dimensions");
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    dc_ = CreateCompatibleDC(nullptr);
    void* bytes{};
    dib_ = CreateDIBSection(dc_,&info,DIB_RGB_COLORS,&bytes,nullptr,0);
    if (!dc_ || !dib_) {
        if (dib_) DeleteObject(dib_);
        if (dc_) DeleteDC(dc_);
        throw std::runtime_error("Could not allocate image");
    }
    bits_ = static_cast<Pixel*>(bytes);
    old_ = SelectObject(dc_,dib_);
}
Image::~Image() {
    SelectObject(dc_,old_);
    DeleteObject(dib_);
    DeleteDC(dc_);
}
void Image::fill(Pixel color) { std::fill_n(bits_,count(),color); }
void Image::opaque() {
    GdiFlush();
    for (size_t i=0;i<count();++i) bits_[i] |= 0xff000000u;
}
void Image::copy(const Image& other, Box region, Pt at) {
    GdiFlush();
    Box drawn = clip({at.x,at.y,region.w,region.h},bounds());
    Box source = clip({region.x+drawn.x-at.x,region.y+drawn.y-at.y,drawn.w,drawn.h},other.bounds());
    if (!drawn.valid() || !source.valid()) return;
    int x = at.x+source.x-region.x, y = at.y+source.y-region.y;
    for (int row=0;row<source.h;++row) {
        std::memcpy(bits_+static_cast<size_t>(y+row)*width()+x,
            other.bits_+static_cast<size_t>(source.y+row)*other.width()+source.x,source.w*sizeof(Pixel));
    }
}
std::unique_ptr<Image> Image::crop(Box region) const {
    region = clip(region,bounds());
    if (!region.valid()) return {};
    auto image = std::make_unique<Image>(region.w,region.h);
    image->copy(*this,region);
    return image;
}
std::unique_ptr<Bitmap> Image::bitmap() const {
    return std::make_unique<Bitmap>(width(),height(),width()*4,PixelFormat32bppARGB,
        reinterpret_cast<BYTE*>(bits_));
}
std::unique_ptr<Image> Image::scaled(int w, int h, bool smooth) const {
    if (w==width() && h==height()) return crop(bounds());
    auto image = std::make_unique<Image>(w,h);
    image->fill(0);
    auto input = bitmap();
    auto output = image->bitmap();
    Graphics g(output.get());
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.SetInterpolationMode(smooth ? InterpolationModeHighQualityBicubic : InterpolationModeNearestNeighbor);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    ImageAttributes wrap;
    wrap.SetWrapMode(WrapModeTileFlipXY);
    g.DrawImage(input.get(),Rect(0,0,w,h),0,0,width(),height(),UnitPixel,&wrap);
    return image;
}
CursorSample::CursorSample() {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING)) return;
    at = {ci.ptScreenPos.x,ci.ptScreenPos.y};
    icon = CopyIcon(ci.hCursor);
    ICONINFO info{};
    if (icon && GetIconInfo(icon,&info)) {
        hotspot = {static_cast<int>(info.xHotspot),static_cast<int>(info.yHotspot)};
        BITMAP bitmap{};
        if (GetObjectW(info.hbmColor ? info.hbmColor : info.hbmMask,sizeof(bitmap),&bitmap))
            size={bitmap.bmWidth,info.hbmColor ? bitmap.bmHeight : bitmap.bmHeight/2};
        DeleteObject(info.hbmColor);
        DeleteObject(info.hbmMask);
    }
}
CursorSample::~CursorSample() { if (icon) DestroyIcon(icon); }
void CursorSample::draw(Image& image, Box box) const {
    if (!icon) return;
    int x=at.x-hotspot.x-box.x,y=at.y-hotspot.y-box.y,w=0,h=0;
    if (image.width()!=box.w || image.height()!=box.h) {
        x=MulDiv(x,image.width(),box.w);
        y=MulDiv(y,image.height(),box.h);
        if (size.x && size.y) {
            w=std::max(1,MulDiv(size.x,image.width(),box.w));
            h=std::max(1,MulDiv(size.y,image.height(),box.h));
        }
    }
    DrawIconEx(image.dc(),x,y,icon,w,h,0,nullptr,DI_NORMAL);
    image.opaque();
}
bool grabInto(Image& image,Box area,bool includeCursor) {
    if (!area.valid()) return false;
    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    bool scaled=image.width()!=area.w || image.height()!=area.h;
    if (scaled) {
        SetStretchBltMode(image.dc(),HALFTONE);
        SetBrushOrgEx(image.dc(),0,0,nullptr);
    }
    auto copy=[&](DWORD mode) {
        if (scaled) return StretchBlt(image.dc(),0,0,image.width(),image.height(),
            screen,area.x,area.y,area.w,area.h,mode);
        return BitBlt(image.dc(),0,0,area.w,area.h,screen,area.x,area.y,mode);
    };
    bool copied=copy(SRCCOPY|CAPTUREBLT) || copy(SRCCOPY);
    ReleaseDC(nullptr,screen);
    if (!copied) return false;
    if (includeCursor) {
        CursorSample sample;
        if (sample.icon) { sample.draw(image,area); return true; }
    }
    image.opaque();
    return true;
}
Picture grab(Box area, bool includeCursor) {
    if (!area.valid()) return {};
    auto image=std::make_shared<Image>(area.w,area.h);
    return grabInto(*image,area,includeCursor) ? image : Picture{};
}

static ComPtr<IWICImagingFactory> factory() {
    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
    return wic;
}
static Picture decodeFrame(IWICImagingFactory* wic, IWICBitmapDecoder* decoder) {
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT width=0,height=0;
    if (FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&width,&height)) ||
        !width || !height || width>32768 || height>32768 ||
        static_cast<uint64_t>(width)*height>64ull*1024*1024) return {};
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,
            nullptr,0,WICBitmapPaletteTypeCustom))) return {};
    auto image = std::make_shared<Image>(width,height);
    if (FAILED(converter->CopyPixels(nullptr,width*4,width*height*4,reinterpret_cast<BYTE*>(image->pixels())))) return {};
    return image;
}
Picture decode(const fs::path& file) {
    auto wic = factory();
    ComPtr<IWICBitmapDecoder> decoder;
    if (!wic || FAILED(wic->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,
            WICDecodeMetadataCacheOnDemand,&decoder))) return {};
    return decodeFrame(wic.Get(),decoder.Get());
}
Picture decode(std::span<const std::byte> data) {
    if (data.empty() || data.size()>64ull*1024*1024) return {};
    const auto stream = SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()),static_cast<UINT>(data.size()));
    if (!stream) return {};
    ComPtr<IStream> owned;
    owned.Attach(stream);
    auto wic = factory();
    ComPtr<IWICBitmapDecoder> decoder;
    if (!wic || FAILED(wic->CreateDecoderFromStream(owned.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder))) return {};
    return decodeFrame(wic.Get(),decoder.Get());
}
static GUID fileFormat(const fs::path& path) {
    auto ext = lower(path.extension().wstring());
    if (ext==L".jpg" || ext==L".jpeg") return GUID_ContainerFormatJpeg;
    if (ext==L".bmp") return GUID_ContainerFormatBmp;
    if (ext==L".tif" || ext==L".tiff") return GUID_ContainerFormatTiff;
    return GUID_ContainerFormatPng;
}
static bool encode(const Image& image, IStream* stream, const GUID& format, int quality) {
    auto wic = factory();
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    if (!wic || FAILED(wic->CreateEncoder(format,nullptr,&encoder)) ||
        FAILED(encoder->Initialize(stream,WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame,&properties))) return false;
    if (format==GUID_ContainerFormatJpeg && properties) {
        PROPBAG2 property{};
        property.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT val{};
        val.vt = VT_R4;
        val.fltVal = static_cast<float>(quality)/100;
        properties->Write(1,&property,&val);
    }
    if (FAILED(frame->Initialize(properties.Get())) ||
        FAILED(frame->SetSize(image.width(),image.height()))) return false;
    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&pixelFormat))) return false;
    auto size = static_cast<UINT>(image.count()*4);
    auto bytes = reinterpret_cast<BYTE*>(image.pixels());
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(wic->CreateBitmapFromMemory(image.width(),image.height(),GUID_WICPixelFormat32bppBGRA,
            image.width()*4,size,bytes,&bitmap))) return false;
    if (pixelFormat==GUID_WICPixelFormat32bppBGRA) {
        if (FAILED(frame->WriteSource(bitmap.Get(),nullptr))) return false;
    } else {
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(bitmap.Get(),pixelFormat,WICBitmapDitherTypeNone,nullptr,0,
                WICBitmapPaletteTypeCustom)) || FAILED(frame->WriteSource(converter.Get(),nullptr))) return false;
    }
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}
bool saveImage(const Image& image, const fs::path& path, int quality) {
    auto ext = lower(path.extension().wstring());
    if (!ext.empty() && ext!=L".png" && ext!=L".jpg" && ext!=L".jpeg" && ext!=L".bmp" && ext!=L".tif" && ext!=L".tiff") return false;
    std::error_code error;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(),error);
    auto temporary = path;
    temporary += L"." + uniqueName() + L".tmp";
    auto wic = factory();
    ComPtr<IWICStream> stream;
    bool saved = wic && SUCCEEDED(wic->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromFilename(temporary.c_str(),GENERIC_WRITE)) &&
        encode(image,stream.Get(),fileFormat(path),quality);
    stream.Reset();
    if (saved && MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    fs::remove(temporary,error);
    return false;
}
std::vector<std::byte> encodePng(const Image& image) {
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&stream)) || !encode(image,stream.Get(),GUID_ContainerFormatPng,92)) return {};
    HGLOBAL h{};
    STATSTG info{};
    if (FAILED(GetHGlobalFromStream(stream.Get(),&h)) || FAILED(stream->Stat(&info,STATFLAG_NONAME))) return {};
    auto* src = static_cast<const std::byte*>(GlobalLock(h));
    if (!src) return {};
    std::vector<std::byte> bytes(src,src+static_cast<size_t>(info.cbSize.QuadPart));
    GlobalUnlock(h);
    return bytes;
}
Picture textCard(std::wstring_view s, std::optional<Pixel> color, TextCardStyle style) {
    auto scale=[dpi=style.dpi ? style.dpi : 96u](int size) { return MulDiv(size,dpi,96); };
    const int marginX=std::min(scale(12),style.maxWidth/4);
    const int marginY=std::min(scale(8),style.maxHeight/4);
    const int maxTextWidth=std::max(1,std::min(scale(560),style.maxWidth-2*marginX));
    const int heightLimit=std::min(scale(680),style.maxHeight);
    constexpr UINT flags=DT_NOPREFIX|DT_WORDBREAK|DT_EDITCONTROL|DT_EXPANDTABS;
    auto value = color ? colorText(*color,false)+L"\n"+colorText(*color,true) : std::wstring(s.substr(0,16000));
    if (value.empty()) return {};
    const bool cappedText=!color && value.size()<s.size();
    if (cappedText && IS_HIGH_SURROGATE(value.back())) value.pop_back();

    const int size=std::clamp(style.fontSize,minTextCardFontSize,maxTextCardFontSize);
    std::unique_ptr<std::remove_pointer_t<HFONT>,decltype(&DeleteObject)>
        font(uiFont(color ? 22 : size,color ? FW_SEMIBOLD : FW_NORMAL,color ? 96u : style.dpi,true),DeleteObject);
    if (!font) return {};
    int width=260,height=164,overflowHeight=0;
    if (!color) {
        Image measurement(1,1);
        auto previous=SelectObject(measurement.dc(),font.get());
        RECT measured{0,0,maxTextWidth,0};
        auto length=static_cast<int>(value.size());
        const int measuredHeight=DrawTextW(measurement.dc(),value.c_str(),length,&measured,flags|DT_CALCRECT);
        TEXTMETRICW metrics{};
        GetTextMetricsW(measurement.dc(),&metrics);
        SelectObject(measurement.dc(),previous);

        const int lineHeight=std::max(1,static_cast<int>(metrics.tmHeight));
        const int maxCardHeight=std::max(heightLimit,lineHeight+2*marginY);
        if ((cappedText || measuredHeight+2*marginY>maxCardHeight) && maxCardHeight>=2*(lineHeight+marginY))
            overflowHeight=lineHeight;
        width=std::clamp(static_cast<int>(measured.right),std::min(scale(16),maxTextWidth),maxTextWidth)+2*marginX;
        height=std::min(maxCardHeight,std::max(lineHeight,measuredHeight)+2*marginY+overflowHeight);
    }

    auto image = std::make_shared<Image>(width,height);
    auto paper=style.light ? solid(250,250,251) : solid(37,40,50);
    image->fill(color ? *color|0xff000000u : paper);
    auto old = SelectObject(image->dc(),font.get());
    COLORREF foreground = !color && !style.light ? RGB(238,241,248) : ink;
    if (color && (((*color>>16)&255)*30+((*color>>8)&255)*59+(*color&255)*11)<13000) foreground = white;
    // Use the same wrap width for drawing and measuring.
    Box area=color ? Box{22,70,width-44,height-32} :
        Box{marginX,marginY,maxTextWidth,height-2*marginY-overflowHeight};
    text(image->dc(),area,value,foreground,flags);
    if (color) text(image->dc(),{22,18,216,30},L"QUICKFRAME · 色卡",foreground,DT_SINGLELINE);
    else if (overflowHeight) text(image->dc(),{marginX,area.bottom(),width-2*marginX,overflowHeight},
        L"…",style.light ? RGB(99,104,116) : RGB(164,172,193),DT_SINGLELINE);
    SelectObject(image->dc(),old);
    image->opaque();
    return image;
}
Picture decorate(const Picture& source, int radius, bool border, bool shadow) {
    if (!source || (!radius && !border && !shadow)) return source;
    const int pad = shadow ? 18 : 0;
    const int w = source->width(), h = source->height();
    auto image = std::make_shared<Image>(w+pad*2,h+pad*2);
    image->fill(0);
    const float r = static_cast<float>(std::clamp(radius,0,std::min(w,h)/2));
    auto addRoundRect=[](GraphicsPath& path,float x,float y,float rw,float rh,float rad) {
        const float d=std::min({rad*2.f,rw,rh});
        if (d<1.f) { path.AddRectangle(RectF(x,y,rw,rh)); return; }
        path.AddArc(x,y,d,d,180,90);
        path.AddArc(x+rw-d,y,d,d,270,90);
        path.AddArc(x+rw-d,y+rh-d,d,d,0,90);
        path.AddArc(x,y+rh-d,d,d,90,90);
        path.CloseFigure();
    };
    if (shadow) {
        auto dest = image->bitmap();
        Graphics g(dest.get());
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        for (int d=15;d>0;--d) {
            const float t=1.f-static_cast<float>(d)/16.f;
            const BYTE alpha=static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(2.f+t*t*10.f)),1,18));
            SolidBrush coat(Color(alpha,12,18,36));
            GraphicsPath path;
            addRoundRect(path,static_cast<float>(pad-d),static_cast<float>(pad-d+4),
                static_cast<float>(w+2*d),static_cast<float>(h+2*d),r>0.f ? r+d*0.55f : 2.f);
            g.FillPath(&coat,&path);
        }
    }
    auto sdf = [w,h,r](float x,float y) -> float {
        const float cx = w*0.5f, cy = h*0.5f;
        const float qx = std::abs(x-cx)-(cx-r);
        const float qy = std::abs(y-cy)-(cy-r);
        const float out = std::hypot(std::max(qx,0.f),std::max(qy,0.f));
        const float in = std::min(std::max(qx,qy),0.f);
        return out+in-r;
    };
    auto blendOver=[](Pixel dst,Pixel src,float cov) -> Pixel {
        const unsigned sa=static_cast<unsigned>(std::lround((src>>24)*cov));
        if (!sa) return dst;
        if (sa==255) return (255u<<24)|(src&0xffffffu);
        const unsigned da=dst>>24;
        const unsigned outA=sa+(da*(255-sa)+127)/255;
        if (!outA) return 0;
        auto mix=[&](unsigned shift) {
            unsigned s=(src>>shift)&255, d=(dst>>shift)&255;
            unsigned num=s*sa+((d*da+127)/255)*(255-sa);
            return std::min(255u,(num+outA/2)/outA);
        };
        return (outA<<24)|(mix(16)<<16)|(mix(8)<<8)|mix(0);
    };
    const Pixel rimColor=solid(37,51,98);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const float d=sdf(x+0.5f,y+0.5f);
        const float cov=r>0.f ? std::clamp(0.5f-d,0.f,1.f) : 1.f;
        if (cov<=0.f) continue;
        Pixel p=source->at(x,y);
        if (border) {
            const float rimCov=std::clamp(1.15f+d,0.f,1.f);
            if (rimCov>0.f) p=blendOver(p,rimColor,rimCov);
        }
        auto& target=image->pixels()[static_cast<size_t>(y+pad)*image->width()+x+pad];
        target=cov>=1.f ? p : blendOver(target,p,cov);
    }
    return image;
}
bool printImage(HWND owner, const Image& image) {
    PRINTDLGW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=owner;
    dialog.Flags=PD_RETURNDC|PD_NOSELECTION|PD_NOPAGENUMS|PD_USEDEVMODECOPIESANDCOLLATE;
    bool ok=false;
    if (PrintDlgW(&dialog)) {
        DOCINFOW doc{};
        doc.cbSize=sizeof(doc);
        doc.lpszDocName=L"QuickFrame";
        if (StartDocW(dialog.hDC,&doc)>0) {
            if (StartPage(dialog.hDC)>0) {
                int w=GetDeviceCaps(dialog.hDC,HORZRES), h=GetDeviceCaps(dialog.hDC,VERTRES);
                double ratio=std::min(static_cast<double>(w)/image.width(),static_cast<double>(h)/image.height())*0.94;
                int width=static_cast<int>(image.width()*ratio), height=static_cast<int>(image.height()*ratio);
                SetStretchBltMode(dialog.hDC,HALFTONE);
                StretchBlt(dialog.hDC,(w-width)/2,(h-height)/2,width,height,image.dc(),0,0,
                    image.width(),image.height(),SRCCOPY);
                ok=EndPage(dialog.hDC)>0;
            }
            if (ok) ok=EndDoc(dialog.hDC)>0;
            else AbortDoc(dialog.hDC);
        }
        DeleteDC(dialog.hDC);
    }
    if (dialog.hDevMode) GlobalFree(dialog.hDevMode);
    if (dialog.hDevNames) GlobalFree(dialog.hDevNames);
    return ok;
}

class ClipboardLock {
public:
    explicit ClipboardLock(HWND window) {
        for (int attempt=0;attempt<8 && !(open_=!!OpenClipboard(window));++attempt) Sleep(8);
    }
    ~ClipboardLock() { if (open_) CloseClipboard(); }
    explicit operator bool() const { return open_; }
private:
    bool open_{};
};
static bool put(UINT format, const void* data, size_t bytes) {
    if (!bytes) return false;
    HGLOBAL buffer=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if (!buffer) return false;
    auto* dest=GlobalLock(buffer);
    if (!dest) { GlobalFree(buffer); return false; }
    std::memcpy(dest,data,bytes);
    GlobalUnlock(buffer);
    if (!SetClipboardData(format,buffer)) { GlobalFree(buffer); return false; }
    return true;
}
static std::vector<std::byte> clipboardBytes(UINT format) {
    HANDLE handle=GetClipboardData(format);
    size_t bytes=handle ? GlobalSize(handle) : 0;
    if (!bytes || bytes>64ull*1024*1024) return {};
    const auto* src=static_cast<const std::byte*>(GlobalLock(handle));
    if (!src) return {};
    std::vector<std::byte> out(src,src+bytes);
    GlobalUnlock(handle);
    return out;
}
static Picture imageFromDibV5(std::span<const std::byte> data) {
    if (data.size()<sizeof(BITMAPV5HEADER)) return {};
    BITMAPV5HEADER header{};
    std::memcpy(&header,data.data(),sizeof(header));
    if (header.bV5Size!=sizeof(header) || header.bV5BitCount!=32 || header.bV5Planes!=1 ||
        header.bV5Compression!=BI_BITFIELDS || header.bV5Width<=0 || header.bV5Width>32768 ||
        !header.bV5Height || header.bV5Height>32768 || header.bV5Height<-32768 ||
        header.bV5RedMask!=0x00ff0000 || header.bV5GreenMask!=0x0000ff00 ||
        header.bV5BlueMask!=0x000000ff || (header.bV5AlphaMask && header.bV5AlphaMask!=0xff000000)) return {};
    int height=std::abs(header.bV5Height),width=header.bV5Width;
    auto pitch=static_cast<size_t>(width)*4;
    if (pitch*height>data.size()-sizeof(header)) return {};
    auto result=std::make_shared<Image>(width,height);
    auto pixels=data.data()+sizeof(header);
    for (int y=0;y<height;++y) {
        int row=header.bV5Height<0 ? y : height-1-y;
        std::memcpy(result->pixels()+static_cast<size_t>(y)*width,pixels+row*pitch,pitch);
    }
    if (!header.bV5AlphaMask) result->opaque();
    return result;
}
static Picture imageFromClipboardBitmap() {
    auto bitmap=static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
    BITMAP info{};
    if (!bitmap || !GetObjectW(bitmap,sizeof(info),&info) || info.bmWidth<1 || info.bmHeight<1 ||
        info.bmWidth>32768 || info.bmHeight>32768 ||
        static_cast<uint64_t>(info.bmWidth)*info.bmHeight>64ull*1024*1024) return {};
    auto image=std::make_shared<Image>(info.bmWidth,info.bmHeight);
    HDC source=CreateCompatibleDC(nullptr);
    if (!source) return {};
    auto old=SelectObject(source,bitmap);
    auto copied=BitBlt(image->dc(),0,0,info.bmWidth,info.bmHeight,source,0,0,SRCCOPY);
    SelectObject(source,old);
    DeleteDC(source);
    if (!copied) return {};
    image->opaque();
    return image;
}
Clip readClipboard(HWND owner) {
    Clip data;
    std::vector<std::byte> png,dib;
    {
        ClipboardLock lock(owner);
        if (!lock) return data;
        png=clipboardBytes(RegisterClipboardFormatW(L"PNG"));
        auto textData=clipboardBytes(CF_UNICODETEXT);
        for (size_t i=0;i+1<textData.size() && i<128*1024;i+=2) {
            wchar_t ch=0;
            std::memcpy(&ch,textData.data()+i,2);
            if (!ch) break;
            data.text+=ch;
        }
        if (auto drop=static_cast<HDROP>(GetClipboardData(CF_HDROP));drop) {
            UINT n=std::min(DragQueryFileW(drop,0xffffffff,nullptr,0),100u);
            for (UINT i=0;i<n;++i) {
                auto length=DragQueryFileW(drop,i,nullptr,0);
                std::wstring file(length+1,L'\0');
                if (DragQueryFileW(drop,i,file.data(),length+1)) {
                    file.resize(length);
                    data.files.emplace_back(file);
                }
            }
        }
        if (png.empty() && data.files.empty()) dib=clipboardBytes(CF_DIBV5);
        if (png.empty() && data.files.empty() && dib.empty()) data.image=imageFromClipboardBitmap();
        auto html=clipboardBytes(RegisterClipboardFormatW(L"HTML Format"));
        if (!html.empty()) {
            std::string_view raw(reinterpret_cast<const char*>(html.data()),std::min(html.size(),static_cast<size_t>(1024*1024)));
            auto start=raw.find("<!--StartFragment-->");
            auto end=raw.find("<!--EndFragment-->");
            if (start!=raw.npos && end!=raw.npos && end>=start+20) raw=raw.substr(start+20,end-start-20);
            auto decoded=fromUtf8(raw.substr(0,raw.find('\0')));
            data.imageUrl=htmlImageUrl(decoded);
            if (data.text.empty()) data.text=stripHtml(decoded);
        }
        if (data.imageUrl.empty()) {
            auto url=clipboardBytes(RegisterClipboardFormatW(L"UniformResourceLocatorW"));
            for (size_t i=0;i+1<url.size() && i<8192;i+=2) {
                wchar_t ch=0;
                std::memcpy(&ch,url.data()+i,2);
                if (!ch) break;
                data.imageUrl+=ch;
            }
        }
        data.sequence=GetClipboardSequenceNumber();
    }
    if (!png.empty()) data.image=decode(png);
    else if (!dib.empty()) data.image=imageFromDibV5(dib);
    if (!data.image && data.files.empty() && (!dib.empty() || !png.empty())) {
        ClipboardLock lock(owner);
        if (lock && GetClipboardSequenceNumber()==data.sequence) {
            data.image=imageFromClipboardBitmap();
            data.sequence=GetClipboardSequenceNumber();
        }
    }
    return data;
}
bool copyText(HWND owner, std::wstring_view value) {
    std::wstring s(value);
    ClipboardLock lock(owner);
    return lock && EmptyClipboard() && put(CF_UNICODETEXT,s.c_str(),(s.size()+1)*sizeof(wchar_t));
}
static bool putFileDrop(const fs::path& file) {
    const auto& path=file.native();
    DROPFILES header{};
    header.pFiles=sizeof(header);
    header.fWide=TRUE;
    std::vector<std::byte> list(sizeof(header)+(path.size()+2)*sizeof(wchar_t));
    std::memcpy(list.data(),&header,sizeof(header));
    std::memcpy(list.data()+sizeof(header),path.c_str(),(path.size()+1)*sizeof(wchar_t));
    return put(CF_HDROP,list.data(),list.size());
}
bool copyFile(HWND owner,const fs::path& file) {
    ClipboardLock lock(owner);
    return lock && EmptyClipboard() && putFileDrop(file);
}
bool copyImage(HWND owner, const Image& image, const fs::path& file) {
    auto png=encodePng(image);
    LONG width=image.width(),height=image.height();
    BITMAPV5HEADER header{};
    header.bV5Size=sizeof(header);
    header.bV5Width=width;
    header.bV5Height=-height;
    header.bV5Planes=1;
    header.bV5BitCount=32;
    header.bV5Compression=BI_BITFIELDS;
    header.bV5SizeImage=static_cast<DWORD>(image.count()*4);
    header.bV5RedMask=0x00ff0000;
    header.bV5GreenMask=0x0000ff00;
    header.bV5BlueMask=0x000000ff;
    header.bV5AlphaMask=0xff000000;
    header.bV5CSType=LCS_sRGB;
    header.bV5Intent=LCS_GM_IMAGES;
    std::vector<std::byte> dib(sizeof(header)+header.bV5SizeImage);
    std::memcpy(dib.data(),&header,sizeof(header));
    std::memcpy(dib.data()+sizeof(header),image.pixels(),header.bV5SizeImage);
    ClipboardLock lock(owner);
    if (!lock || !EmptyClipboard()) return false;
    bool pngOk=put(RegisterClipboardFormatW(L"PNG"),png.data(),png.size());
    bool dibOk=put(CF_DIBV5,dib.data(),dib.size());
    if (!file.empty()) putFileDrop(file);
    return pngOk || dibOk;
}
std::wstring stripHtml(std::wstring_view html) {
    std::wstring out;
    auto lowered=lower(std::wstring(html));
    for (size_t i=0;i<html.size() && out.size()<16000;) {
        if (html[i]==L'<') {
            auto end=html.find(L'>',i);
            if (end==html.npos) break;
            auto tag=trim(std::wstring_view(lowered).substr(i+1,end-i-1));
            if (tag.starts_with(L"script") || tag.starts_with(L"style")) {
                auto close=lowered.find(tag.starts_with(L"script") ? L"</script>" : L"</style>",end);
                if (close==lowered.npos) break;
                i=lowered.find(L'>',close)+1;
                continue;
            }
            if (tag.starts_with(L"br") || tag==L"/p" || tag==L"/div" || tag==L"/li") out+=L'\n';
            i=end+1;
            continue;
        }
        bool replaced=false;
        if (html[i]==L'&') {
            const std::pair<std::wstring_view,wchar_t> entities[]={
                {L"&amp;",L'&'},{L"&lt;",L'<'},{L"&gt;",L'>'},{L"&quot;",L'"'},{L"&nbsp;",L' '},{L"&#39;",L'\''}
            };
            for (auto [key,ch]:entities) {
                if (!html.substr(i).starts_with(key)) continue;
                out+=ch;
                i+=key.size();
                replaced=true;
                break;
            }
        }
        if (!replaced) out+=html[i++];
    }
    return trim(out);
}
std::wstring htmlImageUrl(std::wstring_view html) {
    auto lowered=lower(std::wstring(html));
    auto img=lowered.find(L"<img ");
    if (img==lowered.npos) return {};
    auto end=lowered.find(L'>',img);
    auto src=lowered.find(L"src=",img);
    if (src==lowered.npos || src>end || src+5>=html.size()) return {};
    size_t start=src+4;
    wchar_t delim=html[start];
    if (delim!=L'"' && delim!=L'\'') delim=L' ';
    else ++start;
    auto finish=std::min(html.find(delim,start),end);
    if (finish==html.npos || finish<start) return {};
    auto url=trim(html.substr(start,finish-start));
    auto scheme=lower(url);
    if (scheme.starts_with(L"https://") || scheme.starts_with(L"http://") || scheme.starts_with(L"data:image/")) return url;
    return {};
}

Worker::Worker() = default;
Worker::~Worker() { finish(); }
void Worker::finish() {
    { std::lock_guard lock(mutex_); closing_=true; }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
}
void Worker::post(std::function<void()> job) {
    {
        std::lock_guard lock(mutex_);
        if (closing_) return;
        if (!thread_.joinable()) thread_=std::thread([this] { run(); });
        jobs_.push_back(std::move(job));
    }
    wake_.notify_one();
}
void Worker::run() {
    auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock,[this] { return closing_ || !jobs_.empty(); });
            if (jobs_.empty()) break;
            job=std::move(jobs_.front());
            jobs_.pop_front();
        }
        try { job(); } catch (const std::exception&) {}
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

void fillRect(HDC dc, Box box, COLORREF color) {
    RECT native=box.win();
    SetDCBrushColor(dc,color);
    FillRect(dc,&native,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void outline(HDC dc, Box b, COLORREF color, int w) {
    fillRect(dc,{b.x,b.y,b.w,w},color);
    fillRect(dc,{b.x,b.bottom()-w,b.w,w},color);
    fillRect(dc,{b.x,b.y,w,b.h},color);
    fillRect(dc,{b.right()-w,b.y,w,b.h},color);
}
void text(HDC dc, Box box, std::wstring_view s, COLORREF color, UINT flags) {
    RECT bounds=box.win();
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,color);
    DrawTextW(dc,s.data(),static_cast<int>(s.size()),&bounds,flags);
}
HFONT uiFont(int size, int weight, UINT dpi, bool grayscale, const wchar_t* face) {
    return CreateFontW(-MulDiv(size,dpi ? dpi : 96u,96),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,grayscale ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY,
        DEFAULT_PITCH,face ? face : L"Microsoft YaHei UI");
}
std::optional<Pixel> chooseColor(HWND owner, Pixel color) {
    static COLORREF custom[16]{};
    CHOOSECOLORW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=owner;
    dialog.lpCustColors=custom;
    dialog.rgbResult=RGB((color>>16)&255,(color>>8)&255,color&255);
    dialog.Flags=CC_FULLOPEN|CC_RGBINIT|CC_ANYCOLOR;
    if (!ChooseColorW(&dialog)) return {};
    return solid(GetRValue(dialog.rgbResult),GetGValue(dialog.rgbResult),GetBValue(dialog.rgbResult));
}
std::optional<fs::path> saveDialog(HWND owner, std::wstring_view suggestion, bool animated) {
    wchar_t file[2048]{};
    wcsncpy_s(file,suggestion.data(),std::min(suggestion.size(),std::size(file)-1));
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=owner;
    dialog.lpstrFilter=animated ? L"GIF 动图\0*.gif\0\0" :
        L"PNG 图像\0*.png\0JPEG 图像\0*.jpg\0BMP 图像\0*.bmp\0TIFF 图像\0*.tiff\0\0";
    dialog.lpstrFile=file;
    dialog.nMaxFile=static_cast<DWORD>(std::size(file));
    dialog.lpstrDefExt=animated ? L"gif" : L"png";
    dialog.Flags=OFN_EXPLORER|OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) return {};
    return fs::path(file);
}
std::optional<fs::path> openDialog(HWND owner) {
    wchar_t file[2048]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=owner;
    dialog.lpstrFilter=L"常见图像\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.ico;*.webp;*.heic\0所有文件\0*.*\0\0";
    dialog.lpstrFile=file;
    dialog.nMaxFile=static_cast<DWORD>(std::size(file));
    dialog.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return {};
    return fs::path(file);
}
}
