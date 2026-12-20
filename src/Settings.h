#pragma once

#include <climits>
#include <vector>

#include "Common.h"

enum AutoHideMode : int { AutoHideOff = 0, AutoHideFullscreen = 1, AutoHideAny3D = 2 };

struct Settings {
    // [Window]
    int anchorX = INT_MIN, anchorY = INT_MIN;  // INT_MIN = default (top-right of primary monitor)
    bool anchorRight = true, anchorBottom = false;  // which window corner stays put when the OSD resizes
    bool visible = true;
    bool clickThrough = true;  // "locked"
    bool ctrlDrag = true;
    bool snap = true;
    int autoHide = AutoHideFullscreen;

    // [Data]
    int refreshMs = 500;
    std::wstring pinnedApp;  // exe name for game stats, empty = auto
    std::vector<std::wstring> hiddenOwners;
    int codepage = 1252;
    bool ramPercent = true;          // append memory usage % to the line labelled ramLabel
    std::wstring ramLabel = L"RAM";  // Afterburner's default group name for "RAM usage"

    // [Appearance]
    std::wstring fontFamily = L"Segoe UI";
    float fontSize = 15.f;
    int fontWeight = 600;
    bool italic = false;
    int scalePct = 100;
    int opacityPct = 100;
    int effect = 1;  // 0 none, 1 shadow, 2 outline
    bool useRtssColors = true;
    uint32_t textColor = 0xFFFFFF;
    uint32_t effectColor = 0x000000;
    uint32_t panelColor = 0x000000;
    int panelAlpha = 0;
    int lineSpacingPct = 100;

    // [System]
    std::wstring hotkeyToggle = L"Ctrl+Alt+O";
    std::wstring hotkeyLock = L"Ctrl+Alt+L";
    bool efficiencyMode = true;
    bool hardwareRendering = false;

    std::wstring path;

    static std::wstring DefaultPath();
    void Load();
    void Save() const;
    bool IsOwnerHidden(const std::wstring& owner) const;
    void SetOwnerHidden(const std::wstring& owner, bool hidden);
};

// Colors from RTSS's own Global profile, so the desktop OSD matches the in-game one.
struct RtssStyle {
    bool valid = false;
    uint32_t baseColor = 0xFF8000;  // [OSD] BaseColor: default text color
    uint32_t bgndColor = 0x000000;  // [OSD] BgndColor: shadow/outline color
    std::wstring file;
    FILETIME stamp{};

    void Load();
    bool Changed() const;
};
