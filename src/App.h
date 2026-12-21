#pragma once

#include <vector>

#include "Common.h"
#include "OsdDocument.h"
#include "OsdRenderer.h"
#include "RtssReader.h"
#include "Settings.h"

class App {
public:
    static constexpr wchar_t kCtrlClass[] = L"RTSSDesktopOSD.Ctrl";
    static constexpr wchar_t kInstanceMapping[] = L"Local\\RTSSDesktopOSD.Hwnd";
    static constexpr UINT kMsgShowInstance = WM_APP + 3;

    App() = default;
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // With dumpPath set, renders one frame headlessly (no tray, hotkeys or window), writes it
    // with OsdRenderer::DumpRaw and returns; used for diagnostics.
    bool Init(HINSTANCE inst, const std::wstring& dumpPath = {});

private:
    static LRESULT CALLBACK CtrlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK OsdProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD);
    LRESULT OnCtrl(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT OnOsd(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void Tick(bool force);
    bool UpdateAutoHide();
    bool SelectApp(RtssApp& out) const;
    void Present();
    void HideOsd();
    void ReassertTopmost();
    bool Interactive() const { return !settings_.clickThrough || tempInteractive_; }
    void ApplyInteractive();
    void PollInput();
    void UpdateInputTimer();
    void StartTimer(UINT_PTR id, UINT ms, UINT toleranceMs);
    void SetRefreshInterval(UINT ms);

    POINT AnchoredPos(SIZE sz) const;
    void AnchorFromWindow();
    void EnsureOnScreen();
    void Snap(RECT& r) const;
    void DragTo(POINT cursor);

    void AddTray();
    void RemoveTray();
    void UpdateTrayTip(const std::wstring& tip);
    void Balloon(const std::wstring& title, const std::wstring& text);
    void RegisterHotkeys();
    void ShowMenu(POINT pt);
    void OnCommand(UINT id);
    void ToggleVisible();
    void ToggleLock();
    void ChooseFontDialog();
    bool ChooseColorDialog(uint32_t& rgb);
    void SetEfficiencyMode(bool on);
    void Save();
    void Shutdown();

    uint32_t DefaultTextColor() const;
    RenderStyle MakeRenderStyle() const;

    HINSTANCE inst_ = nullptr;
    HWND ctrl_ = nullptr;  // hidden window: tray, hotkeys, timers, menus
    HWND osd_ = nullptr;   // the layered overlay
    HICON icon_ = nullptr, iconSmall_ = nullptr;
    HWINEVENTHOOK fgHook_ = nullptr;
    HANDLE instanceMap_ = nullptr;  // publishes ctrl_ for a second instance
    UINT taskbarCreated_ = 0;

    Settings settings_;
    RtssStyle rtssStyle_;
    RtssReader reader_;
    OsdRenderer renderer_;

    std::vector<RtssSlot> slots_;
    std::vector<RtssApp> menuApps_;
    std::vector<std::wstring> menuOwners_;
    std::wstring trayTip_;

    uint64_t lastHash_ = 0;
    UINT refreshMs_ = 0;
    unsigned ticks_ = 0;
    bool inputTimer_ = false;
    bool osdShown_ = false;
    bool autoHidden_ = false;
    bool tempInteractive_ = false;  // Ctrl held over the locked OSD
    bool moving_ = false;
    POINT dragCursor_{};  // cursor and window position when the current drag started
    POINT dragOrigin_{};
    bool trayAdded_ = false;
    bool inDialog_ = false;
    bool shutDown_ = false;
    bool headless_ = false;
};
