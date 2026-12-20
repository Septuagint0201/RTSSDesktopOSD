#include "Settings.h"

#include <algorithm>
#include <cwchar>

namespace {

constexpr wchar_t kIniName[] = L"RTSSDesktopOSD.ini";

// WritePrivateProfileStringW only writes Unicode if the file already starts with a UTF-16 BOM;
// otherwise font names or app names outside the ANSI code page would be mangled.
bool EnsureUnicodeIni(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    if (size.QuadPart == 0) {
        const BYTE bom[2] = {0xFF, 0xFE};
        DWORD written = 0;
        WriteFile(f, bom, 2, &written, nullptr);
    }
    CloseHandle(f);
    return true;
}

std::wstring ReadStr(const std::wstring& file, const wchar_t* sec, const wchar_t* key, const std::wstring& def) {
    wchar_t buf[2048];
    GetPrivateProfileStringW(sec, key, def.c_str(), buf, 2048, file.c_str());
    return buf;
}

int ReadInt(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int def) {
    // GetPrivateProfileInt cannot return negative numbers (multi-monitor coordinates can be).
    const std::wstring s = Trim(ReadStr(file, sec, key, L""));
    if (s.empty()) return def;
    wchar_t* end = nullptr;
    const long v = wcstol(s.c_str(), &end, 10);
    return end == s.c_str() ? def : static_cast<int>(v);
}

uint32_t ReadHex(const std::wstring& file, const wchar_t* sec, const wchar_t* key, uint32_t def) {
    std::wstring s = Trim(ReadStr(file, sec, key, L""));
    if (!s.empty() && s[0] == L'#') s.erase(0, 1);
    if (s.empty()) return def;
    wchar_t* end = nullptr;
    const unsigned long v = wcstoul(s.c_str(), &end, 16);
    return end == s.c_str() ? def : static_cast<uint32_t>(v);
}

float ReadFloat(const std::wstring& file, const wchar_t* sec, const wchar_t* key, float def) {
    const std::wstring s = Trim(ReadStr(file, sec, key, L""));
    if (s.empty()) return def;
    wchar_t* end = nullptr;
    const double v = wcstod(s.c_str(), &end);
    return end == s.c_str() ? def : static_cast<float>(v);
}

void Write(const std::wstring& file, const wchar_t* sec, const wchar_t* key, const std::wstring& v) {
    WritePrivateProfileStringW(sec, key, v.c_str(), file.c_str());
}
void Write(const std::wstring& file, const wchar_t* sec, const wchar_t* key, int v) {
    Write(file, sec, key, std::to_wstring(v));
}
void WriteHex(const std::wstring& file, const wchar_t* sec, const wchar_t* key, uint32_t v) {
    Write(file, sec, key, FormatW(L"%06X", v & 0xFFFFFF));
}

std::wstring RtssInstallDir() {
    wchar_t buf[MAX_PATH];
    for (DWORD flags : {DWORD(RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY), DWORD(RRF_RT_REG_SZ)}) {
        DWORD cb = sizeof(buf);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Unwinder\\RTSS", L"InstallDir", flags, nullptr, buf, &cb) ==
            ERROR_SUCCESS)
            return buf;
    }
    return {};
}

bool FileStamp(const std::wstring& path, FILETIME& out) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return false;
    out = d.ftLastWriteTime;
    return true;
}

}  // namespace

