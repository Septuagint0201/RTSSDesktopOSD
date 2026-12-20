#pragma once
// Turns raw RTSS OSD text (with RTSS formatting tags) into a small, render-ready model.

#include <functional>
#include <vector>

#include "Common.h"

class RtssReader;
struct RtssApp;
struct RtssSlot;

struct OsdStyle {
    uint32_t argb = 0xFFFFFFFF;
    uint16_t sizePct = 100;
    bool super = false;  // negative <S=..>: small text aligned to the top (superscript)
};

enum class OsdItemType : uint8_t { Text, Tab, FieldBegin, FieldEnd, Graph };

struct OsdItem {
    OsdItemType type = OsdItemType::Text;
    OsdStyle style;
    std::wstring text;
    int field = 0;   // FieldBegin: width in characters, <0 right-aligned, >0 left-aligned
    int graph = -1;  // Graph: index into OsdDocument::graphs
};

struct OsdGraph {
    LONG width = 0, height = 0, margin = 0;  // >0 pixels, <0 characters / lines
    DWORD flags = 0;
    float vmin = 0, vmax = 1;
    std::vector<float> data;
};

struct OsdLine {
    std::vector<OsdItem> items;
    int block = 0;            // tab columns are aligned within a block (one OSD slot or <P> group)
    bool positioned = false;  // <P=x,y>
    float px = 0, py = 0;
};

struct OsdDocument {
    std::vector<OsdLine> lines;
    std::vector<OsdGraph> graphs;

    bool Empty() const;
    uint64_t Hash() const;
};

// Values for game-specific macros (<FR>, <FT>, <APP>...) that RTSS normally fills in
// inside the hooked game. `app` may be null when no 3D application is known.
struct MacroSource {
    const RtssApp* app = nullptr;
    std::function<void(size_t count, std::vector<float>& frametimesMs)> frametimes;
};

struct ParseOptions {
    uint32_t defaultArgb = 0xFFFFFFFF;  // color for text without <C> tags
    UINT codepage = 1252;               // RTSS text is ANSI; UTF-8 is auto-detected
};

void ParseOsd(const std::vector<const RtssSlot*>& slots, const RtssReader& reader, const MacroSource& macros,
              const ParseOptions& options, OsdDocument& out);

void SetMessage(OsdDocument& doc, const std::wstring& text, uint32_t argb);

// Adds a percentage column to the first line labelled `label` that shows a value in MB or GB
// (Afterburner's "RAM  20064 MB"). The line's last value column is copied, so the new column has
// the same colors, sizes and alignment fields; its number becomes `percent` and its unit "%".
// Returns false when no such line exists.
bool AppendPercentColumn(OsdDocument& doc, std::wstring_view label, const std::wstring& percent);
