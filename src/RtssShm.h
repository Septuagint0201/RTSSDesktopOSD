#pragma once
// Binary layout of RTSS shared memory "RTSSSharedMemoryV2", declared from the field list
// documented in RTSS SDK\Include\RTSSSharedMemory.h (v2.21). Only what this tool reads is
// declared; every access is still gated on dwVersion and the entry sizes RTSS reports, so
// older/newer RTSS builds are handled safely.

#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace rtss {

constexpr wchar_t kMappingName[] = L"RTSSSharedMemoryV2";
constexpr DWORD kSignature = 0x52545353;       // 'RTSS'
constexpr DWORD kGraphSignature = 0x47523030;  // 'GR00'

constexpr DWORD Version(DWORD major, DWORD minor) { return (major << 16) | minor; }

struct Header {
    DWORD dwSignature;
    DWORD dwVersion;
    DWORD dwAppEntrySize;
    DWORD dwAppArrOffset;
    DWORD dwAppArrSize;
    DWORD dwOSDEntrySize;
    DWORD dwOSDArrOffset;
    DWORD dwOSDArrSize;
    DWORD dwOSDFrame;
    LONG dwBusy;                           // v2.14+: bit 0 set while a client writes
    DWORD dwDesktopVideoCaptureFlags;      // v2.15+
    DWORD dwDesktopVideoCaptureStat[5];
    DWORD dwLastForegroundApp;             // v2.16+
    DWORD dwLastForegroundAppProcessID;
};
static_assert(offsetof(Header, dwBusy) == 36);
static_assert(offsetof(Header, dwLastForegroundApp) == 64);

// OSD slot entry (accessed by offset; the struct is ~300 KB).
constexpr size_t kOsdText = 0, kOsdTextLen = 256;            // legacy text
constexpr size_t kOsdOwner = 256, kOsdOwnerLen = 256;        // owner ID, empty = free slot
constexpr size_t kOsdEx = 512, kOsdExLen = 4096;             // v2.7+  extended text
constexpr size_t kOsdBuffer = 4608, kOsdBufferLen = 262144;  // v2.12+ embedded objects
constexpr size_t kOsdEx2 = 266752, kOsdEx2Len = 32768;       // v2.20+ additional text

constexpr DWORD kAppFlagApiMask = 0x0000FFFF;
constexpr DWORD kAppFlagX64 = 0x00010000;
constexpr DWORD kAppFlagUwp = 0x00020000;

enum Api : DWORD {
    ApiOpenGL = 1, ApiDirectDraw, ApiD3D8, ApiD3D9, ApiD3D9Ex, ApiD3D10, ApiD3D11, ApiD3D12, ApiD3D12Afr, ApiVulkan,
};

struct AppEntry {
    DWORD dwProcessID;
    char szName[MAX_PATH];
    DWORD dwFlags;
    DWORD dwTime0, dwTime1, dwFrames, dwFrameTime;  // framerate = 1000 * frames / (time1 - time0)
    DWORD dwStatFlags, dwStatTime0, dwStatTime1, dwStatFrames, dwStatCount;
    DWORD dwStatFramerateMin, dwStatFramerateAvg, dwStatFramerateMax;  // in 0.1 FPS
    DWORD dwOSDX, dwOSDY, dwOSDPixel, dwOSDColor, dwOSDFrame;
    DWORD dwScreenCaptureFlags;
    char szScreenCapturePath[MAX_PATH];
    DWORD dwOSDBgndColor;                                            // v2.1
    DWORD dwVideoCaptureFlags;                                       // v2.2
    char szVideoCapturePath[MAX_PATH];
    DWORD dwVideoFramerate, dwVideoFramesize, dwVideoFormat, dwVideoQuality, dwVideoCaptureThreads;
    DWORD dwScreenCaptureQuality, dwScreenCaptureThreads;
    DWORD dwAudioCaptureFlags;                                       // v2.3
    DWORD dwVideoCaptureFlagsEx;                                     // v2.4
    DWORD dwAudioCaptureFlags2;                                      // v2.5
    DWORD dwStatFrameTimeMin, dwStatFrameTimeAvg, dwStatFrameTimeMax, dwStatFrameTimeCount;
    DWORD dwStatFrameTimeBuf[1024];                                  // ring buffer, microseconds
    DWORD dwStatFrameTimeBufPos;                                     // next write index
    DWORD dwStatFrameTimeBufFramerate;
    LONGLONG qwAudioCapturePTTEventPush, qwAudioCapturePTTEventRelease;    // v2.6
    LONGLONG qwAudioCapturePTTEventPush2, qwAudioCapturePTTEventRelease2;
    DWORD dwPrerecordSizeLimit, dwPrerecordTimeLimit;                // v2.8
    LONGLONG qwStatTotalTime;                                        // v2.13
    DWORD dwStatFrameTimeLowBuf[1024];
    DWORD dwStatFramerate1Dot0PercentLow, dwStatFramerate0Dot1PercentLow;
    DWORD dw1Dot0PercentLowBufPos, dw0Dot1PercentLowBufPos;          // v2.17
    DWORD dwProcessPerfCountersFlags, dwProcessPerfCountersCount;    // v2.18
    DWORD dwProcessPerfCountersSamplingPeriod, dwProcessPerfCountersSamplingTime, dwProcessPerfCountersTimestamp;
    LONGLONG qwLatencyMarkerPresentTimestamp;                        // v2.19
    DWORD dwResolutionX, dwResolutionY;                              // v2.20
    ULONGLONG qwPresentTimeline[13];                                 // v2.21
    DWORD dwGpuActiveRenderTime, dwGpuFrameTime;
    // arrPerfCounters[] follows; never accessed directly.
};
static_assert(offsetof(AppEntry, dwFlags) == 264);
static_assert(offsetof(AppEntry, dwOSDColor) == 328);
static_assert(offsetof(AppEntry, dwOSDBgndColor) == 600);
static_assert(offsetof(AppEntry, dwStatFrameTimeBuf) == 924);
static_assert(offsetof(AppEntry, dwStatFrameTimeBufPos) == 5020);
static_assert(offsetof(AppEntry, dwStatFramerate1Dot0PercentLow) == 9176);
static_assert(offsetof(AppEntry, dwResolutionX) == 9224);
static_assert(sizeof(AppEntry) == 9344);

#pragma pack(push, 4)
struct EmbeddedObject {
    DWORD dwSignature;
    DWORD dwSize;
    LONG dwWidth;   // >0 pixels, <0 characters
    LONG dwHeight;  // >0 pixels, <0 lines
    LONG dwMargin;
};
struct EmbeddedGraph {
    EmbeddedObject header;
    DWORD dwFlags;
    FLOAT fltMin;
    FLOAT fltMax;
    DWORD dwDataCount;
    // FLOAT fltData[dwDataCount] follows
};
#pragma pack(pop)
static_assert(sizeof(EmbeddedGraph) == 36);

enum GraphFlags : DWORD {
    GraphFilled = 1,
    GraphFramerate = 2,
    GraphFrametime = 4,
    GraphBar = 8,
    GraphBgnd = 16,
    GraphVertical = 32,
    GraphMirrored = 64,
    GraphAutoscale = 128,
};

}  // namespace rtss
