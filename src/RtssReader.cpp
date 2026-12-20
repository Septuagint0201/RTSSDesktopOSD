#include "RtssReader.h"

#include <algorithm>
#include <cstring>

using rtss::Version;

namespace {

template <class T>
T VolatileRead(const T& v) {
    return *static_cast<const volatile T*>(&v);
}

constexpr DWORD kMaxSlots = 64;

}  // namespace

#define APP_HAS(field) HasAppField(offsetof(rtss::AppEntry, field) + sizeof(rtss::AppEntry::field))

const wchar_t* RtssApiName(DWORD api) {
    switch (api) {
        case rtss::ApiOpenGL: return L"OpenGL";
        case rtss::ApiDirectDraw: return L"DDraw";
        case rtss::ApiD3D8: return L"D3D8";
        case rtss::ApiD3D9: return L"D3D9";
        case rtss::ApiD3D9Ex: return L"D3D9Ex";
        case rtss::ApiD3D10: return L"D3D10";
        case rtss::ApiD3D11: return L"D3D11";
        case rtss::ApiD3D12: return L"D3D12";
        case rtss::ApiD3D12Afr: return L"D3D12 AFR";
        case rtss::ApiVulkan: return L"Vulkan";
        default: return L"3D";
    }
}

RtssReader::~RtssReader() { Disconnect(); }

bool RtssReader::Connect() {
    Disconnect();
    map_ = OpenFileMappingW(FILE_MAP_READ, FALSE, rtss::kMappingName);
    if (!map_) return false;
    view_ = static_cast<const uint8_t*>(MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0));
    if (!view_) {
        Disconnect();
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(view_, &mbi, sizeof(mbi)) || mbi.RegionSize < sizeof(rtss::Header)) {
        Disconnect();
        return false;
    }
    size_ = mbi.RegionSize;
    return Validate();
}

void RtssReader::Disconnect() {
    if (view_) UnmapViewOfFile(view_);
    view_ = nullptr;
    size_ = 0;
    if (map_) CloseHandle(map_);
    map_ = nullptr;
}

bool RtssReader::Validate() {
    if (!view_) return false;
    const rtss::Header* h = Hdr();
    const DWORD sig = VolatileRead(h->dwSignature);
    const DWORD ver = VolatileRead(h->dwVersion);
    if (sig != rtss::kSignature || (ver >> 16) != 2) {
        Disconnect();  // 0xDEAD (RTSS exiting) or not initialised yet: reopen later
        return false;
    }
    const uint64_t osdEnd = uint64_t(h->dwOSDArrOffset) + uint64_t(h->dwOSDArrSize) * h->dwOSDEntrySize;
    const uint64_t appEnd = uint64_t(h->dwAppArrOffset) + uint64_t(h->dwAppArrSize) * h->dwAppEntrySize;
    if (osdEnd > size_ || appEnd > size_ || h->dwOSDEntrySize < rtss::kOsdEx ||
        h->dwAppEntrySize < offsetof(rtss::AppEntry, dwOSDBgndColor)) {
        Disconnect();
        return false;
    }
    return true;
}

std::string RtssReader::Str(size_t offset, size_t maxLen) const {
    if (!view_ || offset >= size_) return {};
    maxLen = std::min(maxLen, size_ - offset);
    const char* p = reinterpret_cast<const char*>(view_ + offset);
    return std::string(p, strnlen(p, maxLen));
}

RtssReader::SlotResult RtssReader::ReadSlots(std::vector<RtssSlot>& out) {
    if (!Validate()) return SlotResult::Unavailable;
    const rtss::Header* h = Hdr();
    const DWORD ver = h->dwVersion;
    const bool hasBusy = ver >= Version(2, 14);
    if (hasBusy && (VolatileRead(h->dwBusy) & 1)) return SlotResult::Busy;

    out.clear();
    const DWORD entrySize = h->dwOSDEntrySize;
    const DWORD count = std::min(h->dwOSDArrSize, kMaxSlots);
    for (DWORD i = 0; i < count; ++i) {
        const size_t base = size_t(h->dwOSDArrOffset) + size_t(i) * entrySize;
        std::string owner = Str(base + rtss::kOsdOwner, rtss::kOsdOwnerLen);
        if (owner.empty()) continue;  // free slot

        RtssSlot slot;
        slot.index = static_cast<int>(i);
        slot.owner = std::move(owner);
        std::string ex, ex2;
        if (ver >= Version(2, 7) && entrySize >= rtss::kOsdEx + rtss::kOsdExLen)
            ex = Str(base + rtss::kOsdEx, rtss::kOsdExLen);
        if (ver >= Version(2, 20) && entrySize >= rtss::kOsdEx2 + rtss::kOsdEx2Len)
            ex2 = Str(base + rtss::kOsdEx2, rtss::kOsdEx2Len);
        if (ex.empty() && ex2.empty())
            slot.text = Str(base + rtss::kOsdText, rtss::kOsdTextLen);
        else
            slot.text = ex + ex2;
        out.push_back(std::move(slot));
    }
    // A client may have started writing while we copied; let the caller retry next tick.
    if (hasBusy && (VolatileRead(h->dwBusy) & 1)) return SlotResult::Busy;
    return SlotResult::Ok;
}

