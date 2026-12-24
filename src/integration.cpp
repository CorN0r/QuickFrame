#include "app.hpp"
#include "QuickFrameVersion.h"

#include <shobjidl.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>

#include <cmath>
#include <cstdlib>

namespace qf {
namespace {
using namespace winrt;
using namespace winrt::Windows::ApplicationModel::DataTransfer;
using namespace winrt::Windows::Storage;
using namespace winrt::Windows::Storage::Streams;
using winrt::Windows::Media::Ocr::OcrEngine;
using winrt::Windows::Graphics::Imaging::SoftwareBitmap;
using winrt::Windows::Graphics::Imaging::BitmapPixelFormat;
using winrt::Windows::Graphics::Imaging::BitmapAlphaMode;

DataTransferManager gShareManager{nullptr};
event_token gShareToken{};

bool isDisallowedHost(std::wstring_view rawHost) {
    auto h=lower(std::wstring(rawHost));
    while (!h.empty() && h.back()==L'.') h.pop_back();
    if (h.empty() || h==L"localhost" || h.ends_with(L".localhost") || h.ends_with(L".local") || h.ends_with(L".internal"))
        return true;
    if (h.front()==L'[' && h.back()==L']') {
        auto ip=h.substr(1,h.size()-2);
        return ip==L"::1" || ip==L"::" || ip.starts_with(L"fe80:") || ip.starts_with(L"fc") || ip.starts_with(L"fd") ||
            ip.starts_with(L"::ffff:127.") || ip.starts_with(L"::ffff:10.") || ip.starts_with(L"::ffff:192.168.") ||
            ip.starts_with(L"::ffff:169.254.");
    }
    unsigned a=0,b=0,c=0,d=0;
    wchar_t extra=0;
    if (swscanf_s(h.c_str(),L"%u.%u.%u.%u%c",&a,&b,&c,&d,&extra,1)==4 && a<=255 && b<=255 && c<=255 && d<=255) {
        if (a==0 || a==10 || a==127) return true;
        if (a==169 && b==254) return true;
        if (a==192 && b==168) return true;
        if (a==172 && b>=16 && b<=31) return true;
        if (a==100 && b>=64 && b<=127) return true;
    }
    return false;
}

struct OcrBox {
    double left{},top{},right{},bottom{};
    std::wstring text;
    double height() const { return std::max(1.0,bottom-top); }
    double centerY() const { return (top+bottom)*0.5; }
};

bool isCjkNoSpace(wchar_t ch) {
    return (ch>=0x4E00 && ch<=0x9FFF) || (ch>=0x3400 && ch<=0x4DBF) ||
        (ch>=0x3000 && ch<=0x30FF) || (ch>=0xFF00 && ch<=0xFFEF);
}
bool isAsciiWordChar(wchar_t ch) {
    return (ch>=L'0' && ch<=L'9') || (ch>=L'A' && ch<=L'Z') || (ch>=L'a' && ch<=L'z') || ch==L'_';
}

std::wstring assembleOcrText(std::vector<OcrBox> boxes,bool wordLevel) {
    boxes.erase(std::remove_if(boxes.begin(),boxes.end(),[](OcrBox& box) {
        box.text=trim(box.text);
        return box.text.empty();
    }),boxes.end());
    if (boxes.empty()) return {};

    std::stable_sort(boxes.begin(),boxes.end(),[](const OcrBox& a,const OcrBox& b) {
        if (a.top!=b.top) return a.top<b.top;
        return a.left<b.left;
    });

    struct VisualRow {
        double sumTop{},sumBottom{};
        std::vector<OcrBox> items;
        double avgTop() const { return sumTop/static_cast<double>(items.size()); }
        double avgBottom() const { return sumBottom/static_cast<double>(items.size()); }
        double avgCenterY() const { return (avgTop()+avgBottom())*0.5; }
        double avgHeight() const { return std::max(1.0,avgBottom()-avgTop()); }
    };

    std::vector<VisualRow> rows;
    for (auto& box:boxes) {
        size_t bestRow=rows.size();
        double bestScore=-1.0;
        const double bH=box.height(),bCy=box.centerY();
        for (size_t i=0;i<rows.size();++i) {
            const double rTop=rows[i].avgTop(),rBottom=rows[i].avgBottom();
            const double rH=rows[i].avgHeight(),rCy=rows[i].avgCenterY();
            const double minH=std::max(1.0,std::min(rH,bH));
            const double overlap=std::min(rBottom,box.bottom)-std::max(rTop,box.top);
            const double cyDiff=std::abs(rCy-bCy);
            if (overlap>=0.45*minH || cyDiff<=0.42*minH) {
                const double score=overlap-0.25*cyDiff;
                if (bestRow==rows.size() || score>bestScore) {
                    bestScore=score;
                    bestRow=i;
                }
            }
        }
        if (bestRow==rows.size()) rows.push_back({box.top,box.bottom,{std::move(box)}});
        else {
            rows[bestRow].sumTop+=box.top;
            rows[bestRow].sumBottom+=box.bottom;
            rows[bestRow].items.push_back(std::move(box));
        }
    }

    std::stable_sort(rows.begin(),rows.end(),[](const VisualRow& a,const VisualRow& b) {
        return a.avgCenterY()<b.avgCenterY();
    });

    std::wstring output;
    for (auto& row:rows) {
        std::stable_sort(row.items.begin(),row.items.end(),[](const OcrBox& a,const OcrBox& b) {
            return a.left<b.left;
        });
        std::wstring line;
        const OcrBox* prev=nullptr;
        for (const auto& item:row.items) {
            if (!line.empty() && prev) {
                const wchar_t leftCh=line.back();
                const wchar_t rightCh=item.text.front();
                const double gap=item.left-prev->right;
                const double h=std::max(1.0,std::min(prev->height(),item.height()));
                bool needSpace=false;
                if (!iswspace(leftCh) && !iswspace(rightCh)) {
                    const bool leftCjk=isCjkNoSpace(leftCh),rightCjk=isCjkNoSpace(rightCh);
                    if (wordLevel) {
                        if (leftCjk && rightCjk) needSpace=gap>0.85*h;
                        else if (isAsciiWordChar(leftCh) && isAsciiWordChar(rightCh)) needSpace=true;
                        else if (leftCjk!=rightCjk) needSpace=gap>0.25*h;
                        else needSpace=gap>0.18*h;
                    } else {
                        if (leftCjk && rightCjk) needSpace=gap>0.55*h;
                        else if (isAsciiWordChar(leftCh) && isAsciiWordChar(rightCh)) needSpace=true;
                        else needSpace=gap>0.28*h;
                    }
                }
                if (needSpace) line+=L' ';
            }
            line+=item.text;
            prev=&item;
        }
        if (line.empty()) continue;
        if (!output.empty()) output+=L"\r\n";
        output+=line;
    }
    return output;
}

Pixel edgeBackgroundColor(const Image& image) {
    const int w=image.width(),h=image.height();
    std::vector<unsigned> rs,gs,bs;
    rs.reserve(128); gs.reserve(128); bs.reserve(128);
    auto sample=[&](int x,int y) {
        Pixel p=image.at(x,y);
        rs.push_back((p>>16)&255u);
        gs.push_back((p>>8)&255u);
        bs.push_back(p&255u);
    };
    const int stepX=std::max(1,w/32),stepY=std::max(1,h/32);
    for (int x=0;x<w;x+=stepX) { sample(x,0); sample(x,h-1); }
    for (int y=0;y<h;y+=stepY) { sample(0,y); sample(w-1,y); }
    if (rs.empty()) return solid(255,255,255);
    auto median=[](std::vector<unsigned>& v) {
        size_t mid=v.size()/2;
        std::nth_element(v.begin(),v.begin()+static_cast<std::ptrdiff_t>(mid),v.end());
        return v[mid];
    };
    return solid(median(rs),median(gs),median(bs));
}

std::unique_ptr<Image> prepareSystemOcrImage(const Image& source,uint32_t limit) {
    const int maxLimit=std::max(64,static_cast<int>(limit));
    const int w=source.width(),h=source.height();
    const int maxSide=std::max(w,h),minSide=std::min(w,h);
    int targetW=w,targetH=h;
    if (maxSide>maxLimit) {
        const double scale=static_cast<double>(maxLimit)/maxSide;
        targetW=std::max(1,static_cast<int>(std::lround(w*scale)));
        targetH=std::max(1,static_cast<int>(std::lround(h*scale)));
    } else if (maxSide<1200 && minSide<600 && maxSide*2<=maxLimit-48) {
        targetW=w*2;
        targetH=h*2;
    }
    std::unique_ptr<Image> resized;
    const Image* content=&source;
    if (targetW!=w || targetH!=h) {
        resized=source.scaled(targetW,targetH,true);
        if (resized) content=resized.get();
    }
    const int pad=std::min(24,std::max(0,(maxLimit-std::max(content->width(),content->height()))/2));
    if (pad<=0) {
        if (resized) return resized;
        return source.crop(source.bounds());
    }
    auto padded=std::make_unique<Image>(content->width()+pad*2,content->height()+pad*2);
    padded->fill(edgeBackgroundColor(source));
    padded->copy(*content,content->bounds(),{pad,pad});
    padded->opaque();
    return padded;
}

std::wstring systemOcr(const Image& source,std::wstring_view language) {
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return {};
    struct Apartment { ~Apartment() { RoUninitialize(); } } apartment;
    try {
        OcrEngine engine=nullptr;
        if (!language.empty()) engine=OcrEngine::TryCreateFromLanguage(winrt::Windows::Globalization::Language(hstring(language)));
        if (!engine) engine=OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            auto candidates=OcrEngine::AvailableRecognizerLanguages();
            if (candidates.Size()) engine=OcrEngine::TryCreateFromLanguage(candidates.GetAt(0));
        }
        if (!engine) return {};
        auto prepared=prepareSystemOcrImage(source,OcrEngine::MaxImageDimension());
        const Image* image=prepared ? prepared.get() : &source;
        auto bytes=reinterpret_cast<const uint8_t*>(image->pixels());
        auto buffer=winrt::Windows::Security::Cryptography::CryptographicBuffer::CreateFromByteArray(
            array_view<const uint8_t>(bytes,bytes+image->count()*4));
        auto bitmap=SoftwareBitmap::CreateCopyFromBuffer(buffer,BitmapPixelFormat::Bgra8,
            image->width(),image->height(),BitmapAlphaMode::Ignore);
        auto result=engine.RecognizeAsync(bitmap).get();
        std::vector<OcrBox> words;
        for (const auto& line:result.Lines()) {
            for (const auto& word:line.Words()) {
                auto r=word.BoundingRect();
                words.push_back({static_cast<double>(r.X),static_cast<double>(r.Y),
                    static_cast<double>(r.X+r.Width),static_cast<double>(r.Y+r.Height),
                    word.Text().c_str()});
            }
        }
        if (!words.empty()) return assembleOcrText(std::move(words),true);
        std::wstring text;
        for (const auto& line:result.Lines()) {
            if (!text.empty()) text+=L"\r\n";
            text+=line.Text().c_str();
        }
        return text;
    } catch (const hresult_error&) {}
    return {};
}

std::string encodeBase64(std::span<const std::byte> data) {
    if (data.empty()) return {};
    DWORD size=0;
    if (!CryptBinaryToStringA(reinterpret_cast<const BYTE*>(data.data()),static_cast<DWORD>(data.size()),
        CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&size) || !size) return {};
    std::string out(size,'\0');
    if (!CryptBinaryToStringA(reinterpret_cast<const BYTE*>(data.data()),static_cast<DWORD>(data.size()),
        CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,out.data(),&size)) return {};
    while (!out.empty() && (out.back()=='\0' || out.back()=='\r' || out.back()=='\n')) out.pop_back();
    return out;
}

fs::path executableDir() {
    std::wstring path(MAX_PATH,L'\0');
    for (;;) {
        DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
        if (!n) return {};
        if (n<path.size()) {
            path.resize(n);
            return fs::path(path).parent_path();
        }
        if (path.size()>=32768) return {};
        path.resize(path.size()*2);
    }
}

bool isJsonOcrExecutable(const fs::path& executable) {
    auto name=lower(executable.filename().wstring());
    return name.find(L"rapidocr-json")!=name.npos || name.find(L"paddleocr-json")!=name.npos;
}

fs::path findJsonOcrInRoot(const fs::path& root) {
    std::error_code error;
    if (root.empty() || !fs::is_directory(root,error)) return {};
    constexpr const wchar_t* names[]={L"RapidOCR-json.exe",L"PaddleOCR-json.exe"};
    for (auto* name:names) {
        auto direct=root/name;
        if (fs::is_regular_file(direct,error)) return direct;
    }
    std::vector<fs::path> subdirs;
    for (const auto& entry:fs::directory_iterator(root,error)) {
        if (error) break;
        if (entry.is_directory(error)) subdirs.push_back(entry.path());
    }
    std::sort(subdirs.begin(),subdirs.end(),[](const fs::path& a,const fs::path& b) {
        return lower(a.filename().wstring())>lower(b.filename().wstring());
    });
    for (auto* name:names) {
        for (const auto& sub:subdirs) {
            auto candidate=sub/name;
            if (fs::is_regular_file(candidate,error)) return candidate;
        }
    }
    return {};
}

fs::path findJsonOcrExecutable(const fs::path& scratch) {
    const auto exeDir=executableDir();
    for (const auto& dir:{exeDir/L"OCR",exeDir,scratch/L"OCR"}) {
        if (auto found=findJsonOcrInRoot(dir); !found.empty()) return found;
    }
    return {};
}

std::wstring pickModelFile(const fs::path& modelsDir,std::initializer_list<const wchar_t*> candidates) {
    std::error_code error;
    for (auto* name:candidates) {
        if (fs::is_regular_file(modelsDir/name,error)) return name;
    }
    return {};
}

std::wstring buildJsonOcrCommand(const fs::path& executable,std::wstring_view language) {
    std::wstring cmd=quote(executable.wstring());
    const auto name=lower(executable.filename().wstring());
    if (name.find(L"paddleocr-json")!=name.npos) {
        cmd+=L" --ensure_ascii=1";
        return cmd;
    }
    const auto modelsDir=executable.parent_path()/L"models";
    std::error_code error;
    if (fs::is_directory(modelsDir,error)) {
        auto lang=lower(trim(language));
        std::wstring det,cls,rec,keys;
        det=pickModelFile(modelsDir,{L"ch_PP-OCRv4_det_infer.onnx",L"ch_PP-OCRv3_det_infer.onnx"});
        cls=pickModelFile(modelsDir,{L"ch_ppocr_mobile_v2.0_cls_infer.onnx"});
        if (lang==L"en" || lang.starts_with(L"en-") || lang==L"eng") {
            rec=pickModelFile(modelsDir,{L"rec_en_PP-OCRv4_infer.onnx",L"en_PP-OCRv4_rec_infer.onnx",L"rec_en_PP-OCRv3_infer.onnx"});
            keys=pickModelFile(modelsDir,{L"dict_en.txt",L"en_dict.txt"});
        } else if (lang==L"zh-tw" || lang==L"zh-hk" || lang==L"zh-mo" || lang.starts_with(L"zh-hant") || lang==L"cht" || lang==L"chi_tra") {
            rec=pickModelFile(modelsDir,{L"rec_chinese_cht_PP-OCRv3_infer.onnx"});
            keys=pickModelFile(modelsDir,{L"dict_chinese_cht.txt"});
        } else if (lang==L"ja" || lang.starts_with(L"ja-") || lang==L"jpn" || lang==L"jp") {
            rec=pickModelFile(modelsDir,{L"rec_japan_PP-OCRv3_infer.onnx"});
            keys=pickModelFile(modelsDir,{L"dict_japan.txt"});
        } else if (lang==L"ko" || lang.starts_with(L"ko-") || lang==L"kor" || lang==L"kr") {
            rec=pickModelFile(modelsDir,{L"rec_korean_PP-OCRv3_infer.onnx"});
            keys=pickModelFile(modelsDir,{L"dict_korean.txt"});
        } else if (lang==L"ru" || lang.starts_with(L"ru-") || lang==L"rus" || lang==L"cyrillic") {
            rec=pickModelFile(modelsDir,{L"rec_cyrillic_PP-OCRv3_infer.onnx"});
            keys=pickModelFile(modelsDir,{L"dict_cyrillic.txt"});
        }
        if (rec.empty() || keys.empty()) {
            rec=pickModelFile(modelsDir,{L"rec_ch_PP-OCRv4_infer.onnx",L"ch_PP-OCRv4_rec_infer.onnx",L"ch_PP-OCRv3_rec_infer.onnx"});
            keys=pickModelFile(modelsDir,{L"dict_chinese.txt",L"ppocr_keys_v1.txt"});
        }
        cmd+=L" --models=models";
        if (!det.empty()) cmd+=L" --det="+det;
        if (!cls.empty()) cmd+=L" --cls="+cls;
        if (!rec.empty()) cmd+=L" --rec="+rec;
        if (!keys.empty()) cmd+=L" --keys="+keys;
    }
    const unsigned threads=std::clamp(std::thread::hardware_concurrency()/2,4u,8u);
    cmd+=L" --ensureAscii=1 --numThread="+std::to_wstring(threads)+L" --padding=50 --maxSideLen=1600 --doAngle=1 --mostAngle=1";
    return cmd;
}

struct JsonOcrResponse {
    bool parsed{};
    int code{};
    std::vector<OcrBox> boxes;
};

class JsonScanner {
public:
    explicit JsonScanner(std::string_view input) : s_(input) {}

