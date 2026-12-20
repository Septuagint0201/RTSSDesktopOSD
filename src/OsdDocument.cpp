#include "OsdDocument.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <utility>

#include "RtssReader.h"

namespace {

const wchar_t kDash[] = L"\u2013";

bool IsUtf8WithMultibyte(std::string_view s) {
    bool multibyte = false;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        const int n = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (n < 0 || c == 0xC0 || c == 0xC1 || i + n >= s.size()) return false;
        for (int k = 1; k <= n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        multibyte = true;
        i += n + 1;
    }
    return multibyte;
}

int HexDigit(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

// RTSS colors: RRGGBB or AARRGGBB. An alpha of 00 means "opaque" (as in RTSS profiles).
uint32_t ParseColor(std::wstring_view v, uint32_t fallback) {
    uint32_t c = 0;
    int digits = 0;
    for (wchar_t ch : v) {
        const int d = HexDigit(ch);
        if (d < 0 || ++digits > 8) return fallback;
        c = (c << 4) | static_cast<uint32_t>(d);
    }
    if (digits == 6) return 0xFF000000u | c;
    if (digits == 8) return (c >> 24) ? c : (0xFF000000u | c);
    return fallback;
}

bool ParseInt(std::wstring_view v, int& out) {
    std::wstring s = Trim(v);
    if (s.empty() || s.size() > 12) return false;
    wchar_t* end = nullptr;
    const long r = wcstol(s.c_str(), &end, 10);
    if (end == s.c_str() || *end) return false;
    out = static_cast<int>(r);
    return true;
}

std::wstring FormatNumber(double v) { return std::fabs(v) < 10 ? FormatW(L"%.1f", v) : FormatW(L"%.0f", v); }

std::wstring FormatDuration(double seconds) {
    const long s = static_cast<long>(seconds);
    if (s >= 3600) return FormatW(L"%ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
    return FormatW(L"%ld:%02ld", s / 60, s % 60);
}

// <TIME=fmt>: strftime with a whitelist, since unknown specifiers abort in the CRT.
std::wstring FormatTime(std::wstring_view fmt) {
    static const wchar_t kAllowed[] = L"aAbBcdHIjmMpSUwWxXyYZ%";
    std::wstring safe;
    for (size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != L'%') {
            safe.push_back(fmt[i]);
        } else if (i + 1 < fmt.size() && std::wcschr(kAllowed, fmt[i + 1])) {
            safe.push_back(L'%');
            safe.push_back(fmt[++i]);
        }
    }
    const std::time_t t = std::time(nullptr);
    const std::tm* lt = std::localtime(&t);
    if (!lt || safe.empty()) return {};
    wchar_t buf[128];
    const size_t n = std::wcsftime(buf, 128, safe.c_str(), lt);
    return std::wstring(buf, n);
}

class Parser {
public:
    Parser(OsdDocument& doc, const RtssReader& reader, const MacroSource& macros, const ParseOptions& opt)
        : doc_(doc), reader_(reader), mac_(macros), opt_(opt) {}

    void Slot(const RtssSlot& slot) {
        slot_ = slot.index;
        Reset();
        ++block_;
        if (doc_.lines.empty() || !doc_.lines.back().items.empty()) doc_.lines.emplace_back();
        Line().block = block_;

        const UINT cp = IsUtf8WithMultibyte(slot.text) ? CP_UTF8 : opt_.codepage;
        const std::wstring s = ToWide(slot.text, cp);
        for (size_t i = 0; i < s.size(); ++i) {
            const wchar_t c = s[i];
            if (c == L'\r') continue;
            if (c == L'\n') {
                NewLine();
                continue;
            }
            if (c == L'\t') {
                Flush();
                Push(OsdItemType::Tab);
                continue;
            }
            if (c == L'<') {
                const size_t end = s.find(L'>', i + 1);
                if (end != std::wstring::npos && end - i <= 128) {
                    const std::wstring_view tag(s.data() + i + 1, end - i - 1);
                    if (tag.find_first_of(L"<\n") == std::wstring_view::npos && Tag(tag)) {
                        i = end;
                        continue;
                    }
                }
            }
            if (c < 0x20) continue;
            pending_.push_back(c);
        }
        Flush();
    }

private:
    void Reset() {
        cur_ = OsdStyle{opt_.defaultArgb, 100, false};
        std::fill(std::begin(colorVar_), std::end(colorVar_), opt_.defaultArgb);
        std::fill(std::begin(sizeVar_), std::end(sizeVar_), 100);
        std::fill(std::begin(alignVar_), std::end(alignVar_), 0);
        lastGraph_ = -1;
        pending_.clear();
    }

    OsdLine& Line() { return doc_.lines.back(); }

    void Flush() {
        if (pending_.empty()) return;
        OsdItem it;
        it.type = OsdItemType::Text;
        it.style = cur_;
        it.text = std::move(pending_);
        Line().items.push_back(std::move(it));
        pending_.clear();
    }

    void NewLine() {
        Flush();
        doc_.lines.emplace_back();
        Line().block = block_;
    }

    void Push(OsdItemType type, int field = 0, int graph = -1) {
        OsdItem it;
        it.type = type;
        it.style = cur_;
        it.field = field;
        it.graph = graph;
        Line().items.push_back(std::move(it));
    }

    void ApplySize(int v) {
        Flush();
        cur_.super = v < 0;
        int pct = v < 0 ? -v : v;
        if (pct == 0) pct = 100;
        cur_.sizePct = static_cast<uint16_t>(std::clamp(pct, 10, 400));
    }

    bool Tag(std::wstring_view tag) {
        if (tag.empty()) return false;
        const size_t eq = tag.find(L'=');
        const bool hasValue = eq != std::wstring_view::npos;
        std::wstring name(tag.substr(0, eq));
        for (wchar_t& ch : name)
            if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - 32);
        const std::wstring_view value = hasValue ? tag.substr(eq + 1) : std::wstring_view{};

        if (!hasValue) {
            bool ok = false;
            std::wstring m = Macro(name, ok);
            if (ok) {
                pending_ += m;
                return true;
            }
        } else if (name == L"TIME") {
            pending_ += FormatTime(value);
            return true;
        }
        if (name == L"OBJ") {
            if (hasValue) {
                std::wstring hex = Trim(value);
                wchar_t* end = nullptr;
                const unsigned long off = wcstoul(hex.c_str(), &end, 16);
                if (end != hex.c_str()) Object(static_cast<uint32_t>(off));
            }
            return true;
        }

        size_t k = 0;
        while (k < name.size() && name[k] >= L'A' && name[k] <= L'Z') ++k;
        if (k == 0) return false;
        const std::wstring_view letters(name.data(), k);
        const std::wstring_view digits(name.data() + k, name.size() - k);
        int idx = -1;
        if (!digits.empty()) {
            if (digits.size() > 3) return false;
            for (wchar_t ch : digits)
                if (ch < L'0' || ch > L'9') return false;
            idx = std::stoi(std::wstring(digits));
            if (idx > 255) return true;  // out of range variable: swallow
        }

        if (letters == L"C") {  // color: <C=RRGGBB> <C> <Cn=RRGGBB> <Cn>
            if (idx >= 0 && hasValue) {
                colorVar_[idx] = ParseColor(Trim(value), opt_.defaultArgb);
            } else {
                Flush();
                if (idx >= 0) cur_.argb = colorVar_[idx];
                else if (hasValue) cur_.argb = ParseColor(Trim(value), cur_.argb);
                else cur_.argb = opt_.defaultArgb;
            }
            return true;
        }
        if (letters == L"S") {  // size: <S=pct> (negative = superscript) <S> <Sn=..> <Sn>
            int v = 100;
            if (idx >= 0 && hasValue) {
                if (ParseInt(value, v)) sizeVar_[idx] = v;
            } else if (idx >= 0) {
                ApplySize(sizeVar_[idx]);
            } else if (hasValue) {
                if (ParseInt(value, v)) ApplySize(v);
            } else {
                ApplySize(100);
            }
            return true;
        }
        if (letters == L"A") {  // aligned field: <A=width> ... <A>; width<0 right-aligns
            int v = 0;
            if (idx >= 0 && hasValue) {
                if (ParseInt(value, v)) alignVar_[idx] = v;
            } else if (idx >= 0) {
                Flush();
                Push(OsdItemType::FieldBegin, alignVar_[idx]);
            } else if (hasValue) {
                if (ParseInt(value, v)) {
                    Flush();
                    Push(OsdItemType::FieldBegin, v);
                }
            } else {
                Flush();
                Push(OsdItemType::FieldEnd);
            }
            return true;
        }
        if (letters == L"P" && hasValue) {  // absolute position: <P=x,y>
            const size_t comma = value.find(L',');
            int x = 0, y = 0;
            if (comma != std::wstring_view::npos && ParseInt(value.substr(0, comma), x) &&
                ParseInt(value.substr(comma + 1), y)) {
                Flush();
                if (!Line().items.empty()) doc_.lines.emplace_back();
                Line().block = ++block_;
                Line().positioned = true;
                Line().px = static_cast<float>(x);
                Line().py = static_cast<float>(y);
            }
            return true;
        }
        // Other RTSS / Overlay Editor tags (<B=..>, <FNT=..>, <L0>...) are layout hints
        // that have no meaning on the desktop: swallow them instead of printing them.
        return letters.size() <= 6;
    }

    std::wstring Macro(const std::wstring& n, bool& ok) {
        ok = true;
        const RtssApp* a = mac_.app;
        const bool live = a && !a->stale;
        const bool stats = a && a->haveStats;
        if (n == L"APP" || n == L"API") return a ? RtssApiName(a->api) : kDash;
        if (n == L"ARCH") return a ? std::wstring(a->x64 ? L"x64" : L"x86") + (a->uwp ? L" UWP" : L"") : kDash;
        if (n == L"EXE") return a ? a->name : kDash;
        if (n == L"RES") return a && a->resX && a->resY ? FormatW(L"%lux%lu", a->resX, a->resY) : kDash;
        if (n == L"FR") return live ? FormatW(L"%.0f", a->fps) : kDash;
        if (n == L"FT") return live ? FormatW(L"%.1f", a->frametimeMs) : kDash;
        if (n == L"FRMIN") return stats ? FormatW(L"%.1f", a->frMin) : kDash;
        if (n == L"FRAVG") return stats ? FormatW(L"%.1f", a->frAvg) : kDash;
        if (n == L"FRMAX") return stats ? FormatW(L"%.1f", a->frMax) : kDash;
        if (n == L"FR10L") return a && a->fr1Low > 0 ? FormatW(L"%.1f", a->fr1Low) : kDash;
        if (n == L"FR01L") return a && a->fr01Low > 0 ? FormatW(L"%.1f", a->fr01Low) : kDash;
        if (n == L"FC") return stats ? FormatW(L"%lu", a->statFrames) : kDash;
        if (n == L"BTIME") return stats ? FormatDuration(a->statSeconds) : kDash;
        if (n == L"GRMIN" || n == L"GRMAX") {
            if (lastGraph_ < 0) return kDash;
            const OsdGraph& g = doc_.graphs[static_cast<size_t>(lastGraph_)];
            return FormatNumber(n == L"GRMIN" ? g.vmin : g.vmax);
        }
        ok = false;
        return {};
    }

    void Object(uint32_t offset) {
        std::vector<uint8_t> buf;
        if (!reader_.ReadObject(slot_, offset, buf) || buf.size() < sizeof(rtss::EmbeddedGraph)) return;
        rtss::EmbeddedGraph g;
        std::memcpy(&g, buf.data(), sizeof(g));
        if (g.header.dwSignature != rtss::kGraphSignature) return;

        OsdGraph og;
        og.width = std::clamp<LONG>(g.header.dwWidth, -512, 4096);
        og.height = std::clamp<LONG>(g.header.dwHeight, -64, 2048);
        og.margin = std::clamp<LONG>(g.header.dwMargin, 0, 64);
        og.flags = g.dwFlags;
        og.vmin = g.fltMin;
        og.vmax = g.fltMax;

        const bool frametime = g.dwFlags & rtss::GraphFrametime;
        const bool framerate = g.dwFlags & rtss::GraphFramerate;
        if (frametime || framerate) {
            // RTSS fills these graphs from the hooked game's frame time history.
            const size_t n = g.dwDataCount ? std::min<size_t>(g.dwDataCount, 1024) : 256;
            if (mac_.frametimes) mac_.frametimes(n, og.data);
            if (framerate)
                for (float& v : og.data) v = v > 0 ? 1000.0f / v : 0.0f;
        } else {
            const size_t avail = (buf.size() - sizeof(g)) / sizeof(float);
            const size_t n = std::min<size_t>(g.dwDataCount, avail);
            og.data.resize(n);
            if (n) std::memcpy(og.data.data(), buf.data() + sizeof(g), n * sizeof(float));
        }
        for (float& v : og.data)
            if (!std::isfinite(v)) v = 0;
        if (!std::isfinite(og.vmin)) og.vmin = 0;
        if (!std::isfinite(og.vmax)) og.vmax = 0;
        if ((og.flags & rtss::GraphAutoscale) && !og.data.empty()) {
            const auto mm = std::minmax_element(og.data.begin(), og.data.end());
            og.vmin = *mm.first;
            og.vmax = *mm.second;
        }
        if (og.vmax <= og.vmin) og.vmax = og.vmin + 1;

        Flush();
        doc_.graphs.push_back(std::move(og));
        lastGraph_ = static_cast<int>(doc_.graphs.size() - 1);
        Push(OsdItemType::Graph, 0, lastGraph_);
    }

    OsdDocument& doc_;
    const RtssReader& reader_;
    const MacroSource& mac_;
    const ParseOptions& opt_;
    int slot_ = 0;
    OsdStyle cur_;
    uint32_t colorVar_[256];
    int sizeVar_[256];
    int alignVar_[256];
    std::wstring pending_;
    int lastGraph_ = -1;
    int block_ = 0;
};

}  // namespace

