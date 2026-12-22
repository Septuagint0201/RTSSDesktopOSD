#include "OsdRenderer.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "RtssShm.h"

namespace {

D2D1_COLOR_F ToColor(uint32_t argb, float alphaMul) {
    return D2D1_COLOR_F{((argb >> 16) & 0xFF) / 255.f, ((argb >> 8) & 0xFF) / 255.f, (argb & 0xFF) / 255.f,
                        ((argb >> 24) & 0xFF) / 255.f * alphaMul};
}

}  // namespace

uint64_t RenderStyle::FontKey() const {
    uint64_t h = HashString(kHashSeed, fontFamily);
    h = HashValue(h, fontPx);
    h = HashValue(h, weight);
    h = HashValue(h, italic);
    return HashValue(h, scale);
}

uint64_t RenderStyle::Hash() const {
    uint64_t h = FontKey();
    h = HashValue(h, effect);
    h = HashValue(h, effectArgb);
    h = HashValue(h, panelArgb);
    h = HashValue(h, grab);
    h = HashValue(h, lineSpacingPct);
    return HashValue(h, hardware);
}

OsdRenderer::~OsdRenderer() {
    brush_.Reset();
    target_.Reset();
    if (memDc_) {
        if (oldBitmap_) SelectObject(memDc_, oldBitmap_);
        DeleteDC(memDc_);
    }
    if (dib_) DeleteObject(dib_);
}

bool OsdRenderer::Init() {
    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opts,
                                 reinterpret_cast<void**>(d2d_.Put()))))
        return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.Put()))))
        return false;
    wchar_t loc[LOCALE_NAME_MAX_LENGTH] = L"en-us";
    GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH);
    locale_ = loc;
    HDC screen = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    return memDc_ != nullptr;
}

// The Font dialog (or a hand-edited INI) may give a GDI face name such as "Arial Black" or
// "Segoe UI Semibold". DirectWrite files those under the typographic family ("Arial", "Segoe UI")
// with a weight or stretch, and silently falls back to a default font for the GDI name.
void OsdRenderer::ResolveFace() {
    face_ = Face{style_.fontFamily, static_cast<DWRITE_FONT_WEIGHT>(std::clamp(style_.weight, 100, 950)),
                 style_.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL};
    ComPtr<IDWriteFontCollection> fonts;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(dwrite_->GetSystemFontCollection(fonts.Put())) &&
        SUCCEEDED(fonts->FindFamilyName(style_.fontFamily.c_str(), &index, &exists)) && exists)
        return;

    LOGFONTW lf{};
    lf.lfWeight = face_.weight;
    lf.lfItalic = style_.italic ? TRUE : FALSE;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy(lf.lfFaceName, style_.fontFamily.c_str(), LF_FACESIZE - 1);
    ComPtr<IDWriteGdiInterop> gdi;
    ComPtr<IDWriteFont> font;
    ComPtr<IDWriteFontFamily> family;
    ComPtr<IDWriteLocalizedStrings> names;
    if (FAILED(dwrite_->GetGdiInterop(gdi.Put())) || FAILED(gdi->CreateFontFromLOGFONT(&lf, font.Put())) ||
        FAILED(font->GetFontFamily(family.Put())) || FAILED(family->GetFamilyNames(names.Put())))
        return;
    UINT32 name = 0;
    if (FAILED(names->FindLocaleName(L"en-us", &name, &exists)) || !exists) name = 0;
    wchar_t buf[256];
    if (FAILED(names->GetString(name, buf, 256))) return;
    face_ = Face{buf, font->GetWeight(), font->GetStyle(), font->GetStretch()};
}

IDWriteTextFormat* OsdRenderer::Format(int sizeKey) {
    auto it = formats_.find(sizeKey);
    if (it != formats_.end()) return it->second.Get();
    ComPtr<IDWriteTextFormat> f;
    const float size = std::max(1.f, sizeKey / 64.f);
    if (FAILED(dwrite_->CreateTextFormat(face_.family.c_str(), nullptr, face_.weight, face_.style, face_.stretch, size,
                                         locale_.c_str(), f.Put())))
        return nullptr;
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    return (formats_[sizeKey] = std::move(f)).Get();
}