    JsonOcrResponse parseResponse() {
        JsonOcrResponse out;
        skipWs();
        if (!consume('{')) return out;
        skipWs();
        if (consume('}')) { out.parsed=true; return out; }
        for (;;) {
            std::wstring key;
            if (!parseString(key)) return {};
            skipWs();
            if (!consume(':')) return {};
            skipWs();
            if (key==L"code") {
                double n=0;
                if (!parseNumber(n)) return {};
                out.code=static_cast<int>(std::lround(n));
            } else if (key==L"data" && peek()=='[') {
                if (!parseDataArray(out.boxes)) return {};
            } else {
                if (!skipValue(0)) return {};
            }
            skipWs();
            if (consume(',')) { skipWs(); continue; }
            if (consume('}')) { out.parsed=true; return out; }
            return {};
        }
    }

private:
    std::string_view s_;
    size_t pos_{};

    char peek() const { return pos_<s_.size() ? s_[pos_] : '\0'; }
    bool consume(char ch) {
        if (pos_<s_.size() && s_[pos_]==ch) { ++pos_; return true; }
        return false;
    }
    void skipWs() {
        while (pos_<s_.size() && (s_[pos_]==' ' || s_[pos_]=='\t' || s_[pos_]=='\r' || s_[pos_]=='\n')) ++pos_;
    }
    bool parseHex4(uint16_t& value) {
        if (pos_+4>s_.size()) return false;
        uint16_t v=0;
        for (int i=0;i<4;++i) {
            char c=s_[pos_++];
            v<<=4;
            if (c>='0' && c<='9') v|=static_cast<uint16_t>(c-'0');
            else if (c>='a' && c<='f') v|=static_cast<uint16_t>(c-'a'+10);
            else if (c>='A' && c<='F') v|=static_cast<uint16_t>(c-'A'+10);
            else return false;
        }
        value=v;
        return true;
    }
    bool parseString(std::wstring& out) {
        out.clear();
        if (!consume('"')) return false;
        std::string utf8Chunk;
        auto flushChunk=[&]() {
            if (!utf8Chunk.empty()) {
                out+=fromUtf8(utf8Chunk);
                utf8Chunk.clear();
            }
        };
        while (pos_<s_.size()) {
            char c=s_[pos_++];
            if (c=='"') { flushChunk(); return true; }
            if (c=='\\') {
                flushChunk();
                if (pos_>=s_.size()) return false;
                char esc=s_[pos_++];
                switch (esc) {
                case '"': out+=L'"'; break;
                case '\\': out+=L'\\'; break;
                case '/': out+=L'/'; break;
                case 'b': out+=L'\b'; break;
                case 'f': out+=L'\f'; break;
                case 'n': out+=L'\n'; break;
                case 'r': out+=L'\r'; break;
                case 't': out+=L'\t'; break;
                case 'u': {
                    uint16_t unit=0;
                    if (!parseHex4(unit)) return false;
                    out+=static_cast<wchar_t>(unit);
                    break;
                }
                default: return false;
                }
            } else {
                utf8Chunk+=c;
            }
        }
        return false;
    }
    bool parseNumber(double& value) {
        const size_t start=pos_;
        if (pos_<s_.size() && s_[pos_]=='-') ++pos_;
        bool digits=false;
        while (pos_<s_.size() && s_[pos_]>='0' && s_[pos_]<='9') { ++pos_; digits=true; }
        if (!digits) return false;
        if (pos_<s_.size() && s_[pos_]=='.') {
            ++pos_;
            bool frac=false;
            while (pos_<s_.size() && s_[pos_]>='0' && s_[pos_]<='9') { ++pos_; frac=true; }
            if (!frac) return false;
        }
        if (pos_<s_.size() && (s_[pos_]=='e' || s_[pos_]=='E')) {
            ++pos_;
            if (pos_<s_.size() && (s_[pos_]=='+' || s_[pos_]=='-')) ++pos_;
            bool exp=false;
            while (pos_<s_.size() && s_[pos_]>='0' && s_[pos_]<='9') { ++pos_; exp=true; }
            if (!exp) return false;
        }
        std::string token(s_.substr(start,pos_-start));
        char* end=nullptr;
        value=std::strtod(token.c_str(),&end);
        return end==token.c_str()+token.size();
    }
    bool skipValue(int depth) {
        if (depth>32) return false;
        skipWs();
        char c=peek();
        if (c=='"') {
            std::wstring ignored;
            return parseString(ignored);
        }
        if (c=='{') {
            ++pos_;
            skipWs();
            if (consume('}')) return true;
            for (;;) {
                std::wstring key;
                if (!parseString(key)) return false;
                skipWs();
                if (!consume(':')) return false;
                if (!skipValue(depth+1)) return false;
                skipWs();
                if (consume(',')) { skipWs(); continue; }
                return consume('}');
            }
        }
        if (c=='[') {
            ++pos_;
            skipWs();
            if (consume(']')) return true;
            for (;;) {
                if (!skipValue(depth+1)) return false;
                skipWs();
                if (consume(',')) { skipWs(); continue; }
                return consume(']');
            }
        }
        if (s_.substr(pos_).starts_with("true")) { pos_+=4; return true; }
        if (s_.substr(pos_).starts_with("false")) { pos_+=5; return true; }
        if (s_.substr(pos_).starts_with("null")) { pos_+=4; return true; }
        double ignored=0;
        return parseNumber(ignored);
    }
    bool parseBoxPoints(OcrBox& box) {
        if (!consume('[')) return false;
        skipWs();
        bool any=false;
        double minX=0,minY=0,maxX=0,maxY=0;
        if (consume(']')) return true;
        for (;;) {
            if (!consume('[')) return false;
            skipWs();
            double x=0,y=0;
            if (!parseNumber(x)) return false;
            skipWs();
            if (!consume(',')) return false;
            skipWs();
            if (!parseNumber(y)) return false;
            skipWs();
            if (!consume(']')) return false;
            if (!any) { minX=maxX=x; minY=maxY=y; any=true; }
            else {
                minX=std::min(minX,x); maxX=std::max(maxX,x);
                minY=std::min(minY,y); maxY=std::max(maxY,y);
            }
            skipWs();
            if (consume(',')) { skipWs(); continue; }
            if (!consume(']')) return false;
            break;
        }
        if (any) { box.left=minX; box.top=minY; box.right=maxX; box.bottom=maxY; }
        return true;
    }
    bool parseDataArray(std::vector<OcrBox>& boxes) {
        if (!consume('[')) return false;
        skipWs();
        if (consume(']')) return true;
        for (;;) {
            if (!consume('{')) return false;
            skipWs();
            OcrBox box;
            if (!consume('}')) {
                for (;;) {
                    std::wstring key;
                    if (!parseString(key)) return false;
                    skipWs();
                    if (!consume(':')) return false;
                    skipWs();
                    if (key==L"text") {
                        if (!parseString(box.text)) return false;
                    } else if (key==L"box") {
                        if (!parseBoxPoints(box)) return false;
                    } else {
                        if (!skipValue(1)) return false;
                    }
                    skipWs();
                    if (consume(',')) { skipWs(); continue; }
                    if (!consume('}')) return false;
                    break;
                }
            }
            boxes.push_back(std::move(box));
            skipWs();
            if (consume(',')) { skipWs(); continue; }
            return consume(']');
        }
    }
};

class RapidOcrSession {
public:
    static RapidOcrSession& instance() {
        static RapidOcrSession session;
        return session;
    }
    ~RapidOcrSession() { shutdown(); }