bool RtssReader::ReadObject(int slot, uint32_t offset, std::vector<uint8_t>& out) const {
    if (!view_) return false;
    const rtss::Header* h = Hdr();
    if (h->dwVersion < Version(2, 12) || slot < 0 || DWORD(slot) >= h->dwOSDArrSize) return false;
    if (h->dwOSDEntrySize < rtss::kOsdBuffer + rtss::kOsdBufferLen) return false;
    if (uint64_t(offset) + sizeof(rtss::EmbeddedObject) > rtss::kOsdBufferLen) return false;

    const size_t base = size_t(h->dwOSDArrOffset) + size_t(slot) * h->dwOSDEntrySize + rtss::kOsdBuffer;
    if (base + rtss::kOsdBufferLen > size_) return false;

    rtss::EmbeddedObject obj;
    std::memcpy(&obj, view_ + base + offset, sizeof(obj));
    if (obj.dwSize < sizeof(obj) || uint64_t(offset) + obj.dwSize > rtss::kOsdBufferLen) return false;
    out.assign(view_ + base + offset, view_ + base + offset + obj.dwSize);
    return true;
}

const rtss::AppEntry* RtssReader::AppAt(DWORD index) const {
    if (!view_) return nullptr;
    const rtss::Header* h = Hdr();
    if (index >= h->dwAppArrSize) return nullptr;
    const size_t off = size_t(h->dwAppArrOffset) + size_t(index) * h->dwAppEntrySize;
    if (off + std::min<size_t>(h->dwAppEntrySize, sizeof(rtss::AppEntry)) > size_) return nullptr;
    return reinterpret_cast<const rtss::AppEntry*>(view_ + off);
}

bool RtssReader::HasAppField(size_t endOffset) const { return view_ && Hdr()->dwAppEntrySize >= endOffset; }

void RtssReader::FillApp(const rtss::AppEntry& e, RtssApp& a) const {
    a = RtssApp{};
    a.pid = e.dwProcessID;
    a.path = ToWide(std::string_view(e.szName, strnlen(e.szName, MAX_PATH)), CP_ACP);
    const size_t slash = a.path.find_last_of(L"\\/");
    a.name = slash == std::wstring::npos ? a.path : a.path.substr(slash + 1);
    a.api = e.dwFlags & rtss::kAppFlagApiMask;
    a.x64 = (e.dwFlags & rtss::kAppFlagX64) != 0;
    a.uwp = (e.dwFlags & rtss::kAppFlagUwp) != 0;

    const DWORD t0 = e.dwTime0, t1 = e.dwTime1, frames = e.dwFrames;
    const DWORD period = t1 - t0;
    if (t0 && period > 0 && period < 600000) a.fps = 1000.0 * frames / period;
    a.frametimeMs = e.dwFrameTime / 1000.0;
    a.lastUpdate = t1;
    // RTSS timestamps are GetTickCount() based. Treat the app as idle once no new
    // measurement period has completed for a while.
    const LONG age = static_cast<LONG>(GetTickCount() - t1);
    const LONG staleAfter = static_cast<LONG>(std::max<DWORD>(3000, std::min<DWORD>(period, 600000) * 2));
    a.stale = !t0 || age > staleAfter;
    a.idleMs = (!t0 || !t1) ? MAXDWORD : static_cast<DWORD>(std::max<LONG>(age, 0));

    a.haveStats = e.dwStatCount > 0;
    if (a.haveStats) {
        a.frMin = e.dwStatFramerateMin / 10.0;
        a.frAvg = e.dwStatFramerateAvg / 10.0;
        a.frMax = e.dwStatFramerateMax / 10.0;
        a.statFrames = e.dwStatFrames;
        a.statSeconds = (e.dwStatTime1 - e.dwStatTime0) / 1000.0;
    }
    if (APP_HAS(dwStatFramerate0Dot1PercentLow)) {
        a.fr1Low = e.dwStatFramerate1Dot0PercentLow / 10.0;
        a.fr01Low = e.dwStatFramerate0Dot1PercentLow / 10.0;
    }
    if (APP_HAS(dwResolutionY)) {
        a.resX = e.dwResolutionX;
        a.resY = e.dwResolutionY;
    }
}