// Text layouts are cached by (text, size): labels and units never change and values repeat,
// so steady-state frames create almost no DirectWrite objects.
const OsdRenderer::TextEntry& OsdRenderer::Text(std::wstring_view s, float sizePx) {
    const int sizeKey = static_cast<int>(std::lround(sizePx * 64));
    std::wstring key;
    key.reserve(s.size() + 8);
    key.append(s);
    key.push_back(L'\x1f');
    key.append(std::to_wstring(sizeKey));
    auto it = texts_.find(key);
    if (it != texts_.end()) {
        it->second.lastUse = frame_;
        return it->second;
    }
    TextEntry e;
    e.lastUse = frame_;
    if (IDWriteTextFormat* f = Format(sizeKey)) {
        if (SUCCEEDED(dwrite_->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), f, 16384.f, 16384.f,
                                                e.layout.Put()))) {
            DWRITE_TEXT_METRICS m{};
            e.layout->GetMetrics(&m);
            e.width = m.widthIncludingTrailingWhitespace;
            e.height = m.height;
            DWRITE_LINE_METRICS lm[2]{};
            UINT32 n = 0;
            e.layout->GetLineMetrics(lm, 2, &n);
            e.baseline = n ? lm[0].baseline : m.height * 0.8f;
        }
    }
    return texts_.emplace(std::move(key), std::move(e)).first->second;
}

bool OsdRenderer::EnsureTarget(bool hardware) {
    if (target_ && targetHardware_ == hardware) return true;
    brush_.Reset();
    target_.Reset();
    D2D1_RENDER_TARGET_PROPERTIES p{};
    p.type = hardware ? D2D1_RENDER_TARGET_TYPE_DEFAULT : D2D1_RENDER_TARGET_TYPE_SOFTWARE;
    p.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    p.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    p.dpiX = p.dpiY = 96.f;  // 1 DIP = 1 pixel; we scale ourselves
    p.usage = D2D1_RENDER_TARGET_USAGE_NONE;
    p.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
    if (FAILED(d2d_->CreateDCRenderTarget(&p, target_.Put()))) return false;
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);  // ClearType needs an opaque target
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const D2D1_COLOR_F white{1, 1, 1, 1};
    if (FAILED(target_->CreateSolidColorBrush(&white, nullptr, brush_.Put()))) {
        target_.Reset();
        return false;
    }
    targetHardware_ = hardware;
    return true;
}

bool OsdRenderer::EnsureSurface(int w, int h) {
    if (dib_ && w <= capW_ && h <= capH_) return true;
    // Grow in 64 px steps; UpdateLayeredWindow can present a sub-rectangle of a larger bitmap.
    const int nw = (std::max(w, capW_) + 63) & ~63;
    const int nh = (std::max(h, capH_) + 63) & ~63;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = nw;
    bi.bmiHeader.biHeight = -nh;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(memDc_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) return false;
    HGDIOBJ prev = SelectObject(memDc_, bmp);
    if (!oldBitmap_) oldBitmap_ = prev;
    if (dib_) DeleteObject(dib_);
    dib_ = bmp;
    bits_ = bits;
    capW_ = nw;
    capH_ = nh;
    return true;
}

bool OsdRenderer::DumpRaw(const std::wstring& path) const {
    if (!bits_ || size_.cx <= 0 || size_.cy <= 0) return false;
    GdiFlush();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const int32_t header[2] = {size_.cx, size_.cy};
    bool ok = WriteFile(f, header, sizeof(header), &written, nullptr) != FALSE;
    for (int y = 0; ok && y < size_.cy; ++y) {
        const auto* row = static_cast<const uint8_t*>(bits_) + static_cast<size_t>(y) * capW_ * 4;
        ok = WriteFile(f, row, static_cast<DWORD>(size_.cx) * 4, &written, nullptr) != FALSE;
    }
    CloseHandle(f);
    return ok;
}

void OsdRenderer::SetBrush(uint32_t argb, float alphaMul) {
    const D2D1_COLOR_F c = ToColor(argb, alphaMul);
    brush_->SetColor(&c);
}