    std::optional<std::wstring> recognize(const Image& source,const fs::path& executable,std::wstring_view language) {
        std::unique_ptr<Image> scaled;
        const Image* target=&source;
        // Gently upscale small region captures (e.g. 8-10pt terminal snippets) so PP-OCRv4 preserves thin letters and spaces.
        const int w=source.width(),h=source.height();
        if (w>=16 && h>=12 && std::max(w,h)<700 && std::min(w,h)<320) {
            const double factor=std::max(w,h)<260 ? 2.0 : 1.5;
            scaled=source.scaled(std::max(1,static_cast<int>(std::lround(w*factor))),
                std::max(1,static_cast<int>(std::lround(h*factor))),true);
            if (scaled) target=scaled.get();
        }
        auto png=encodePng(*target);
        if (png.empty()) return std::nullopt;
        auto b64=encodeBase64(png);
        if (b64.empty()) return std::nullopt;
        const std::string request="{\"image_base64\":\""+b64+"\"}\n";
        const std::wstring langKey=lower(trim(language));

        std::lock_guard lock(mutex_);
        for (int attempt=0;attempt<2;++attempt) {
            bool fresh=false;
            if (!ensureStartedLocked(executable,langKey,fresh)) return std::nullopt;
            if (!writeAllLocked(request)) {
                stopLocked();
                continue;
            }
            std::string reply;
            if (!readLineLocked(reply,25000)) {
                stopLocked();
                continue;
            }
            auto parsed=JsonScanner(reply).parseResponse();
            // RapidOCR-json v0.2.0 can return code 299 on the very first pipe line right after startup; resend once.
            if (parsed.parsed && parsed.code==299 && fresh) {
                if (!writeAllLocked(request) || !readLineLocked(reply,25000)) {
                    stopLocked();
                    continue;
                }
                parsed=JsonScanner(reply).parseResponse();
            }
            if (!parsed.parsed) {
                stopLocked();
                continue;
            }
            lastUsed_=GetTickCount64();
            armIdleTimerLocked();
            if (parsed.code==100) return assembleOcrText(std::move(parsed.boxes),false);
            if (parsed.code==101) return std::wstring{};
            stopLocked();
            return std::nullopt;
        }
        return std::nullopt;
    }