std::wstring Settings::DefaultPath() {
    // Portable first: next to the exe. Fall back to %APPDATA% if that folder is read-only.
    std::wstring local = ExeDirectory() + L"\\" + kIniName;
    if (EnsureUnicodeIni(local)) return local;
    wchar_t appData[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return local;
    std::wstring dir = std::wstring(appData) + L"\\RTSSDesktopOSD";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring roaming = dir + L"\\" + kIniName;
    EnsureUnicodeIni(roaming);
    return roaming;
}

void Settings::Load() {
    const Settings d;  // defaults
    const std::wstring& f = path;
    anchorX = ReadInt(f, L"Window", L"AnchorX", d.anchorX);
    anchorY = ReadInt(f, L"Window", L"AnchorY", d.anchorY);
    anchorRight = ReadInt(f, L"Window", L"AnchorRight", d.anchorRight) != 0;
    anchorBottom = ReadInt(f, L"Window", L"AnchorBottom", d.anchorBottom) != 0;
    visible = ReadInt(f, L"Window", L"Visible", d.visible) != 0;
    clickThrough = ReadInt(f, L"Window", L"ClickThrough", d.clickThrough) != 0;
    ctrlDrag = ReadInt(f, L"Window", L"CtrlDrag", d.ctrlDrag) != 0;
    snap = ReadInt(f, L"Window", L"SnapToEdges", d.snap) != 0;
    autoHide = std::clamp(ReadInt(f, L"Window", L"AutoHide", d.autoHide), 0, 2);

    refreshMs = std::clamp(ReadInt(f, L"Data", L"RefreshMs", d.refreshMs), 50, 5000);
    pinnedApp = Trim(ReadStr(f, L"Data", L"PinnedApp", d.pinnedApp));
    codepage = ReadInt(f, L"Data", L"Codepage", d.codepage);
    ramPercent = ReadInt(f, L"Data", L"RamPercent", d.ramPercent) != 0;
    ramLabel = Trim(ReadStr(f, L"Data", L"RamLabel", d.ramLabel));
    if (ramLabel.empty()) ramLabel = d.ramLabel;
    hiddenOwners.clear();
    const std::wstring owners = ReadStr(f, L"Data", L"HiddenOwners", L"");
    for (size_t b = 0; b <= owners.size();) {
        const size_t e = std::min(owners.find(L'|', b), owners.size());
        std::wstring o = Trim(std::wstring_view(owners).substr(b, e - b));
        if (!o.empty()) hiddenOwners.push_back(std::move(o));
        b = e + 1;
    }

    fontFamily = Trim(ReadStr(f, L"Appearance", L"FontFamily", d.fontFamily));
    if (fontFamily.empty()) fontFamily = d.fontFamily;
    fontSize = std::clamp(ReadFloat(f, L"Appearance", L"FontSize", d.fontSize), 6.f, 96.f);
    fontWeight = std::clamp(ReadInt(f, L"Appearance", L"FontWeight", d.fontWeight), 100, 950);
    italic = ReadInt(f, L"Appearance", L"Italic", d.italic) != 0;
    scalePct = std::clamp(ReadInt(f, L"Appearance", L"ScalePct", d.scalePct), 25, 400);
    opacityPct = std::clamp(ReadInt(f, L"Appearance", L"OpacityPct", d.opacityPct), 10, 100);
    effect = std::clamp(ReadInt(f, L"Appearance", L"Effect", d.effect), 0, 2);
    useRtssColors = ReadInt(f, L"Appearance", L"UseRtssColors", d.useRtssColors) != 0;
    textColor = ReadHex(f, L"Appearance", L"TextColor", d.textColor) & 0xFFFFFF;
    effectColor = ReadHex(f, L"Appearance", L"EffectColor", d.effectColor) & 0xFFFFFF;
    panelColor = ReadHex(f, L"Appearance", L"PanelColor", d.panelColor) & 0xFFFFFF;
    panelAlpha = std::clamp(ReadInt(f, L"Appearance", L"PanelAlpha", d.panelAlpha), 0, 255);
    lineSpacingPct = std::clamp(ReadInt(f, L"Appearance", L"LineSpacingPct", d.lineSpacingPct), 50, 300);

    hotkeyToggle = Trim(ReadStr(f, L"System", L"HotkeyToggle", d.hotkeyToggle));
    hotkeyLock = Trim(ReadStr(f, L"System", L"HotkeyLock", d.hotkeyLock));
    efficiencyMode = ReadInt(f, L"System", L"EfficiencyMode", d.efficiencyMode) != 0;
    hardwareRendering = ReadInt(f, L"System", L"HardwareRendering", d.hardwareRendering) != 0;
}

void Settings::Save() const {
    const std::wstring& f = path;
    EnsureUnicodeIni(f);
    if (anchorX != INT_MIN) {
        Write(f, L"Window", L"AnchorX", anchorX);
        Write(f, L"Window", L"AnchorY", anchorY);
    }
    Write(f, L"Window", L"AnchorRight", anchorRight);
    Write(f, L"Window", L"AnchorBottom", anchorBottom);
    Write(f, L"Window", L"Visible", visible);
    Write(f, L"Window", L"ClickThrough", clickThrough);
    Write(f, L"Window", L"CtrlDrag", ctrlDrag);
    Write(f, L"Window", L"SnapToEdges", snap);
    Write(f, L"Window", L"AutoHide", autoHide);

    Write(f, L"Data", L"RefreshMs", refreshMs);
    Write(f, L"Data", L"PinnedApp", pinnedApp);
    std::wstring owners;
    for (const std::wstring& o : hiddenOwners) owners += (owners.empty() ? L"" : L"|") + o;
    Write(f, L"Data", L"HiddenOwners", owners);
    Write(f, L"Data", L"Codepage", codepage);
    Write(f, L"Data", L"RamPercent", ramPercent);
    Write(f, L"Data", L"RamLabel", ramLabel);

    Write(f, L"Appearance", L"FontFamily", fontFamily);
    Write(f, L"Appearance", L"FontSize", FormatW(L"%.1f", fontSize));
    Write(f, L"Appearance", L"FontWeight", fontWeight);
    Write(f, L"Appearance", L"Italic", italic);
    Write(f, L"Appearance", L"ScalePct", scalePct);
    Write(f, L"Appearance", L"OpacityPct", opacityPct);
    Write(f, L"Appearance", L"Effect", effect);
    Write(f, L"Appearance", L"UseRtssColors", useRtssColors);
    WriteHex(f, L"Appearance", L"TextColor", textColor);
    WriteHex(f, L"Appearance", L"EffectColor", effectColor);
    WriteHex(f, L"Appearance", L"PanelColor", panelColor);
    Write(f, L"Appearance", L"PanelAlpha", panelAlpha);
    Write(f, L"Appearance", L"LineSpacingPct", lineSpacingPct);

    Write(f, L"System", L"HotkeyToggle", hotkeyToggle);
    Write(f, L"System", L"HotkeyLock", hotkeyLock);
    Write(f, L"System", L"EfficiencyMode", efficiencyMode);
    Write(f, L"System", L"HardwareRendering", hardwareRendering);
}

bool Settings::IsOwnerHidden(const std::wstring& owner) const {
    return std::any_of(hiddenOwners.begin(), hiddenOwners.end(),
                       [&](const std::wstring& o) { return EqualsNoCase(o, owner); });
}

void Settings::SetOwnerHidden(const std::wstring& owner, bool hidden) {
    hiddenOwners.erase(std::remove_if(hiddenOwners.begin(), hiddenOwners.end(),
                                      [&](const std::wstring& o) { return EqualsNoCase(o, owner); }),
                       hiddenOwners.end());
    if (hidden) hiddenOwners.push_back(owner);
}

void RtssStyle::Load() {
    valid = false;
    if (file.empty()) {
        const std::wstring dir = RtssInstallDir();
        if (dir.empty()) return;
        file = dir + L"\\Profiles\\Global";
    }
    if (!FileStamp(file, stamp)) return;
    baseColor = ReadHex(file, L"OSD", L"BaseColor", 0xFF8000) & 0xFFFFFF;
    bgndColor = ReadHex(file, L"OSD", L"BgndColor", 0x000000) & 0xFFFFFF;
    valid = true;
}

bool RtssStyle::Changed() const {
    if (file.empty()) return false;
    FILETIME now{};
    if (!FileStamp(file, now)) return valid;
    return CompareFileTime(&now, &stamp) != 0;
}