void OsdRenderer::MeasureSegment(const OsdDocument& doc, const OsdLine& line, size_t b, size_t e, Segment& seg) {
    seg.asc = baseAsc_;
    seg.desc = baseDesc_;
    float x = 0;
    bool fieldOpen = false, fieldRight = false;
    float fieldStart = 0, fieldChars = 0, fieldPct = 1;
    bool fieldSized = false;
    size_t fieldFirst = 0;
    auto closeField = [&] {
        if (!fieldOpen) return;
        // Field width is counted in characters of the text inside it: Afterburner opens
        // <A1=5> before switching to 50% size, and " MHz" fits five half-size characters.
        const float fieldWidth = fieldChars * digitW_ * fieldPct;
        const float content = x - fieldStart;
        if (content < fieldWidth) {
            const float pad = fieldWidth - content;
            if (fieldRight)
                for (size_t k = fieldFirst; k < seg.items.size(); ++k) seg.items[k].x += pad;
            x = fieldStart + fieldWidth;
        }
        fieldOpen = false;
    };

    for (size_t i = b; i < e; ++i) {
        const OsdItem& it = line.items[i];
        const float pct = it.style.sizePct / 100.f;
        switch (it.type) {
            case OsdItemType::Text: {
                if (fieldOpen && !fieldSized) {
                    fieldPct = pct;
                    fieldSized = true;
                }
                const TextEntry& t = Text(it.text, base_ * pct);
                Placed p;
                p.text = &t;
                p.x = x;
                p.w = t.width;
                p.h = t.height;
                p.argb = it.style.argb;
                if (it.style.super) {
                    p.y = t.baseline - baseAsc_;  // top-aligned with normal text
                    seg.desc = std::max(seg.desc, t.height - baseAsc_);
                } else {
                    p.y = 0;  // baseline-aligned
                    seg.asc = std::max(seg.asc, t.baseline);
                    seg.desc = std::max(seg.desc, t.height - t.baseline);
                }
                seg.items.push_back(p);
                x += t.width;
                break;
            }
            case OsdItemType::Graph: {
                const OsdGraph& g = doc.graphs[static_cast<size_t>(it.graph)];
                const float gw = g.width > 0 ? g.width * style_.scale : -g.width * digitW_ * pct;
                const float gh = g.height > 0 ? g.height * style_.scale : -g.height * lineH_ * pct;
                const float m = g.margin * style_.scale;
                Placed p;
                p.graph = it.graph;
                p.x = x + m;
                p.w = gw;
                p.h = gh;
                p.argb = it.style.argb;
                p.y = baseDesc_ - m - gh;  // graph bottom sits on the bottom of the line
                seg.asc = std::max(seg.asc, gh + 2 * m - baseDesc_);
                seg.items.push_back(p);
                x += gw + 2 * m;
                break;
            }
            case OsdItemType::FieldBegin:
                closeField();
                fieldOpen = true;
                fieldStart = x;
                fieldChars = static_cast<float>(std::abs(it.field));
                fieldPct = pct;
                fieldSized = false;
                fieldRight = it.field < 0;
                fieldFirst = seg.items.size();
                break;
            case OsdItemType::FieldEnd:
                closeField();
                break;
            case OsdItemType::Tab:
                break;
        }
    }
    closeField();
    seg.width = x;
}