std::vector<RtssApp> RtssReader::List3DApps() const {
    std::vector<RtssApp> apps;
    if (!view_) return apps;
    const DWORD n = Hdr()->dwAppArrSize;
    for (DWORD i = 0; i < n; ++i) {
        const rtss::AppEntry* e = AppAt(i);
        if (!e || !e->dwProcessID || !(e->dwFlags & rtss::kAppFlagApiMask)) continue;
        RtssApp a;
        FillApp(*e, a);
        apps.push_back(std::move(a));
    }
    std::sort(apps.begin(), apps.end(), [](const RtssApp& x, const RtssApp& y) {
        return CompareStringOrdinal(x.name.c_str(), -1, y.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    return apps;
}

bool RtssReader::FindApp(DWORD pid, RtssApp& out) const {
    if (!view_ || !pid) return false;
    const DWORD n = Hdr()->dwAppArrSize;
    for (DWORD i = 0; i < n; ++i) {
        const rtss::AppEntry* e = AppAt(i);
        if (e && e->dwProcessID == pid) {
            FillApp(*e, out);
            return true;
        }
    }
    return false;
}

bool RtssReader::FindAppByName(const std::wstring& exeName, RtssApp& out) const {
    bool found = false;
    for (RtssApp& a : List3DApps()) {
        if (!EqualsNoCase(a.name, exeName)) continue;
        // Several instances: prefer one that is rendering, then the most recently updated.
        if (!found || (out.stale && !a.stale) ||
            (out.stale == a.stale && static_cast<LONG>(a.lastUpdate - out.lastUpdate) > 0)) {
            out = std::move(a);
            found = true;
        }
    }
    return found;
}

bool RtssReader::LastForeground3DApp(RtssApp& out, DWORD maxIdleMs) const {
    if (!view_) return false;
    const rtss::Header* h = Hdr();
    if (h->dwVersion >= Version(2, 16)) {
        const rtss::AppEntry* e = AppAt(h->dwLastForegroundApp);
        const DWORD pid = h->dwLastForegroundAppProcessID;
        if (e && pid && e->dwProcessID == pid && (e->dwFlags & rtss::kAppFlagApiMask)) {
            RtssApp a;
            FillApp(*e, a);
            if (a.idleMs <= maxIdleMs) {
                out = std::move(a);
                return true;
            }
        }
    }
    // Older RTSS, or the foreground app is gone or idle: pick the 3D app that rendered most recently.
    bool found = false;
    RtssApp best;
    for (RtssApp& a : List3DApps()) {
        if (a.idleMs > maxIdleMs) continue;
        if (!found || (best.stale && !a.stale) ||
            (best.stale == a.stale && static_cast<LONG>(a.lastUpdate - best.lastUpdate) > 0)) {
            best = std::move(a);
            found = true;
        }
    }
    if (found) out = std::move(best);
    return found;
}

bool RtssReader::FrametimeHistory(DWORD pid, size_t count, std::vector<float>& outMs) const {
    outMs.clear();
    if (!view_ || !pid || !APP_HAS(dwStatFrameTimeBufPos)) return false;
    const DWORD n = Hdr()->dwAppArrSize;
    for (DWORD i = 0; i < n; ++i) {
        const rtss::AppEntry* e = AppAt(i);
        if (!e || e->dwProcessID != pid) continue;
        constexpr size_t kRing = 1024;
        count = std::min(count, kRing);
        const size_t pos = e->dwStatFrameTimeBufPos % kRing;
        outMs.reserve(count);
        for (size_t k = 0; k < count; ++k) {
            const DWORD us = e->dwStatFrameTimeBuf[(pos + kRing - count + k) % kRing];
            if (us) outMs.push_back(us / 1000.0f);
        }
        return true;
    }
    return false;
}