    void shutdown() {
        PTP_TIMER timer=nullptr;
        {
            std::lock_guard lock(mutex_);
            timer=timer_;
            timer_=nullptr;
            stopLocked();
        }
        if (timer) {
            SetThreadpoolTimer(timer,nullptr,0,0);
            WaitForThreadpoolTimerCallbacks(timer,TRUE);
            CloseThreadpoolTimer(timer);
        }
    }

private:
    static constexpr ULONGLONG idleTimeoutMs=180000;

    std::mutex mutex_;
    fs::path exe_;
    std::wstring lang_;
    HANDLE job_{},process_{},inWrite_{},outRead_{};
    PTP_TIMER timer_{};
    ULONGLONG lastUsed_{};
    std::string readBuf_;

    static VOID CALLBACK idleCallback(PTP_CALLBACK_INSTANCE,PVOID context,PTP_TIMER) {
        auto* self=static_cast<RapidOcrSession*>(context);
        std::lock_guard lock(self->mutex_);
        if (self->process_ && GetTickCount64()-self->lastUsed_>=idleTimeoutMs-2000) {
            self->stopLocked();
        }
    }

    void armIdleTimerLocked() {
        if (!timer_) timer_=CreateThreadpoolTimer(idleCallback,this,nullptr);
        if (!timer_) return;
        LONGLONG due=-static_cast<LONGLONG>(idleTimeoutMs)*10000LL;
        FILETIME ft{static_cast<DWORD>(due&0xffffffffULL),static_cast<DWORD>(static_cast<ULONGLONG>(due)>>32)};
        SetThreadpoolTimer(timer_,&ft,0,1000);
    }

