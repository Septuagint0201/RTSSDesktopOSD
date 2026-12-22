#include "App.h"

#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <climits>
#include <cwchar>

#include "resource.h"

namespace {

constexpr UINT kMsgTray = WM_APP + 1;
constexpr UINT kMsgForeground = WM_APP + 2;
constexpr UINT_PTR kTimerRefresh = 1;
constexpr UINT_PTR kTimerInput = 2;
constexpr int kHotkeyToggle = 1;
constexpr int kHotkeyLock = 2;
constexpr UINT kTrayId = 1;
constexpr wchar_t kOsdClass[] = L"RTSSDesktopOSD.Overlay";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"RTSSDesktopOSD";
constexpr uint32_t kDimText = 0xC0FFFFFF;
// Auto game-stats source ignores 3D apps that have not rendered for this long (a pinned app is
// always used). Keeps an app's window from hours ago standing in for a game after it exits.
constexpr DWORD kAutoAppMaxIdleMs = 60000;

enum : UINT {
    ID_SHOW = 100, ID_LOCK, ID_CTRLDRAG, ID_SNAP,
    ID_AUTOHIDE_OFF, ID_AUTOHIDE_FULLSCREEN, ID_AUTOHIDE_ANY,
    ID_APP_AUTO, ID_APP_MISSING,
    ID_STARTUP, ID_RTSSCOLORS, ID_FONT, ID_TEXTCOLOR, ID_EFFECTCOLOR, ID_PANELCOLOR,
    ID_EFFICIENCY, ID_HARDWARE, ID_RESETPOS, ID_EDITINI, ID_RELOAD, ID_EXIT, ID_RAMPCT,
    ID_SCALE = 200, ID_OPACITY = 220, ID_EFFECT = 240, ID_PANEL = 260, ID_REFRESH = 280,
    ID_APP_PIN = 1000, ID_SLOT = 2000,
};
const int kScales[] = {75, 100, 125, 150, 175, 200, 250};
const int kOpacities[] = {100, 90, 80, 70, 60, 50, 40};
const int kPanelAlphas[] = {0, 64, 128, 192};
const wchar_t* const kPanelNames[] = {L"Off", L"25%", L"50%", L"75%"};
const int kRefresh[] = {100, 250, 500, 1000, 2000};
const wchar_t* const kEffectNames[] = {L"None", L"Shadow", L"Outline"};

App* g_app = nullptr;

bool ParseHotkey(const std::wstring& spec, UINT& mods, UINT& vk) {
    mods = 0;
    vk = 0;
    size_t start = 0;
    for (;;) {
        const size_t plus = spec.find(L'+', start);
        std::wstring tok = Trim(std::wstring_view(spec).substr(start, plus == std::wstring::npos ? std::wstring::npos
                                                                                                : plus - start));
        for (wchar_t& c : tok) c = static_cast<wchar_t>(towupper(c));
        if (tok == L"CTRL" || tok == L"CONTROL") mods |= MOD_CONTROL;
        else if (tok == L"ALT") mods |= MOD_ALT;
        else if (tok == L"SHIFT") mods |= MOD_SHIFT;
        else if (tok == L"WIN") mods |= MOD_WIN;
        else if (tok.size() == 1 && ((tok[0] >= L'A' && tok[0] <= L'Z') || (tok[0] >= L'0' && tok[0] <= L'9')))
            vk = tok[0];
        else if (tok.size() >= 2 && tok.size() <= 3 && tok[0] == L'F' && iswdigit(tok[1]) &&
                 (tok.size() == 2 || iswdigit(tok[2]))) {
            const int n = std::stoi(tok.substr(1));
            if (n < 1 || n > 24) return false;
            vk = VK_F1 + n - 1;
        } else if (tok.size() == 4 && tok.compare(0, 3, L"NUM") == 0 && iswdigit(tok[3])) {
            vk = VK_NUMPAD0 + (tok[3] - L'0');
        } else {
            static const struct { const wchar_t* name; UINT vk; } kNames[] = {
                {L"HOME", VK_HOME}, {L"END", VK_END}, {L"INSERT", VK_INSERT}, {L"INS", VK_INSERT},
                {L"DELETE", VK_DELETE}, {L"DEL", VK_DELETE}, {L"PAGEUP", VK_PRIOR}, {L"PGUP", VK_PRIOR},
                {L"PAGEDOWN", VK_NEXT}, {L"PGDN", VK_NEXT}, {L"PAUSE", VK_PAUSE}, {L"SCROLLLOCK", VK_SCROLL},
                {L"SPACE", VK_SPACE}, {L"UP", VK_UP}, {L"DOWN", VK_DOWN}, {L"LEFT", VK_LEFT},
                {L"RIGHT", VK_RIGHT}, {L"TAB", VK_TAB}, {L"BACKSPACE", VK_BACK}, {L"PRINTSCREEN", VK_SNAPSHOT},
            };
            bool found = false;
            for (const auto& n : kNames)
                if (tok == n.name) {
                    vk = n.vk;
                    found = true;
                }
            if (!found) return false;
        }
        if (plus == std::wstring::npos) break;
        start = plus + 1;
    }
    return vk != 0;
}

bool IsShellWindow(HWND hwnd) {
    wchar_t cls[64];
    if (!GetClassNameW(hwnd, cls, 64)) return false;
    return !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") ||
           !wcscmp(cls, L"Shell_SecondaryTrayWnd");
}

bool CoversMonitor(HWND hwnd) {
    RECT r;
    MONITORINFO mi{sizeof(mi)};
    if (!GetWindowRect(hwnd, &r) || !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
        return false;
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right &&
           r.bottom >= mi.rcMonitor.bottom;
}

std::wstring EscapeMenuText(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L'&') out += L'&';
        out += c;
    }
    return out;
}