bool OsdRenderer::Draw(const OsdDocument& doc, const RenderStyle& st) {
    if (!d2d_ && !Init()) return false;
    style_ = st;
    const uint64_t fk = st.FontKey();
    if (fk != fontKey_) {
        texts_.clear();
        formats_.clear();
        ResolveFace();
        fontKey_ = fk;
    }
    ++frame_;

    base_ = st.fontPx * st.scale;
    const TextEntry& zero = Text(L"0", base_);
    digitW_ = zero.width;
    baseAsc_ = zero.baseline;
    baseDesc_ = zero.height - zero.baseline;
    lineH_ = zero.height;
    const float lineExtra = lineH_ * (st.lineSpacingPct - 100) / 100.f;
    const float tabGap = digitW_ * 0.5f;

    // 1) Measure: split each line into tab-separated segments.
    struct LineLayout {
        std::vector<Segment> segs;
        std::vector<float> col;  // x of each tab column
        float asc = 0, desc = 0;
        const OsdLine* src = nullptr;
    };
    std::vector<LineLayout> lines(doc.lines.size());
    for (size_t li = 0; li < doc.lines.size(); ++li) {
        const OsdLine& src = doc.lines[li];
        LineLayout& out = lines[li];
        out.src = &src;
        out.asc = baseAsc_;
        out.desc = baseDesc_;
        size_t b = 0;
        for (size_t i = 0; i <= src.items.size(); ++i) {
            if (i < src.items.size() && src.items[i].type != OsdItemType::Tab) continue;
            Segment seg;
            MeasureSegment(doc, src, b, i, seg);
            out.asc = std::max(out.asc, seg.asc);
            out.desc = std::max(out.desc, seg.desc);
            out.segs.push_back(std::move(seg));
            b = i + 1;
        }
    }

    // 2) Tabs become elastic columns, so labels and values line up. Columns are shared only
    //    within a block (one OSD slot or <P> group): slots never push each other around.
    for (size_t start = 0; start < lines.size();) {
        const int blk = lines[start].src->block;
        size_t end = start, maxSegs = 1;
        for (; end < lines.size() && lines[end].src->block == blk; ++end)
            maxSegs = std::max(maxSegs, lines[end].segs.size());
        std::vector<float> col(maxSegs, 0.f);
        for (size_t k = 1; k < maxSegs; ++k) {
            float m = 0;
            for (size_t i = start; i < end; ++i)
                if (lines[i].segs.size() > k) m = std::max(m, col[k - 1] + lines[i].segs[k - 1].width);
            col[k] = m + tabGap;
        }
        for (size_t i = start; i < end; ++i) lines[i].col = col;
        start = end;
    }

    // 3) Place.
    std::vector<Placed> placed;
    float x0 = 0, y = 0;
    float minX = FLT_MAX, minY = FLT_MAX, maxX = -FLT_MAX, maxY = -FLT_MAX;
    auto grow = [&](float l, float t, float r, float b) {
        minX = std::min(minX, l);
        minY = std::min(minY, t);
        maxX = std::max(maxX, r);
        maxY = std::max(maxY, b);
    };
    bool any = false;
    for (const LineLayout& l : lines) {
        if (l.src->positioned) {
            x0 = l.src->px * st.scale;
            y = l.src->py * st.scale;
        }
        const float baseline = std::round(y + l.asc);
        for (size_t k = 0; k < l.segs.size(); ++k) {
            const float sx = x0 + l.col[k];
            for (Placed p : l.segs[k].items) {
                p.x = std::round(sx + p.x);
                p.y = p.text ? std::round(baseline + p.y - p.text->baseline) : baseline + p.y;
                grow(p.x, p.y, p.x + p.w, p.y + p.h);
                placed.push_back(p);
                any = true;
            }
        }
        grow(x0, y, x0, y + l.asc + l.desc);
        y += l.asc + l.desc + lineExtra;
    }
    if (!any) {
        size_ = SIZE{0, 0};
        return true;
    }

    float pad = std::ceil(std::max(2.f, 3.f * st.scale));
    if (st.effect) pad += std::ceil(st.scale);
    if ((st.panelArgb >> 24) || st.grab) pad += std::ceil(4.f * st.scale);
    const float offX = std::round(pad - minX), offY = std::round(pad - minY);
    const int W = std::clamp(static_cast<int>(std::ceil(maxX - minX + 2 * pad)), 1, 8192);
    const int H = std::clamp(static_cast<int>(std::ceil(maxY - minY + 2 * pad)), 1, 8192);

    if (!EnsureTarget(st.hardware) || !EnsureSurface(W, H)) return false;
    const RECT rc{0, 0, W, H};
    if (FAILED(target_->BindDC(memDc_, &rc))) {
        target_.Reset();
        return false;
    }

    target_->BeginDraw();
    const D2D1_COLOR_F clear{0, 0, 0, 0};
    target_->Clear(&clear);
    const D2D1_RECT_F full{0.5f, 0.5f, W - 0.5f, H - 0.5f};
    if (st.panelArgb >> 24) {
        const float r = 6.f * st.scale;
        const D2D1_ROUNDED_RECT rr{full, r, r};
        SetBrush(st.panelArgb);
        target_->FillRoundedRectangle(&rr, brush_.Get());
    }
    if (st.grab) {
        // Fully transparent pixels of a layered window do not receive the mouse, so give
        // the whole rectangle some alpha while the window is movable.
        SetBrush(0x58000000);
        target_->FillRectangle(&full, brush_.Get());
        SetBrush(0xE0FFB000);
        target_->DrawRectangle(&full, brush_.Get(), std::max(1.f, std::round(st.scale)), nullptr);
    }

    const float o = std::max(1.f, std::round(st.scale));
    static const float kOutline[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}};
    for (const Placed& p : placed) {
        const float px = p.x + offX, py = p.y + offY;
        if (p.text) {
            if (!p.text->layout) continue;
            IDWriteTextLayout* layout = p.text->layout.Get();
            const float a = ((p.argb >> 24) & 0xFF) / 255.f;
            if (st.effect == 1) {
                SetBrush(st.effectArgb, a * 0.85f);
                target_->DrawTextLayout(D2D1_POINT_2F{px + o, py + o}, layout, brush_.Get());
            } else if (st.effect == 2) {
                SetBrush(st.effectArgb, a);
                for (const auto& d : kOutline)
                    target_->DrawTextLayout(D2D1_POINT_2F{px + d[0] * o, py + d[1] * o}, layout, brush_.Get());
            }
            SetBrush(p.argb);
            target_->DrawTextLayout(D2D1_POINT_2F{px, py}, layout, brush_.Get());
        } else {
            DrawGraph(doc.graphs[static_cast<size_t>(p.graph)], D2D1_RECT_F{px, py, px + p.w, py + p.h}, p.argb);
        }
    }

    const HRESULT hr = target_->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        brush_.Reset();
        target_.Reset();
        return false;
    }
    if (FAILED(hr)) return false;
    size_ = SIZE{W, H};

    if (texts_.size() > 384) {  // values change every tick: drop layouts unused for 16 frames
        for (auto it = texts_.begin(); it != texts_.end();) {
            if (frame_ - it->second.lastUse > 16) it = texts_.erase(it);
            else ++it;
        }
    }
    return true;
}