    bool aliveLocked() const {
        return process_ && WaitForSingleObject(process_,0)==WAIT_TIMEOUT;
    }

    void stopLocked() {
        if (inWrite_) { CloseHandle(inWrite_); inWrite_=nullptr; }
        if (outRead_) { CloseHandle(outRead_); outRead_=nullptr; }
        if (process_) {
            TerminateProcess(process_,0);
            WaitForSingleObject(process_,1000);
            CloseHandle(process_);
            process_=nullptr;
        }
        if (job_) { CloseHandle(job_); job_=nullptr; }
        readBuf_.clear();
    }

    bool ensureStartedLocked(const fs::path& executable,const std::wstring& langKey,bool& fresh) {
        if (aliveLocked() && exe_==executable && lang_==langKey) return true;
        stopLocked();

        SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
        HANDLE inRead=nullptr,inWrite=nullptr,outRead=nullptr,outWrite=nullptr;
        HANDLE nulErr=CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,nullptr);
        if (!CreatePipe(&inRead,&inWrite,&inherit,0) || !CreatePipe(&outRead,&outWrite,&inherit,0)) {
            if (inRead) CloseHandle(inRead);
            if (inWrite) CloseHandle(inWrite);
            if (outRead) CloseHandle(outRead);
            if (outWrite) CloseHandle(outWrite);
            if (nulErr!=INVALID_HANDLE_VALUE) CloseHandle(nulErr);
            return false;
        }
        SetHandleInformation(inWrite,HANDLE_FLAG_INHERIT,0);
        SetHandleInformation(outRead,HANDLE_FLAG_INHERIT,0);