// Moves r so it lies inside the monitor's work area (the screen minus the taskbar). An OSD larger
// than the work area keeps its top-left corner visible.
void ClampToWorkArea(RECT& r, HMONITOR monitor) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(monitor, &mi)) return;
    const RECT& w = mi.rcWork;
    int dx = 0, dy = 0;
    if (r.right > w.right) dx = w.right - r.right;
    if (r.left + dx < w.left) dx = w.left - r.left;
    if (r.bottom > w.bottom) dy = w.bottom - r.bottom;
    if (r.top + dy < w.top) dy = w.top - r.top;
    OffsetRect(&r, dx, dy);
}

std::wstring RunValueData() { return L"\"" + ExePath() + L"\""; }

bool ReadRunValue(std::wstring& data) {
    wchar_t buf[MAX_PATH * 2];
    DWORD cb = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, buf, &cb) != ERROR_SUCCESS)
        return false;
    data = buf;
    return true;
}

// The exe a Run value starts: the quoted path, or the whole value when it is not quoted.
std::wstring RunValueExe(const std::wstring& data) {
    if (!data.empty() && data[0] == L'"') {
        const size_t end = data.find(L'"', 1);
        return data.substr(1, end == std::wstring::npos ? std::wstring::npos : end - 1);
    }
    return Trim(data);
}

// True when *this* copy starts with Windows (an installed copy and a development build can
// both exist; only one of them owns the entry).
bool IsStartupEnabled() {
    std::wstring data;
    return ReadRunValue(data) && EqualsNoCase(RunValueExe(data), ExePath());
}

void SetStartup(bool on) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    if (on) {
        const std::wstring v = RunValueData();
        RegSetValueExW(key, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()),
                       static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Startup / shutdown

bool App::Init(HINSTANCE inst, const std::wstring& dumpPath) {
    inst_ = inst;
    g_app = this;
    headless_ = !dumpPath.empty();
    settings_.path = Settings::DefaultPath();
    settings_.Load();
    rtssStyle_.Load();
    if (settings_.efficiencyMode && !headless_) SetEfficiencyMode(true);
    if (!renderer_.Init()) return false;

    icon_ = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                          GetSystemMetrics(SM_CYICON), 0));
    iconSmall_ = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = CtrlProc;
    wc.hInstance = inst;
    wc.lpszClassName = kCtrlClass;
    wc.hIcon = icon_;
    wc.hIconSm = iconSmall_;
    if (!RegisterClassExW(&wc)) return false;

    WNDCLASSEXW wo{sizeof(wo)};
    wo.lpfnWndProc = OsdProc;
    wo.hInstance = inst;
    wo.lpszClassName = kOsdClass;
    wo.style = CS_DBLCLKS;
    wo.hCursor = LoadCursor(nullptr, IDC_SIZEALL);
    if (!RegisterClassExW(&wo)) return false;

    ctrl_ = CreateWindowExW(WS_EX_TOOLWINDOW, kCtrlClass, L"RTSS Desktop OSD", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            inst, this);
    if (!ctrl_) return false;

    EnsureOnScreen();
    const DWORD ex = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                     (settings_.clickThrough ? WS_EX_TRANSPARENT : 0);
    // Created at the anchor so the first frame is laid out for that monitor's DPI.
    osd_ = CreateWindowExW(ex, kOsdClass, L"RTSS Desktop OSD", WS_POPUP, settings_.anchorX, settings_.anchorY, 1, 1,
                           nullptr, nullptr, inst, this);
    if (!osd_) return false;

    if (headless_) {
        Tick(true);
        return renderer_.DumpRaw(dumpPath);
    }

    instanceMap_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(uint64_t),
                                      kInstanceMapping);
    if (instanceMap_) {
        if (auto* p = static_cast<uint64_t*>(MapViewOfFile(instanceMap_, FILE_MAP_WRITE, 0, 0, sizeof(uint64_t)))) {
            *p = reinterpret_cast<uintptr_t>(ctrl_);
            UnmapViewOfFile(p);
        }
    }

    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(ctrl_, taskbarCreated_, MSGFLT_ALLOW, nullptr);
    AddTray();
    RegisterHotkeys();
    fgHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEventProc, 0, 0,
                              WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    // If the copy registered to start with Windows was moved or deleted, take its entry over.
    // A different copy that still exists keeps it, so running a second build does not steal it.
    std::wstring run;
    if (ReadRunValue(run) && !IsStartupEnabled()) {
        const std::wstring exe = RunValueExe(run);
        if (exe.empty() || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) SetStartup(true);
    }

    Tick(true);
    UpdateInputTimer();
    return true;
}

void App::Shutdown() {
    if (shutDown_) return;
    shutDown_ = true;
    if (fgHook_) UnhookWinEvent(fgHook_);
    fgHook_ = nullptr;
    KillTimer(ctrl_, kTimerRefresh);
    KillTimer(ctrl_, kTimerInput);
    UnregisterHotKey(ctrl_, kHotkeyToggle);
    UnregisterHotKey(ctrl_, kHotkeyLock);
    RemoveTray();
    Save();
    if (instanceMap_) CloseHandle(instanceMap_);
    instanceMap_ = nullptr;
    if (osd_) DestroyWindow(osd_);
    osd_ = nullptr;
}

