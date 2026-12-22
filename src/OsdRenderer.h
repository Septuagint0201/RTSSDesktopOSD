#pragma once
// Lays out an OsdDocument with DirectWrite and draws it with Direct2D into a 32-bit
// premultiplied DIB, ready for UpdateLayeredWindow (per-pixel alpha, no window background).

#include <d2d1.h>
#include <dwrite.h>

#include <unordered_map>
#include <vector>

#include "Common.h"
#include "OsdDocument.h"

struct RenderStyle {
    std::wstring fontFamily = L"Segoe UI";
    float fontPx = 15.f;  // at 100% scale
    int weight = 600;
    bool italic = false;
    float scale = 1.f;  // user scale x monitor DPI / 96
    int effect = 1;     // 0 none, 1 shadow, 2 outline
    uint32_t effectArgb = 0xFF000000;
    uint32_t panelArgb = 0;  // alpha 0 = no panel
    bool grab = false;       // window is movable: draw a frame so it can be grabbed
    int lineSpacingPct = 100;
    bool hardware = false;   // software rasterizer by default: no GPU contention with games

    uint64_t FontKey() const;
    uint64_t Hash() const;
};

class OsdRenderer {
public:
    OsdRenderer() = default;
    OsdRenderer(const OsdRenderer&) = delete;
    OsdRenderer& operator=(const OsdRenderer&) = delete;
    ~OsdRenderer();

    bool Init();
    // Renders into the internal surface. Size() is 0x0 for an empty document.
    bool Draw(const OsdDocument& doc, const RenderStyle& style);
    SIZE Size() const { return size_; }
    HDC Dc() const { return memDc_; }
    // Diagnostics: writes the last frame as int32 width, int32 height, then premultiplied BGRA rows.
    bool DumpRaw(const std::wstring& path) const;

private:
    struct TextEntry {
        ComPtr<IDWriteTextLayout> layout;
        float width = 0, height = 0, baseline = 0;
        uint32_t lastUse = 0;
    };
    struct Placed {
        const TextEntry* text = nullptr;
        int graph = -1;
        float x = 0, y = 0, w = 0, h = 0;
        uint32_t argb = 0;
    };
    struct Segment {
        std::vector<Placed> items;
        float width = 0, asc = 0, desc = 0;
    };

    // DirectWrite's name and properties for the configured font.
    struct Face {
        std::wstring family;
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
        DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
        DWRITE_FONT_STRETCH stretch = DWRITE_FONT_STRETCH_NORMAL;
    };

    void ResolveFace();
    const TextEntry& Text(std::wstring_view s, float sizePx);
    IDWriteTextFormat* Format(int sizeKey);
    bool EnsureTarget(bool hardware);
    bool EnsureSurface(int w, int h);
    void MeasureSegment(const OsdDocument& doc, const OsdLine& line, size_t b, size_t e, Segment& seg);
    void DrawGraph(const OsdGraph& g, const D2D1_RECT_F& r, uint32_t argb);
    void SetBrush(uint32_t argb, float alphaMul = 1.f);

    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1DCRenderTarget> target_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    bool targetHardware_ = false;

    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    void* bits_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    int capW_ = 0, capH_ = 0;
    SIZE size_{0, 0};

    std::unordered_map<int, ComPtr<IDWriteTextFormat>> formats_;
    std::unordered_map<std::wstring, TextEntry> texts_;
    std::wstring locale_;
    Face face_;
    uint64_t fontKey_ = 0;
    uint32_t frame_ = 0;

    RenderStyle style_;
    float base_ = 0, digitW_ = 0, baseAsc_ = 0, baseDesc_ = 0, lineH_ = 0;
};