        STARTUPINFOW startup{};
        startup.cb=sizeof(startup);
        startup.dwFlags=STARTF_USESTDHANDLES;
        startup.hStdInput=inRead;
        startup.hStdOutput=outWrite;
        startup.hStdError=nulErr!=INVALID_HANDLE_VALUE ? nulErr : outWrite;

        std::wstring cmd=buildJsonOcrCommand(executable,langKey);
        std::wstring workDir=executable.parent_path().wstring();
        PROCESS_INFORMATION proc{};
        BOOL ok=CreateProcessW(executable.c_str(),cmd.data(),nullptr,nullptr,TRUE,
            CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,workDir.empty() ? nullptr : workDir.c_str(),&startup,&proc);

        CloseHandle(inRead);
        CloseHandle(outWrite);
        if (nulErr!=INVALID_HANDLE_VALUE) CloseHandle(nulErr);
        if (!ok) {
            CloseHandle(inWrite);
            CloseHandle(outRead);
            return false;
        }

        HANDLE job=CreateJobObjectW(nullptr,nullptr);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
            info.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&info,sizeof(info)) ||
                !AssignProcessToJobObject(job,proc.hProcess)) {
                CloseHandle(job);
                job=nullptr;
            }
        }
        ResumeThread(proc.hThread);
        CloseHandle(proc.hThread);

        job_=job;
        process_=proc.hProcess;
        inWrite_=inWrite;
        outRead_=outRead;
        exe_=executable;
        lang_=langKey;
        readBuf_.clear();

        const ULONGLONG deadline=GetTickCount64()+15000;
        bool ready=false;
        while (GetTickCount64()<deadline) {
            std::string line;
            const ULONGLONG now=GetTickCount64();
            if (!readLineLocked(line,now<deadline ? static_cast<DWORD>(deadline-now) : 1)) break;
            if (line.find("OCR init completed")!=line.npos) { ready=true; break; }
        }
        if (!ready) {
            stopLocked();
            return false;
        }
        fresh=true;
        return true;
    }

    bool writeAllLocked(std::string_view payload) {
        size_t offset=0;
        while (offset<payload.size()) {
            DWORD written=0;
            const DWORD chunk=static_cast<DWORD>(std::min<size_t>(payload.size()-offset,65536));
            if (!WriteFile(inWrite_,payload.data()+offset,chunk,&written,nullptr) || !written) return false;
            offset+=written;
        }
        return true;
    }

    bool readLineLocked(std::string& line,DWORD timeoutMs) {
        line.clear();
        const ULONGLONG deadline=GetTickCount64()+timeoutMs;
        char chunk[8192];
        for (;;) {
            if (auto nl=readBuf_.find('\n'); nl!=readBuf_.npos) {
                line=readBuf_.substr(0,nl);
                if (!line.empty() && line.back()=='\r') line.pop_back();
                readBuf_.erase(0,nl+1);
                return true;
            }
            DWORD avail=0;
            if (!PeekNamedPipe(outRead_,nullptr,0,nullptr,&avail,nullptr)) return false;
            if (avail>0) {
                DWORD got=0;
                const DWORD toRead=std::min<DWORD>(avail,sizeof(chunk));
                if (!ReadFile(outRead_,chunk,toRead,&got,nullptr) || !got) return false;
                readBuf_.append(chunk,got);
                continue;
            }
            if (!aliveLocked()) {
                if (PeekNamedPipe(outRead_,nullptr,0,nullptr,&avail,nullptr) && avail>0) continue;
                return false;
            }
            if (GetTickCount64()>=deadline) return false;
            Sleep(5);
        }
    }
};