void OsdRenderer::DrawGraph(const OsdGraph& g, const D2D1_RECT_F& r, uint32_t argb) {
    const float w = r.right - r.left, h = r.bottom - r.top;
    if (w < 1 || h < 1) return;
    if (g.flags & rtss::GraphBgnd) {
        SetBrush(argb, 0.25f);
        target_->FillRectangle(&r, brush_.Get());
    }
    if (g.data.empty()) return;

    const float range = g.vmax - g.vmin;
    auto frac = [&](float v) { return std::clamp((v - g.vmin) / range, 0.f, 1.f); };
    const bool mirrored = g.flags & rtss::GraphMirrored;

    if (g.flags & rtss::GraphBar) {
        const float f = frac(g.data.back());
        if (!(g.flags & rtss::GraphBgnd)) {
            SetBrush(argb, 0.25f);
            target_->FillRectangle(&r, brush_.Get());
        }
        D2D1_RECT_F fr = r;
        if (g.flags & rtss::GraphVertical) fr.top = r.bottom - f * h;
        else fr.right = r.left + f * w;
        SetBrush(argb);
        target_->FillRectangle(&fr, brush_.Get());
        return;
    }

    // At most one point per pixel column, keeping the worst sample of each bucket
    // (highest frame time / lowest framerate) so spikes stay visible.
    auto yOf = [&](float v) { return mirrored ? r.top + frac(v) * h : r.bottom - frac(v) * h; };
    const size_t n = g.data.size();
    const size_t cols = std::max<size_t>(2, static_cast<size_t>(w));
    std::vector<D2D1_POINT_2F> pts;
    if (n <= cols) {
        pts.reserve(n + 1);
        for (size_t i = 0; i < n; ++i)
            pts.push_back(D2D1_POINT_2F{n == 1 ? r.right : r.left + w * i / static_cast<float>(n - 1), yOf(g.data[i])});
    } else {
        pts.reserve(cols);
        const bool lowIsBad = g.flags & rtss::GraphFramerate;
        for (size_t c = 0; c < cols; ++c) {
            const size_t s = c * n / cols;
            const size_t e = std::max(s + 1, (c + 1) * n / cols);
            float v = g.data[s];
            for (size_t i = s + 1; i < e; ++i) v = lowIsBad ? std::min(v, g.data[i]) : std::max(v, g.data[i]);
            pts.push_back(D2D1_POINT_2F{r.left + w * c / static_cast<float>(cols - 1), yOf(v)});
        }
    }
    if (pts.size() == 1) pts.insert(pts.begin(), D2D1_POINT_2F{r.left, pts[0].y});

    ComPtr<ID2D1PathGeometry> geo;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d_->CreatePathGeometry(geo.Put())) || FAILED(geo->Open(sink.Put()))) return;
    const bool filled = g.flags & rtss::GraphFilled;
    const float baseY = mirrored ? r.top : r.bottom;
    if (filled) {
        sink->BeginFigure(D2D1_POINT_2F{pts.front().x, baseY}, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLines(pts.data(), static_cast<UINT32>(pts.size()));
        sink->AddLine(D2D1_POINT_2F{pts.back().x, baseY});
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    } else {
        sink->BeginFigure(pts.front(), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLines(pts.data() + 1, static_cast<UINT32>(pts.size() - 1));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    }
    if (FAILED(sink->Close())) return;
    SetBrush(argb);
    if (filled) target_->FillGeometry(geo.Get(), brush_.Get(), nullptr);
    else target_->DrawGeometry(geo.Get(), brush_.Get(), std::max(1.f, style_.scale), nullptr);
}
