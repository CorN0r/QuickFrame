#pragma once

#include "capture_toolbar.hpp"

namespace qf {
class GifRecording {
public:
    inline static constexpr UINT completedMessage=WM_APP+25;
    inline static constexpr UINT actionMessage=WM_APP+26;
    enum class Action { Copy=1, Save, Cancel };
    struct Result {
        bool success{};
        std::optional<Action> action;
    };

    GifRecording(HWND owner, Box area, int fps, bool cursor, bool light, fs::path temporary,
        fs::path destination, std::wstring completion);
    ~GifRecording();
    bool start();
    void stop(Action selected);
    Result result();
    bool recording() const {
        std::scoped_lock lock(mutex_);
        return !stopAction_;
    }
    void preserveFile() { keepFile_=true; }
    Box area() const { return area_; }
    const fs::path& temporary() const { return temporary_; }
    const fs::path& destination() const { return destination_; }
    const std::wstring& completion() const { return completion_; }

private:
    using Clock=std::chrono::steady_clock;
    HWND owner_,window_{},border_{},tips_{};
    Box area_,borderInside_;
    bool cursor_,light_,toolbarExcluded_{},keepFile_{},escRegistered_{},pulseOn_{true};
    int borderWidth_{},hovered_=-1,pressed_=-1,pulseTicks_{};
    CaptureToolbar toolbar_;
    wchar_t elapsed_[32]=L"00:00";
    fs::path temporary_,destination_;
    std::wstring completion_;
    HFONT font_{};
    const Clock::duration interval_;
    Clock::time_point since_,stoppedAt_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Action> stopAction_;
    bool success_{};
    std::thread thread_;

    static LRESULT CALLBACK windowProc(HWND,UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK borderProc(HWND,UINT,WPARAM,LPARAM);
    bool showBorder();
    void layoutToolbar();
    void addTooltips();
    void paintToolbar(HDC dc) const;
    void paintBorder(HDC dc) const;
    void updateTime();
    void action(Action action);
    void run();
};
}