std::wstring localOcr(const Image& image,std::wstring_view lang,const fs::path& executable,const fs::path& directory) {
    if (executable.empty() || !executable.is_absolute()) return {};
    std::error_code error;
    if (!fs::is_regular_file(executable,error)) return {};
    auto base=directory/L"OCR"/uniqueName();
    auto png=base; png+=L".png";
    auto output=base; output+=L".txt";
    if (!saveImage(image,png)) return {};
    std::wstring cmd=quote(executable.wstring())+L" "+quote(png.wstring())+L" "+quote(base.wstring());
    if (!lang.empty()) cmd+=L" -l "+quote(lang);
    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION process{};
    std::wstring result;
    if (CreateProcessW(executable.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process)) {
        CloseHandle(process.hThread);
        DWORD wait=WaitForSingleObject(process.hProcess,30000);
        if (wait==WAIT_OBJECT_0) result=trim(readText(output));
        else { TerminateProcess(process.hProcess,1); WaitForSingleObject(process.hProcess,2000); }
        CloseHandle(process.hProcess);
    }
    fs::remove(png,error);
    fs::remove(output,error);
    return result;
}
class InternetHandle {
public:
    explicit InternetHandle(HINTERNET handle) : handle_(handle) {}
    ~InternetHandle() { if (handle_) WinHttpCloseHandle(handle_); }
    operator HINTERNET() const { return handle_; }
private:
    HINTERNET handle_;
};
Picture decodeDataUrl(std::wstring_view url) {
    constexpr size_t limit=18*1024*1024;
    if (url.size()>limit) return {};
    auto comma=url.find(L',');
    if (comma==url.npos || !url.substr(0,comma).ends_with(L";base64")) return {};
    auto source=url.substr(comma+1);
    DWORD size=0;
    if (!CryptStringToBinaryW(source.data(),static_cast<DWORD>(source.size()),CRYPT_STRING_BASE64,
        nullptr,&size,nullptr,nullptr) || !size || size>12*1024*1024) return {};
    std::vector<std::byte> bytes(size);
    if (!CryptStringToBinaryW(source.data(),static_cast<DWORD>(source.size()),CRYPT_STRING_BASE64,
        reinterpret_cast<BYTE*>(bytes.data()),&size,nullptr,nullptr)) return {};
    bytes.resize(size);
    return decode(bytes);
}
winrt::fire_and_forget prepareShare(DataRequest request,fs::path path) {
    auto deferral=request.GetDeferral();
    try {
        auto image=co_await StorageFile::GetFileFromPathAsync(hstring(path.wstring()));
        auto data=request.Data();
        data.Properties().Title(L"QuickFrame");
        data.Properties().Description(L"QuickFrame 图像");
        data.SetBitmap(RandomAccessStreamReference::CreateFromFile(image));
        auto items=single_threaded_vector<IStorageItem>();
        items.Append(image);
        data.SetStorageItems(items);
    } catch (const hresult_error&) {
        request.FailWithDisplayText(L"无法读取用于共享的图像。");
    }
    deferral.Complete();
}
}

