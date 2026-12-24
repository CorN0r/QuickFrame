#pragma once
#include "annotation.hpp"
#include <map>

namespace qf {
struct Key {
    UINT modifiers{},vk{};
    bool match(WPARAM key) const;
};
Key parseKey(std::wstring value);

struct Options {
    enum class Appearance { Porcelain, System, Graphite };
    enum class TextPinBackground { Light, Dark, Theme };
    enum class GifFrameRate { Fps10, Fps15 };

    fs::path quickFolder;
    int historyLimit=28, recoverLimit=1, quality=92, radius=0;
    int delay=3, hotCorner=0, magnifierZoom=9, colorFormat=0, background=0;
    GifFrameRate gifFrameRate=GifFrameRate::Fps10;
    bool autosave{}, copyAsFile{}, cursor{}, cancelOnBlur{}, hidePins{}, showMagnifier=true;
    bool openOnStart{}, gesture{}, smooth=true, border{}, shadow{};
    Appearance appearance=Appearance::Porcelain;
    int textPinFontSize=defaultTextCardFontSize;
    TextPinBackground textPinBackground=TextPinBackground::Light;
    bool fetchImages{}, rememberPins=true, outlineIcon{};
    std::wstring ignoreApps, externalEditor, ocrLanguage, ocrProgram;
    std::wstring trayLeft=L"snip",trayMiddle=L"paste",trayDouble=L"history";
    std::map<std::wstring,std::wstring> shortcuts;
    std::map<std::wstring,Key,std::less<>> shortcutKeys;
    std::map<std::wstring,std::wstring> global;
    std::vector<Pixel> palette={solid(241,76,92),solid(63,113,255),solid(62,205,173),
        solid(255,209,74),solid(255,255,255),solid(20,23,36)};

