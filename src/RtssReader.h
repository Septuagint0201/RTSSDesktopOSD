#pragma once

#include <vector>

#include "Common.h"
#include "RtssShm.h"

struct RtssSlot {
    int index = 0;      // slot number, needed to resolve <OBJ=...> offsets
    std::string owner;  // e.g. "MSIAfterburner", "HwInfo"
    std::string text;   // raw OSD text with RTSS tags (ANSI or UTF-8)
};

struct RtssApp {
    DWORD pid = 0;
    std::wstring path, name;
    DWORD api = 0;  // rtss::Api, 0 = no 3D API detected
    bool x64 = false, uwp = false;

    double fps = 0, frametimeMs = 0;
    bool stale = true;  // app stopped presenting frames

    bool haveStats = false;
    double frMin = 0, frAvg = 0, frMax = 0, fr1Low = 0, fr01Low = 0;
    DWORD statFrames = 0;
    double statSeconds = 0;
    DWORD resX = 0, resY = 0;
    DWORD lastUpdate = 0;      // dwTime1, for "most recent" ordering
    DWORD idleMs = MAXDWORD;   // since the app last finished a frame-rate period; MAXDWORD = never
};

const wchar_t* RtssApiName(DWORD api);

// Read-only view of RTSS shared memory. Never writes, so it cannot disturb RTSS or its clients.
class RtssReader {
public:
    RtssReader() = default;
    RtssReader(const RtssReader&) = delete;
    RtssReader& operator=(const RtssReader&) = delete;
    ~RtssReader();

    bool Connect();
    void Disconnect();
    bool IsConnected() const { return view_ != nullptr; }
    // Re-checks the signature; disconnects when RTSS has shut down (0xDEAD) or restarted.
    bool Validate();

    enum class SlotResult { Ok, Busy, Unavailable };
    SlotResult ReadSlots(std::vector<RtssSlot>& out);
    bool ReadObject(int slot, uint32_t offset, std::vector<uint8_t>& out) const;

    std::vector<RtssApp> List3DApps() const;
    bool FindApp(DWORD pid, RtssApp& out) const;
    bool FindAppByName(const std::wstring& exeName, RtssApp& out) const;
    // RTSS's last foreground 3D app, else the one that rendered most recently. Apps idle for
    // longer than maxIdleMs are skipped, so a long-closed window does not stand in for a game.
    bool LastForeground3DApp(RtssApp& out, DWORD maxIdleMs = MAXDWORD) const;
    // Last `count` frame times (ms, oldest first) from the app's ring buffer.
    bool FrametimeHistory(DWORD pid, size_t count, std::vector<float>& outMs) const;

private:
    const rtss::Header* Hdr() const { return reinterpret_cast<const rtss::Header*>(view_); }
    const rtss::AppEntry* AppAt(DWORD index) const;
    bool HasAppField(size_t endOffset) const;
    void FillApp(const rtss::AppEntry& e, RtssApp& a) const;
    std::string Str(size_t offset, size_t maxLen) const;

    HANDLE map_ = nullptr;
    const uint8_t* view_ = nullptr;
    size_t size_ = 0;
};