std::wstring recognizeText(const Image& image,std::wstring_view language,const fs::path& program,const fs::path& scratch) {
    std::error_code error;
    if (!program.empty()) {
        if (isJsonOcrExecutable(program)) {
            if (program.is_absolute() && fs::is_regular_file(program,error)) {
                if (auto text=RapidOcrSession::instance().recognize(image,program,language)) return *text;
            }
            return systemOcr(image,language);
        }
        return localOcr(image,language,program,scratch);
    }
    if (auto rapid=findJsonOcrExecutable(scratch); !rapid.empty()) {
        if (auto text=RapidOcrSession::instance().recognize(image,rapid,language)) return *text;
    }
    return systemOcr(image,language);
}
void shutdownOcr() {
    RapidOcrSession::instance().shutdown();
}
Picture fetchImage(std::wstring_view url) {
    auto leaf=lower(std::wstring(url.substr(0,12)));
    if (leaf.starts_with(L"data:image/")) return decodeDataUrl(url);
    if (url.size()>8192 || !(leaf.starts_with(L"https://") || leaf.starts_with(L"http://"))) return {};
    URL_COMPONENTSW parts{};
    parts.dwStructSize=sizeof(parts);
    parts.dwHostNameLength=parts.dwUrlPathLength=parts.dwExtraInfoLength=
        parts.dwUserNameLength=parts.dwPasswordLength=static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.data(),static_cast<DWORD>(url.size()),0,&parts) ||
        !parts.dwHostNameLength || parts.dwUserNameLength || parts.dwPasswordLength) return {};
    std::wstring server(parts.lpszHostName,parts.dwHostNameLength);
    if (isDisallowedHost(server)) return {};
    std::wstring path=parts.dwUrlPathLength ? std::wstring(parts.lpszUrlPath,parts.dwUrlPathLength) : L"/";
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo,parts.dwExtraInfoLength);
    InternetHandle session(WinHttpOpen(L"QuickFrame/" QF_VERSION_WIDE,WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0));
    if (!session) return {};
    WinHttpSetTimeouts(session,4000,4000,4000,5000);
    InternetHandle connection(WinHttpConnect(session,server.c_str(),parts.nPort,0));
    if (!connection) return {};
    DWORD flags=parts.nScheme==INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    InternetHandle request(WinHttpOpenRequest(connection,L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,flags));
    if (!request) return {};
    DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy));
    DWORD ignored=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(request,WINHTTP_OPTION_DISABLE_FEATURE,&ignored,sizeof(ignored));
    if (!WinHttpSendRequest(request,WINHTTP_NO_ADDITIONAL_HEADERS,0,nullptr,0,0,0) ||
        !WinHttpReceiveResponse(request,nullptr)) return {};
    DWORD status=0,size=sizeof(status);
    if (!WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr) ||
        status!=200) return {};
    wchar_t contentType[128]{};
    DWORD ctSize=sizeof(contentType);
    if (WinHttpQueryHeaders(request,WINHTTP_QUERY_CONTENT_TYPE,nullptr,contentType,&ctSize,nullptr)) {
        auto ct=lower(trim(contentType));
        if (!ct.empty() && !ct.starts_with(L"image/") && !ct.starts_with(L"application/octet-stream")) return {};
    }
    constexpr size_t max=16*1024*1024;
    size=sizeof(status);
    if (WinHttpQueryHeaders(request,WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr) && status>max) return {};
    std::vector<std::byte> bytes;
    std::byte buffer[16384];
    auto deadline=GetTickCount64()+12000;
    for (;;) {
        DWORD received=0;
        if (GetTickCount64()>deadline || !WinHttpReadData(request,buffer,sizeof(buffer),&received) ||
            bytes.size()+received>max) return {};
        if (!received) break;
        bytes.insert(bytes.end(),buffer,buffer+received);
    }
    return decode(bytes);
}
bool shareImage(HWND owner,const fs::path& file) {
    try {
        auto options=get_activation_factory<DataTransferManager,IDataTransferManagerInterop>();
        DataTransferManager manager{nullptr};
        check_hresult(options->GetForWindow(owner,guid_of<DataTransferManager>(),put_abi(manager)));
        if (gShareManager) gShareManager.DataRequested(gShareToken);
        gShareToken=manager.DataRequested([file](const DataTransferManager&,const DataRequestedEventArgs& args) {
            prepareShare(args.Request(),file);
        });
        gShareManager=manager;
        return SUCCEEDED(options->ShowShareUIForWindow(owner));
    } catch (const hresult_error&) { return false; }
}
void shutdownShare() {
    if (gShareManager) {
        try { gShareManager.DataRequested(gShareToken); } catch (...) {}
        gShareManager=nullptr;
    }
}
}