bool OsdDocument::Empty() const {
    for (const OsdLine& l : lines)
        if (!l.items.empty()) return false;
    return true;
}

uint64_t OsdDocument::Hash() const {
    uint64_t h = kHashSeed;
    for (const OsdLine& l : lines) {
        h = HashValue(h, l.block);
        h = HashValue(h, l.positioned);
        h = HashValue(h, l.px);
        h = HashValue(h, l.py);
        h = HashValue(h, l.items.size());
        for (const OsdItem& it : l.items) {
            h = HashValue(h, it.type);
            h = HashValue(h, it.style.argb);
            h = HashValue(h, it.style.sizePct);
            h = HashValue(h, it.style.super);
            h = HashValue(h, it.field);
            h = HashValue(h, it.graph);
            h = HashString(h, it.text);
        }
    }
    for (const OsdGraph& g : graphs) {
        h = HashValue(h, g.width);
        h = HashValue(h, g.height);
        h = HashValue(h, g.margin);
        h = HashValue(h, g.flags);
        h = HashValue(h, g.vmin);
        h = HashValue(h, g.vmax);
        h = HashBytes(h, g.data.data(), g.data.size() * sizeof(float));
    }
    return h;
}

void ParseOsd(const std::vector<const RtssSlot*>& slots, const RtssReader& reader, const MacroSource& macros,
              const ParseOptions& options, OsdDocument& out) {
    out = OsdDocument{};
    Parser parser(out, reader, macros, options);
    for (const RtssSlot* s : slots) parser.Slot(*s);
    while (!out.lines.empty() && out.lines.back().items.empty()) out.lines.pop_back();
}