    Options();
    void load(std::wstring_view values);
    void refreshShortcutKeys();
    std::wstring serialize() const;
    bool pressed(std::wstring_view command, WPARAM key) const;
    int gifFps() const { return gifFrameRate==GifFrameRate::Fps15 ? 15 : 10; }
    bool lightUi() const { return appearance==Appearance::Porcelain ||
        (appearance==Appearance::System && systemLightTheme()); }
    TextCardStyle textPinStyle(UINT dpi) const {
        return {textPinFontSize,dpi,textPinBackground==TextPinBackground::Light ||
            (textPinBackground==TextPinBackground::Theme && lightUi())};
    }
};

enum class Which { Interactive, Full, Monitor, Active, Last, Area, Whiteboard, Transparent, Replay };
enum class Send { Review, Clipboard, File, Quick, Pin, Print, Ocr, Code, Apply, Color, Share, Editor, PinCrop, PinThumb };
class Pin;
class Capture;
class GifRecording;
inline constexpr UINT elementMessage=WM_APP+24;
struct HoverHierarchy {
    std::vector<Box> boxes;
    int navigationRow=-1;
};
struct ElementResult { HWND view; unsigned sequence; HoverHierarchy hierarchy; };

struct Request {
    Which which=Which::Interactive;
    Send send=Send::Review;
    Box area{};
    fs::path path;
    Pin* pin{};
    DWORD delayMs{};
    int radius=-1;
    double ratio{};
    bool holds{},cursor{},border{},shadow{},overrideBorder{},overrideShadow{},recognizeOnly{};
    std::wstring completion, after;
};

struct CaptureDefaults {
    bool initialized{};
    std::array<Style,static_cast<size_t>(Tool::Count)> styles{};
    Tool shape=Tool::Rectangle,path=Tool::Arrow,effect=Tool::Pixelate;
};

struct History {
    fs::path path;
    Box area;
};

class App {
public:
    App(HINSTANCE instance, fs::path directory, bool isolated);
    ~App();
    bool initialize(bool registerHotkeys);
    int run();
    int execute(const std::vector<std::wstring>& args, const std::wstring& completion = {}, const fs::path& cwd = {});
    void start(Request job={});
    void deliver(Request job, Picture image, Box screenArea, Send output);
    void finishCapture(bool ok);
    void pinImage(Picture image, Pt position);
    void paste(bool restore=true, std::optional<Pt> position={});
    void pasteFile(const fs::path& path, Pt position);
    void pasteText(std::wstring_view value, Pt position);
    void pasteUrl(std::wstring url, Pt position, std::wstring fallback={});
    void showHistory();
    void showGroups();
    void notify(std::wstring_view value);
    void savePinsSoon();
    void pinsChanged();
    void closePins(Pin* pin,bool destroy);
    void setPinGroup(Pin* pin);
    void updateVisibility();
    void saveOptions();
    void useResult(Picture image, Send action, HWND owner);
    void pick(Pixel color, bool rgb);
    void refreshLayout();
    void snipCustom(Request request={});
    void finishCommand(const std::wstring& completion, bool ok) const;
    Box lastArea() const { return lastArea_; }
    HWND host() const { return host_; }
    void once() { once_=true; }
    HINSTANCE instance() const { return instance_; }
    fs::path dataFolder() const { return root_; }
    const std::vector<History>& history() const { return history_; }
    const std::wstring& activeGroup() const { return activeGroup_; }
    Box activeBox() const;
    void showHud(std::wstring_view message,UINT durationMs=1400);
    void hideHud();
    Options opts;
    CaptureDefaults captureDefaults;

private:
    friend class Capture;
    friend class Pin;
    static LRESULT CALLBACK windowProc(HWND,UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK mouseHook(int,WPARAM,LPARAM);
    LRESULT message(UINT,WPARAM,LPARAM);
    void showTray(Pt where);
    void addTray();
    void updateTrayIcon();
    void destroyDynamicIcon();
    void configure();
    void applyHotkeys(bool report);
    void applyHooks();
    void clearHotkeys();
    void openView(Request job);
    bool startGif(const Request& job,Box area);
    void finishGif();
    void dismissGif(bool exported);
    void loadHistory();
    void record(Picture image, Box region);
    void clearHistory();
    void loadPins();
    void writePins();
    void showPin(std::unique_ptr<Pin> pin);
    void changeGroup(std::wstring name);
    void closeGroup(bool destroy);
    void toggleClick(Pt p,bool reset);
    void openImage();
    void printHelp();
    void storeLast(Box area);
    void launchStartup();
    bool ignored() const;
    void hotCorner();

    HINSTANCE instance_;
    fs::path root_;
    bool isolated_{}, quitting_{}, initialized_{}, trayAdded_{}, hidden_{}, allowHotkeys_=true, once_{};
    int exitCode_{};
    bool hotkeysForInstance_=true, solo_{}, cornerArmed_=true, capturePinsHidden_{};
    HWND host_{}, foreground_{}, hud_{};
    HICON icon_{};
    bool dynamicIcon_{};
    std::wstring hudText_;
    UINT shellMessage_{};
    HHOOK gestureHook_{};
    Pt gestureStart_{};
    bool gestureDown_{};
    std::wstring hostTitle_, activeGroup_=L"默认", previousGroup_=L"默认";
    std::vector<std::wstring> groups_={L"默认"};
    std::vector<std::wstring> hotkeyCommands_;
    std::vector<std::unique_ptr<Pin>> pins_;
    std::vector<History> history_;
    std::unique_ptr<Capture> view_;
    std::unique_ptr<GifRecording> gif_;
    bool editingOptions_{};
    std::optional<Request> scheduled_;
    Box lastArea_{};
    Picture latest_;
    DWORD pastedClipboardSequence_{};
    Worker disk_, tasks_, elementTasks_;
};

void registerCapture(HINSTANCE instance);
void registerPin(HINSTANCE instance);
bool editOptions(HWND owner,const fs::path& dataFolder,const Options& options,
    const std::function<bool(Options)>& apply);
std::wstring recognizeText(const Image& image, std::wstring_view language, const fs::path& command, const fs::path& scratch);
std::wstring recognizeCode(const Image& image);
Picture fetchImage(std::wstring_view url);
bool shareImage(HWND owner,const fs::path& file);
void shutdownShare();
void shutdownOcr();
}