void App::Save() { settings_.Save(); }

void App::SetEfficiencyMode(bool on) {
    // Below-normal priority + EcoQoS: the OSD never competes with the game for CPU time.
    SetPriorityClass(GetCurrentProcess(), on ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
    using SetProcessInformationFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    static const auto fn = LoadProc<SetProcessInformationFn>(L"kernel32.dll", "SetProcessInformation");
    if (!fn) return;
    struct {
        ULONG Version, ControlMask, StateMask;
    } state{1, 0x1 /*EXECUTION_SPEED*/, on ? 0x1u : 0x0u};
    fn(GetCurrentProcess(), 4 /*ProcessPowerThrottling*/, &state, sizeof(state));
}

// ---------------------------------------------------------------------------------------------
// Window procedures

LRESULT CALLBACK App::CtrlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->OnCtrl(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK App::OsdProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->OnOsd(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

void CALLBACK App::WinEventProc(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD) {
    if (g_app && g_app->ctrl_ && event == EVENT_SYSTEM_FOREGROUND)
        PostMessageW(g_app->ctrl_, kMsgForeground, 0, 0);
}

LRESULT App::OnCtrl(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbarCreated_ && msg == taskbarCreated_) {  // Explorer restarted
        trayAdded_ = false;
        AddTray();
        return 0;
    }
    switch (msg) {
        case WM_TIMER:
            if (wp == kTimerRefresh) Tick(false);
            else if (wp == kTimerInput) PollInput();
            return 0;
        case kMsgTray:
            switch (LOWORD(lp)) {
                case WM_CONTEXTMENU:
                    ShowMenu(POINT{GET_X_LPARAM(wp), GET_Y_LPARAM(wp)});
                    break;
                case NIN_SELECT:
                case NIN_KEYSELECT:
                    if (!inDialog_) ToggleVisible();
                    break;
            }
            return 0;
        case WM_HOTKEY:
            if (wp == kHotkeyToggle) ToggleVisible();
            else if (wp == kHotkeyLock) ToggleLock();
            return 0;
        case kMsgForeground:
            if (UpdateAutoHide()) Tick(true);
            else ReassertTopmost();
            return 0;
        case kMsgShowInstance:
            if (!settings_.visible) ToggleVisible();
            else Balloon(L"RTSS Desktop OSD", L"Already running. Right-click the tray icon for options.");
            return 0;
        case WM_DISPLAYCHANGE:
            EnsureOnScreen();
            Tick(true);
            return 0;
        case WM_SETTINGCHANGE:
            if (wp == SPI_SETWORKAREA) {
                EnsureOnScreen();
                Tick(true);
            }
            return 0;
        case WM_ENDSESSION:
            if (wp) Save();
            return 0;
        case WM_DESTROY:
            Shutdown();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::OnOsd(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCHITTEST:
            // The OSD moves itself (DragTo) rather than returning HTCAPTION: Windows' move loop
            // loads accessibility and text-input components (Oleacc, TextInputFramework) into the
            // process and applies its own window snapping; moving ourselves keeps snapping and the
            // on-screen limit under our control.
            return Interactive() ? HTCLIENT : HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_SETCURSOR:
            SetCursor(LoadCursor(nullptr, IDC_SIZEALL));
            return TRUE;
        case WM_LBUTTONDOWN: {
            // Screen position of this click (lParam is relative to a window we are about to move).
            const DWORD pos = GetMessagePos();
            dragCursor_ = POINT{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
            RECT r;
            GetWindowRect(hwnd, &r);
            dragOrigin_ = POINT{r.left, r.top};
            moving_ = true;
            SetCapture(hwnd);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (moving_) {
                const DWORD pos = GetMessagePos();
                DragTo(POINT{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)});
            }
            return 0;
        case WM_LBUTTONUP:
            if (moving_) ReleaseCapture();  // the drag ends in WM_CAPTURECHANGED
            return 0;
        case WM_CAPTURECHANGED:  // button released, or capture taken away (a menu, Alt+Tab)
            if (moving_) {
                moving_ = false;
                AnchorFromWindow();
                Save();
                PollInput();
            }
            return 0;
        case WM_RBUTTONUP: {
            POINT p;
            GetCursorPos(&p);
            ShowMenu(p);
            return 0;
        }
        case WM_LBUTTONDBLCLK:  // double-click a movable OSD to lock it again
            if (!settings_.clickThrough) ToggleLock();
            return 0;
        case WM_DPICHANGED:  // we size ourselves; just re-render at the new scale
            lastHash_ = 0;
            Tick(true);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------------------------
// Refresh loop

void App::StartTimer(UINT_PTR id, UINT ms, UINT toleranceMs) {
    // Coalescable timers let Windows batch our wake-ups with others (fewer CPU wake-ups).
    using SetCoalescableTimerFn = UINT_PTR(WINAPI*)(HWND, UINT_PTR, UINT, TIMERPROC, ULONG);
    static const auto fn = LoadProc<SetCoalescableTimerFn>(L"user32.dll", "SetCoalescableTimer");
    if (fn) fn(ctrl_, id, ms, nullptr, toleranceMs);
    else SetTimer(ctrl_, id, ms, nullptr);
}

void App::SetRefreshInterval(UINT ms) {
    if (ms == refreshMs_) return;
    refreshMs_ = ms;
    StartTimer(kTimerRefresh, ms, std::max<UINT>(ms / 10, 10));
}

bool App::SelectApp(RtssApp& out) const {
    if (!settings_.pinnedApp.empty() && reader_.FindAppByName(settings_.pinnedApp, out)) return true;
    return reader_.LastForeground3DApp(out, kAutoAppMaxIdleMs);
}

bool App::UpdateAutoHide() {
    bool hide = false;
    if (settings_.autoHide != AutoHideOff && reader_.IsConnected()) {
        HWND fg = GetForegroundWindow();
        if (fg && fg != osd_ && fg != ctrl_ && !IsShellWindow(fg)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            RtssApp a;
            // Only hide for apps RTSS is actually drawing its OSD into, and only when they are
            // on the OSD's monitor: a game on monitor 1 keeps the desktop OSD on monitor 2.
            if (pid && pid != GetCurrentProcessId() && reader_.FindApp(pid, a) && a.api != 0) {
                const bool sameMonitor = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) ==
                                         MonitorFromWindow(osd_, MONITOR_DEFAULTTONEAREST);
                hide = sameMonitor && (settings_.autoHide == AutoHideAny3D || CoversMonitor(fg));
            }
        }
    }
    if (hide == autoHidden_) return false;
    autoHidden_ = hide;
    return true;
}

void App::Tick(bool force) {
    if (shutDown_) return;
    ++ticks_;
    if (ticks_ % 16 == 0 && rtssStyle_.Changed()) {
        rtssStyle_.Load();
        force = true;
    }
    const bool connected = reader_.IsConnected() ? reader_.Validate() : reader_.Connect();
    if (!headless_) UpdateAutoHide();

    if (!headless_ && (!settings_.visible || autoHidden_)) {
        HideOsd();
        SetRefreshInterval(!settings_.visible ? 2000 : static_cast<UINT>(std::min(settings_.refreshMs, 1000)));
        return;
    }
    SetRefreshInterval(connected ? static_cast<UINT>(settings_.refreshMs) : 2000);

    OsdDocument doc;
    RtssApp app;
    bool haveApp = false;
    if (!connected) {
        slots_.clear();
        SetMessage(doc, L"RTSS is not running", kDimText);
    } else {
        std::vector<RtssSlot> fresh;
        const RtssReader::SlotResult res = reader_.ReadSlots(fresh);
        if (res == RtssReader::SlotResult::Ok) slots_.swap(fresh);
        else if (res == RtssReader::SlotResult::Busy && !force && osdShown_) return;  // retry next tick

        haveApp = SelectApp(app);
        std::vector<const RtssSlot*> visible;
        for (const RtssSlot& s : slots_)
            if (!settings_.IsOwnerHidden(ToWide(s.owner, CP_ACP))) visible.push_back(&s);

        MacroSource macros;
        macros.app = haveApp ? &app : nullptr;
        macros.frametimes = [&](size_t n, std::vector<float>& out) {
            if (haveApp) reader_.FrametimeHistory(app.pid, n, out);
        };
        ParseOptions po;
        po.defaultArgb = DefaultTextColor();
        po.codepage = static_cast<UINT>(settings_.codepage);
        ParseOsd(visible, reader_, macros, po, doc);
        if (settings_.ramPercent) {
            // Afterburner shows RAM usage in MB only; its MB figure is total minus available
            // physical memory, so the same ratio gives a matching percentage.
            MEMORYSTATUSEX ms{sizeof(ms)};
            if (GlobalMemoryStatusEx(&ms) && ms.ullTotalPhys)
                AppendPercentColumn(doc, settings_.ramLabel,
                                    FormatW(L"%.0f", 100.0 * static_cast<double>(ms.ullTotalPhys - ms.ullAvailPhys) /
                                                         static_cast<double>(ms.ullTotalPhys)));
        }
        if (doc.Empty())
            SetMessage(doc, slots_.empty() ? L"RTSS: no OSD text yet" : L"All OSD slots are hidden", kDimText);
    }

    std::wstring tip = L"RTSS Desktop OSD\n";
    if (!connected) tip += L"RTSS is not running";
    else if (haveApp) tip += L"Game stats: " + app.name + L" (" + RtssApiName(app.api) + L")";
    else tip += L"No 3D app detected";
    UpdateTrayTip(tip);

    const RenderStyle rs = MakeRenderStyle();
    const uint64_t hash = HashValue(HashValue(doc.Hash(), rs.Hash()), settings_.opacityPct);
    if (!force && osdShown_ && hash == lastHash_) return;  // nothing visible changed
    if (!renderer_.Draw(doc, rs)) {
        lastHash_ = 0;
        return;
    }
    lastHash_ = hash;
    if (!headless_) Present();
}

void App::Present() {
    const SIZE sz = renderer_.Size();
    if (sz.cx <= 0 || sz.cy <= 0) {
        HideOsd();
        return;
    }
    POINT pt;
    if (moving_) {
        RECT r;
        GetWindowRect(osd_, &r);
        pt = POINT{r.left, r.top};
    } else {
        // The anchor keeps the OSD in its corner as it grows; the clamp keeps a larger scale or a
        // smaller work area (taskbar resized, resolution changed) from pushing it off-screen.
        pt = AnchoredPos(sz);
        RECT r{pt.x, pt.y, pt.x + sz.cx, pt.y + sz.cy};
        ClampToWorkArea(r, MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST));
        pt = POINT{r.left, r.top};
    }
    POINT src{0, 0};
    SIZE size = sz;
    BLENDFUNCTION bf{AC_SRC_OVER, 0, static_cast<BYTE>(std::clamp(settings_.opacityPct, 10, 100) * 255 / 100),
                     AC_SRC_ALPHA};
    UpdateLayeredWindow(osd_, nullptr, &pt, &size, renderer_.Dc(), &src, 0, &bf, ULW_ALPHA);
    if (!osdShown_) {
        ShowWindow(osd_, SW_SHOWNOACTIVATE);
        osdShown_ = true;
        ReassertTopmost();
    }
}

void App::HideOsd() {
    if (osdShown_) ShowWindow(osd_, SW_HIDE);
    osdShown_ = false;
    lastHash_ = 0;
}

void App::ReassertTopmost() {
    // Some fullscreen apps and the taskbar can push us down; re-assert on foreground changes.
    if (osdShown_)
        SetWindowPos(osd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

uint32_t App::DefaultTextColor() const {
    const uint32_t rgb = (settings_.useRtssColors && rtssStyle_.valid) ? rtssStyle_.baseColor : settings_.textColor;
    return 0xFF000000u | (rgb & 0xFFFFFF);
}

RenderStyle App::MakeRenderStyle() const {
    RenderStyle rs;
    rs.fontFamily = settings_.fontFamily;
    rs.fontPx = settings_.fontSize;
    rs.weight = settings_.fontWeight;
    rs.italic = settings_.italic;
    rs.scale = settings_.scalePct / 100.f * static_cast<float>(GetDpiForWindow(osd_)) / 96.f;
    rs.effect = settings_.effect;
    const uint32_t fx = (settings_.useRtssColors && rtssStyle_.valid) ? rtssStyle_.bgndColor : settings_.effectColor;
    rs.effectArgb = 0xFF000000u | (fx & 0xFFFFFF);
    rs.panelArgb =
        settings_.panelAlpha > 0 ? (static_cast<uint32_t>(settings_.panelAlpha) << 24) | (settings_.panelColor & 0xFFFFFF) : 0;
    rs.grab = Interactive();
    rs.lineSpacingPct = settings_.lineSpacingPct;
    rs.hardware = settings_.hardwareRendering;
    return rs;
}

// ---------------------------------------------------------------------------------------------
// Click-through, dragging, position

void App::ApplyInteractive() {
    const LONG_PTR ex = GetWindowLongPtrW(osd_, GWL_EXSTYLE);
    const LONG_PTR want = Interactive() ? (ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT)) : (ex | WS_EX_TRANSPARENT);
    if (want != ex) SetWindowLongPtrW(osd_, GWL_EXSTYLE, want);
    Tick(true);  // show / hide the grab frame
}

void App::PollInput() {
    bool want = false;
    if (settings_.clickThrough && settings_.ctrlDrag && osdShown_) {
        if (moving_) {
            want = true;
        } else if (GetAsyncKeyState(VK_CONTROL) & 0x8000) {
            POINT p;
            RECT r;
            GetCursorPos(&p);
            GetWindowRect(osd_, &r);
            want = PtInRect(&r, p) != FALSE;
        }
    }
    if (want != tempInteractive_) {
        tempInteractive_ = want;
        ApplyInteractive();
    }
}

void App::UpdateInputTimer() {
    // Only poll for Ctrl while it can matter (locked, Ctrl-drag enabled, OSD visible).
    const bool need = settings_.clickThrough && settings_.ctrlDrag && settings_.visible;
    if (need != inputTimer_) {
        if (need) StartTimer(kTimerInput, 100, 30);
        else KillTimer(ctrl_, kTimerInput);
        inputTimer_ = need;
    }
    if (!need && tempInteractive_) {
        tempInteractive_ = false;
        ApplyInteractive();
    }
}

POINT App::AnchoredPos(SIZE sz) const {
    return POINT{settings_.anchorRight ? settings_.anchorX - sz.cx : settings_.anchorX,
                 settings_.anchorBottom ? settings_.anchorY - sz.cy : settings_.anchorY};
}

void App::AnchorFromWindow() {
    // Anchor to the nearest corner so the OSD grows away from the screen edge it sits on.
    RECT r;
    GetWindowRect(osd_, &r);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& w = mi.rcWork;
    settings_.anchorRight = (r.left + r.right) / 2 > (w.left + w.right) / 2;
    settings_.anchorBottom = (r.top + r.bottom) / 2 > (w.top + w.bottom) / 2;
    settings_.anchorX = settings_.anchorRight ? r.right : r.left;
    settings_.anchorY = settings_.anchorBottom ? r.bottom : r.top;
}

void App::EnsureOnScreen() {
    MONITORINFO mi{sizeof(mi)};
    if (settings_.anchorX != INT_MIN) {
        // Bring an anchor that lies outside every work area (a monitor was unplugged, the taskbar
        // moved, or an older version let the OSD be dragged off-screen) back to the nearest one.
        // The OSD keeps its corner; Present() then fits the whole window inside.
        const POINT a{settings_.anchorX, settings_.anchorY};
        if (GetMonitorInfoW(MonitorFromPoint(a, MONITOR_DEFAULTTONEAREST), &mi)) {
            const RECT& w = mi.rcWork;
            settings_.anchorX = std::clamp<int>(settings_.anchorX, w.left, w.right);
            settings_.anchorY = std::clamp<int>(settings_.anchorY, w.top, w.bottom);
            return;
        }
    }
    GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int margin = MulDiv(24, static_cast<int>(GetDpiForSystem()), 96);
    settings_.anchorRight = true;
    settings_.anchorBottom = false;
    settings_.anchorX = mi.rcWork.right - margin;
    settings_.anchorY = mi.rcWork.top + margin;
}

void App::DragTo(POINT cursor) {
    // Place the OSD from the total cursor travel since the press, then snap and keep it on screen.
    // Working from the press point (not the last position) lets a snapped OSD go again once the
    // cursor is more than the snap distance away.
    RECT r;
    GetWindowRect(osd_, &r);
    const int w = r.right - r.left, h = r.bottom - r.top;
    r.left = dragOrigin_.x + cursor.x - dragCursor_.x;
    r.top = dragOrigin_.y + cursor.y - dragCursor_.y;
    r.right = r.left + w;
    r.bottom = r.top + h;
    if (settings_.snap) Snap(r);
    // The whole OSD stays on the monitor under the cursor and clear of the taskbar, so it can
    // always be grabbed again.
    ClampToWorkArea(r, MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST));
    SetWindowPos(osd_, nullptr, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void App::Snap(RECT& r) const {
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& w = mi.rcWork;
    const int th = MulDiv(12, static_cast<int>(GetDpiForWindow(osd_)), 96);
    int dx = 0, dy = 0;
    if (std::abs(r.left - w.left) < th) dx = w.left - r.left;
    else if (std::abs(r.right - w.right) < th) dx = w.right - r.right;
    if (std::abs(r.top - w.top) < th) dy = w.top - r.top;
    else if (std::abs(r.bottom - w.bottom) < th) dy = w.bottom - r.bottom;
    OffsetRect(&r, dx, dy);
}

// ---------------------------------------------------------------------------------------------
// Tray, hotkeys, menu

void App::AddTray() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = ctrl_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kMsgTray;
    nid.hIcon = iconSmall_;
    wcsncpy(nid.szTip, trayTip_.empty() ? L"RTSS Desktop OSD" : trayTip_.c_str(), ARRAYSIZE(nid.szTip) - 1);
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) return;
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    trayAdded_ = true;
}

void App::RemoveTray() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = ctrl_;
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void App::UpdateTrayTip(const std::wstring& tip) {
    if (tip == trayTip_) return;
    trayTip_ = tip;
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = ctrl_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    wcsncpy(nid.szTip, tip.c_str(), ARRAYSIZE(nid.szTip) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void App::Balloon(const std::wstring& title, const std::wstring& text) {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = ctrl_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy(nid.szInfoTitle, title.c_str(), ARRAYSIZE(nid.szInfoTitle) - 1);
    wcsncpy(nid.szInfo, text.c_str(), ARRAYSIZE(nid.szInfo) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void App::RegisterHotkeys() {
    UnregisterHotKey(ctrl_, kHotkeyToggle);
    UnregisterHotKey(ctrl_, kHotkeyLock);
    std::wstring failed;
    auto reg = [&](int id, const std::wstring& spec) {
        if (spec.empty()) return;
        UINT mods = 0, vk = 0;
        if (!ParseHotkey(spec, mods, vk) || !RegisterHotKey(ctrl_, id, mods | MOD_NOREPEAT, vk))
            failed += (failed.empty() ? L"" : L", ") + spec;
    };
    reg(kHotkeyToggle, settings_.hotkeyToggle);
    reg(kHotkeyLock, settings_.hotkeyLock);
    if (!failed.empty())
        Balloon(L"Hotkey unavailable",
                failed + L" is invalid or used by another program. Change it under Advanced > Edit settings file.");
}

void App::ShowMenu(POINT pt) {
    if (inDialog_) return;
    auto add = [](HMENU m, UINT id, const std::wstring& text, bool checked = false, bool enabled = true) {
        AppendMenuW(m, MF_STRING | (checked ? MF_CHECKED : 0u) | (enabled ? 0u : MF_GRAYED), id, text.c_str());
    };
    auto sep = [](HMENU m) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
    auto sub = [](HMENU parent, HMENU child, const wchar_t* text) {
        AppendMenuW(parent, MF_POPUP, reinterpret_cast<UINT_PTR>(child), text);
    };
    auto hotkey = [](const std::wstring& h) { return h.empty() ? std::wstring() : L"\t" + h; };

    HMENU m = CreatePopupMenu();
    add(m, ID_SHOW, (settings_.visible ? L"Hide OSD" : L"Show OSD") + hotkey(settings_.hotkeyToggle));
    add(m, ID_LOCK, L"Lock position (click-through)" + hotkey(settings_.hotkeyLock), settings_.clickThrough);
    add(m, ID_CTRLDRAG, L"Hold Ctrl to drag while locked", settings_.ctrlDrag, settings_.clickThrough);
    add(m, ID_SNAP, L"Snap to screen edges", settings_.snap);
    sep(m);

    HMENU hide = CreatePopupMenu();
    add(hide, ID_AUTOHIDE_OFF, L"Never", settings_.autoHide == AutoHideOff);
    add(hide, ID_AUTOHIDE_FULLSCREEN, L"Fullscreen 3D app on the same monitor", settings_.autoHide == AutoHideFullscreen);
    add(hide, ID_AUTOHIDE_ANY, L"Any 3D app in front on the same monitor", settings_.autoHide == AutoHideAny3D);
    sub(m, hide, L"Auto-hide in game");

    HMENU stats = CreatePopupMenu();
    add(stats, ID_APP_AUTO, L"Auto (last 3D app active in the past minute)", settings_.pinnedApp.empty());
    menuApps_ = reader_.IsConnected() ? reader_.List3DApps() : std::vector<RtssApp>{};
    if (menuApps_.size() > 64) menuApps_.resize(64);
    if (!menuApps_.empty()) sep(stats);
    bool pinnedListed = false;
    for (size_t i = 0; i < menuApps_.size(); ++i) {
        const RtssApp& a = menuApps_[i];
        const bool pinned = !settings_.pinnedApp.empty() && EqualsNoCase(a.name, settings_.pinnedApp);
        pinnedListed |= pinned;
        const std::wstring label = a.name + L"  (" + RtssApiName(a.api) +
                                   (a.stale ? std::wstring(L", idle)") : FormatW(L", %.0f FPS)", a.fps));
        add(stats, ID_APP_PIN + static_cast<UINT>(i), EscapeMenuText(label), pinned);
    }
    if (!settings_.pinnedApp.empty() && !pinnedListed)
        add(stats, ID_APP_MISSING, EscapeMenuText(settings_.pinnedApp) + L"  (not running)", true);
    sub(m, stats, L"Game stats source");

    HMENU slots = CreatePopupMenu();
    menuOwners_.clear();
    for (const RtssSlot& s : slots_) {
        std::wstring owner = ToWide(s.owner, CP_ACP);
        if (std::any_of(menuOwners_.begin(), menuOwners_.end(), [&](const std::wstring& o) { return o == owner; }))
            continue;
        add(slots, ID_SLOT + static_cast<UINT>(menuOwners_.size()), EscapeMenuText(owner),
            !settings_.IsOwnerHidden(owner));
        menuOwners_.push_back(std::move(owner));
        if (menuOwners_.size() >= 64) break;
    }
    if (menuOwners_.empty()) add(slots, 0, L"(no OSD slots in use)", false, false);
    sep(slots);
    add(slots, ID_RAMPCT, L"Add usage % to the " + EscapeMenuText(settings_.ramLabel) + L" line", settings_.ramPercent);
    sub(m, slots, L"OSD slots");

    HMENU look = CreatePopupMenu();
    add(look, ID_FONT, FormatW(L"Font... (%ls, %.0f px)", settings_.fontFamily.c_str(), settings_.fontSize));
    HMENU scale = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kScales); ++i)
        add(scale, ID_SCALE + static_cast<UINT>(i), FormatW(L"%d%%", kScales[i]), settings_.scalePct == kScales[i]);
    sub(look, scale, L"Scale");
    HMENU opacity = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kOpacities); ++i)
        add(opacity, ID_OPACITY + static_cast<UINT>(i), FormatW(L"%d%%", kOpacities[i]),
            settings_.opacityPct == kOpacities[i]);
    sub(look, opacity, L"Opacity");
    HMENU effect = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kEffectNames); ++i)
        add(effect, ID_EFFECT + static_cast<UINT>(i), kEffectNames[i], settings_.effect == static_cast<int>(i));
    sub(look, effect, L"Text effect");
    HMENU panel = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kPanelAlphas); ++i)
        add(panel, ID_PANEL + static_cast<UINT>(i), kPanelNames[i], settings_.panelAlpha == kPanelAlphas[i]);
    sep(panel);
    add(panel, ID_PANELCOLOR, L"Panel color...");
    sub(look, panel, L"Background panel");
    sep(look);
    const bool rtssColors = settings_.useRtssColors && rtssStyle_.valid;
    add(look, ID_RTSSCOLORS, L"Use RTSS colors (Global profile)", rtssColors, rtssStyle_.valid);
    add(look, ID_TEXTCOLOR, L"Default text color...", false, !rtssColors);
    add(look, ID_EFFECTCOLOR, L"Shadow / outline color...", false, !rtssColors);
    sub(m, look, L"Appearance");

    HMENU refresh = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kRefresh); ++i)
        add(refresh, ID_REFRESH + static_cast<UINT>(i), FormatW(L"%d ms", kRefresh[i]),
            settings_.refreshMs == kRefresh[i]);
    sub(m, refresh, L"Refresh interval");
    sep(m);
    add(m, ID_STARTUP, L"Start with Windows", IsStartupEnabled());
    HMENU adv = CreatePopupMenu();
    add(adv, ID_EFFICIENCY, L"Efficiency mode (low priority, EcoQoS)", settings_.efficiencyMode);
    add(adv, ID_HARDWARE, L"GPU rendering", settings_.hardwareRendering);
    sep(adv);
    add(adv, ID_RESETPOS, L"Reset position");
    add(adv, ID_EDITINI, L"Edit settings file");
    add(adv, ID_RELOAD, L"Reload settings");
    sub(m, adv, L"Advanced");
    sep(m);
    add(m, ID_EXIT, L"Exit");

    SetForegroundWindow(ctrl_);  // required so the menu closes when clicking elsewhere
    const UINT cmd = static_cast<UINT>(
        TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, ctrl_, nullptr));
    PostMessageW(ctrl_, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd) OnCommand(cmd);
}