void SetMessage(OsdDocument& doc, const std::wstring& text, uint32_t argb) {
    doc = OsdDocument{};
    doc.lines.emplace_back();
    OsdItem it;
    it.type = OsdItemType::Text;
    it.style = OsdStyle{argb, 100, false};
    it.text = text;
    doc.lines.back().items.push_back(std::move(it));
}

namespace {

bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

bool IsBlankText(const OsdItem& it) {
    return it.type == OsdItemType::Text && it.text.find_first_not_of(L" \u00A0") == std::wstring::npos;
}

// [begin, end) of the last number in s ("20064", "17.5", "1,024"); begin == npos when there is none.
std::pair<size_t, size_t> LastNumber(const std::wstring& s) {
    size_t e = s.size();
    while (e > 0 && !IsDigit(s[e - 1])) --e;
    if (e == 0) return {std::wstring::npos, 0};
    size_t b = e;
    while (b > 0 && (IsDigit(s[b - 1]) || ((s[b - 1] == L'.' || s[b - 1] == L',') && b > 1 && IsDigit(s[b - 2]))))
        --b;
    return {b, e};
}

// Position of a whole-word "MB" or "GB" in s, npos when there is none.
size_t SizeUnit(const std::wstring& s) {
    for (const wchar_t* u : {L"MB", L"GB"}) {
        for (size_t p = s.find(u); p != std::wstring::npos; p = s.find(u, p + 1)) {
            const bool before = p == 0 || !iswalnum(s[p - 1]);
            const bool after = p + 2 >= s.size() || !iswalnum(s[p + 2]);
            if (before && after) return p;
        }
    }
    return std::wstring::npos;
}

}  // namespace