void App::OnCommand(UINT id) {
    switch (id) {
        case ID_SHOW: ToggleVisible(); return;
        case ID_LOCK: ToggleLock(); return;
        case ID_CTRLDRAG: settings_.ctrlDrag = !settings_.ctrlDrag; UpdateInputTimer(); break;
        case ID_SNAP: settings_.snap = !settings_.snap; break;
        case ID_AUTOHIDE_OFF: settings_.autoHide = AutoHideOff; break;
        case ID_AUTOHIDE_FULLSCREEN: settings_.autoHide = AutoHideFullscreen; break;
        case ID_AUTOHIDE_ANY: settings_.autoHide = AutoHideAny3D; break;
        case ID_APP_AUTO:
        case ID_APP_MISSING: settings_.pinnedApp.clear(); break;
        case ID_STARTUP: SetStartup(!IsStartupEnabled()); return;
        case ID_RTSSCOLORS: settings_.useRtssColors = !settings_.useRtssColors; break;
        case ID_RAMPCT: settings_.ramPercent = !settings_.ramPercent; break;
        case ID_FONT: ChooseFontDialog(); break;
        case ID_TEXTCOLOR: ChooseColorDialog(settings_.textColor); break;
        case ID_EFFECTCOLOR: ChooseColorDialog(settings_.effectColor); break;
        case ID_PANELCOLOR:
            if (ChooseColorDialog(settings_.panelColor) && settings_.panelAlpha == 0) settings_.panelAlpha = 128;
            break;
        case ID_EFFICIENCY:
            settings_.efficiencyMode = !settings_.efficiencyMode;
            SetEfficiencyMode(settings_.efficiencyMode);
            break;
        case ID_HARDWARE: settings_.hardwareRendering = !settings_.hardwareRendering; break;
        case ID_RESETPOS:
            settings_.anchorX = INT_MIN;
            EnsureOnScreen();
            break;
        case ID_EDITINI: {
            Save();
            const std::wstring arg = L"\"" + settings_.path + L"\"";
            ShellExecuteW(nullptr, L"open", L"notepad.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
            return;
        }
        case ID_RELOAD:
            settings_.Load();
            rtssStyle_.Load();
            SetEfficiencyMode(settings_.efficiencyMode);
            RegisterHotkeys();
            EnsureOnScreen();
            UpdateInputTimer();
            ApplyInteractive();
            return;
        case ID_EXIT: DestroyWindow(ctrl_); return;
        default:
            if (id >= ID_SCALE && id < ID_SCALE + std::size(kScales)) settings_.scalePct = kScales[id - ID_SCALE];
            else if (id >= ID_OPACITY && id < ID_OPACITY + std::size(kOpacities))
                settings_.opacityPct = kOpacities[id - ID_OPACITY];
            else if (id >= ID_EFFECT && id < ID_EFFECT + std::size(kEffectNames))
                settings_.effect = static_cast<int>(id - ID_EFFECT);
            else if (id >= ID_PANEL && id < ID_PANEL + std::size(kPanelAlphas))
                settings_.panelAlpha = kPanelAlphas[id - ID_PANEL];
            else if (id >= ID_REFRESH && id < ID_REFRESH + std::size(kRefresh)) {
                settings_.refreshMs = kRefresh[id - ID_REFRESH];
                refreshMs_ = 0;  // force the timer to restart with the new interval
            } else if (id >= ID_APP_PIN && id < ID_APP_PIN + menuApps_.size())
                settings_.pinnedApp = menuApps_[id - ID_APP_PIN].name;
            else if (id >= ID_SLOT && id < ID_SLOT + menuOwners_.size()) {
                const std::wstring& owner = menuOwners_[id - ID_SLOT];
                settings_.SetOwnerHidden(owner, !settings_.IsOwnerHidden(owner));
            } else
                return;
            break;
    }
    Save();
    UpdateAutoHide();
    Tick(true);
}

void App::ToggleVisible() {
    settings_.visible = !settings_.visible;
    UpdateInputTimer();
    Save();
    Tick(true);
}

void App::ToggleLock() {
    settings_.clickThrough = !settings_.clickThrough;
    tempInteractive_ = false;
    UpdateInputTimer();
    ApplyInteractive();
    Save();
}

void App::ChooseFontDialog() {
    HDC dc = GetDC(nullptr);
    const int dpiY = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    LOGFONTW lf{};
    lf.lfHeight = -static_cast<LONG>(settings_.fontSize * dpiY / 96.f + 0.5f);
    lf.lfWeight = settings_.fontWeight;
    lf.lfItalic = settings_.italic ? TRUE : FALSE;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy(lf.lfFaceName, settings_.fontFamily.c_str(), LF_FACESIZE - 1);
    CHOOSEFONTW cf{};
    cf.lStructSize = sizeof(cf);
    cf.hwndOwner = ctrl_;
    cf.lpLogFont = &lf;
    cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS | CF_FORCEFONTEXIST;
    const int shownPoints = MulDiv(-lf.lfHeight, 72, dpiY);
    inDialog_ = true;
    SetForegroundWindow(ctrl_);
    const BOOL ok = ChooseFontW(&cf);
    inDialog_ = false;
    if (!ok) return;
    settings_.fontFamily = lf.lfFaceName;
    // The dialog works in whole points, so it rounds the size even when only the family changes
    // (or nothing does). Take its size only if the number in the size box changed.
    if (cf.iPointSize != shownPoints * 10)
        settings_.fontSize = std::clamp(std::abs(lf.lfHeight) * 96.f / dpiY, 6.f, 96.f);
    settings_.fontWeight = lf.lfWeight ? static_cast<int>(lf.lfWeight) : 400;
    settings_.italic = lf.lfItalic != 0;
}

bool App::ChooseColorDialog(uint32_t& rgb) {
    static COLORREF custom[16] = {};
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = ctrl_;
    cc.rgbResult = RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    inDialog_ = true;
    SetForegroundWindow(ctrl_);
    const BOOL ok = ChooseColorW(&cc);
    inDialog_ = false;
    if (!ok) return false;
    rgb = (static_cast<uint32_t>(GetRValue(cc.rgbResult)) << 16) | (static_cast<uint32_t>(GetGValue(cc.rgbResult)) << 8) |
          GetBValue(cc.rgbResult);
    return true;
}