bool AppendPercentColumn(OsdDocument& doc, std::wstring_view label, const std::wstring& percent) {
    const auto isText = [](const OsdItem& it) { return it.type == OsdItemType::Text; };
    for (OsdLine& line : doc.lines) {
        std::vector<OsdItem>& items = line.items;
        size_t first = 0;
        while (first < items.size() && (!isText(items[first]) || IsBlankText(items[first]))) ++first;
        if (first == items.size() || !EqualsNoCase(Trim(items[first].text), label)) continue;

        // The size column: the last MB/GB unit on the line and the number at or just before it.
        size_t unit = items.size();
        for (size_t i = items.size(); i-- > first + 1;)
            if (isText(items[i]) && SizeUnit(items[i].text) != std::wstring::npos) {
                unit = i;
                break;
            }
        if (unit == items.size()) continue;
        size_t value = unit + 1;
        for (size_t i = unit + 1; i-- > first + 1;)
            if (isText(items[i]) && LastNumber(items[i].text).first != std::wstring::npos) {
                value = i;
                break;
            }
        if (value > unit) continue;
        // Already showing a percentage (a newer Afterburner, or a custom layout): leave it alone.
        if (std::any_of(items.begin() + unit + 1, items.end(),
                        [&](const OsdItem& it) { return isText(it) && it.text.find(L'%') != std::wstring::npos; }))
            return false;

        // Copy the column: its leading spaces and alignment field, the number, the unit and the
        // fields that close after it. Then swap in the percentage.
        size_t start = value;
        while (start > first + 1 && (items[start - 1].type == OsdItemType::FieldBegin || IsBlankText(items[start - 1])))
            --start;
        size_t end = unit + 1;
        while (end < items.size() && items[end].type == OsdItemType::FieldEnd) ++end;

        std::vector<OsdItem> col(items.begin() + static_cast<ptrdiff_t>(start), items.begin() + static_cast<ptrdiff_t>(end));
        OsdItem& num = col[value - start];
        const auto [b, e] = LastNumber(num.text);
        num.text.replace(b, e - b, percent);
        OsdItem& u = col[unit - start];
        u.text.replace(SizeUnit(u.text), 2, L"%");
        const auto firstText = std::find_if(col.begin(), col.end(), isText);
        if (firstText != col.end() && (firstText->text.empty() || firstText->text[0] != L' ')) {
            OsdItem gap;
            gap.type = OsdItemType::Text;
            gap.style = num.style;
            gap.text = L" ";
            col.insert(col.begin(), std::move(gap));
        }
        items.insert(items.end(), std::make_move_iterator(col.begin()), std::make_move_iterator(col.end()));
        return true;
    }
    return false;
}
