#include "pmnfo/shell/text_glyph_atlas.h"

#include "pmnfo/shell/offscreen_target.h"

#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace pmnfo {

namespace {

// Atlas bitmaps stay within 4096 px per side (every Direct3D 10+ device supports 8192).
constexpr int max_atlas_px = 4096;
constexpr int slot_rows_per_phase = 4; // 256 slots per phase at 64 columns

std::wstring utf16_of(char32_t cp) {
    std::wstring out;
    if (cp <= 0xFFFF) {
        out.push_back(static_cast<wchar_t>(cp));
    } else {
        const char32_t v = cp - 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 + (v >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
    }
    return out;
}

std::uint64_t entry_key(char32_t cp, int phase) noexcept {
    return (static_cast<std::uint64_t>(cp) << 5U) | static_cast<std::uint64_t>(phase);
}

// D2D snaps the baseline of text to the nearest whole pixel.
float snap(float v) noexcept {
    return std::floor(v + 0.5f);
}

// Baseline of the first line of `format`, measured on a one-character layout.
float measure_baseline(IDWriteFactory* factory, IDWriteTextFormat* format) {
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(L"M", 1, format, 1000.0f, 1000.0f, layout.put())) ||
        !layout) {
        return -1.0f;
    }
    DWRITE_LINE_METRICS lm{};
    UINT32 count = 0;
    if (FAILED(layout->GetLineMetrics(&lm, 1, &count)) || count < 1) {
        return -1.0f;
    }
    return lm.baseline;
}

} // namespace

bool TextGlyphAtlas::supported_phases(int phases) noexcept {
    return phases == 1 || phases == 4 || phases == 8 || phases == 16;
}

int TextGlyphAtlas::resolve_phases(int requested, D2D1_TEXT_ANTIALIAS_MODE mode) noexcept {
    if (supported_phases(requested)) {
        return requested;
    }
    return mode == D2D1_TEXT_ANTIALIAS_MODE_ALIASED ? 1 : 8;
}

bool TextGlyphAtlas::prepare(ID2D1RenderTarget* owner, const Params& params) {
    if (owner == nullptr || params.factory == nullptr || params.format == nullptr ||
        params.advance < 1.0f || params.row_h < 1) {
        return false;
    }
    if (owner_ == owner && format_.get() == params.format && params_.font_key == params.font_key &&
        params_.advance == params.advance && params_.row_h == params.row_h &&
        params_.mode == params.mode && params_.phases == params.phases) {
        return !failed_;
    }
    discard();
    owner_ = owner;
    params_ = params;
    params.factory->AddRef();
    factory_ = ComPtr<IDWriteFactory>(params.factory);
    params.format->AddRef();
    format_ = ComPtr<IDWriteTextFormat>(params.format);
    cell_ = static_cast<int>(std::ceil(params.advance));
    slot_w_ = 3 * cell_ + 2;
    pad_y_ = params.row_h / 2;
    slot_h_ = 2 * params.row_h;
    baseline_ = measure_baseline(params.factory, params.format);
    ligatures_ = !font_draws_per_character(params.format, params.advance, params.mode);
    calibrate(); // sets phases_, which sizes the atlas rows
    failed_ = baseline_ < 0.0f || !create_targets(owner);
    return !failed_;
}

bool TextGlyphAtlas::create_targets(ID2D1RenderTarget* owner) {
    const int cell_w = slot_w_ + 2 * gutter;
    const int cell_h = slot_h_ + 2 * gutter;
    cols_ = std::clamp(max_atlas_px / cell_w, 1, 64);
    const int rows = std::clamp(max_atlas_px / cell_h, 1, slot_rows_per_phase * phases_);
    capacity_ = cols_ * rows;
    const D2D1_PIXEL_FORMAT pf =
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    // No initial data: every slot is fully overwritten (gutters included) before it is drawn.
    const D2D1_SIZE_U size =
        D2D1::SizeU(static_cast<UINT32>(cell_w * cols_), static_cast<UINT32>(cell_h * rows));
    if (FAILED(owner->CreateBitmap(size, nullptr, 0, D2D1::BitmapProperties(pf), bitmap_.put())) ||
        !bitmap_) {
        return false;
    }
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    owner->GetDpi(&dpi_x, &dpi_y);
    const D2D1_SIZE_U px = D2D1::SizeU(static_cast<UINT32>(cell_w), static_cast<UINT32>(cell_h));
    const D2D1_SIZE_F dips = D2D1::SizeF(static_cast<float>(cell_w) * 96.0f / dpi_x,
                                         static_cast<float>(cell_h) * 96.0f / dpi_y);
    if (FAILED(owner->CreateCompatibleRenderTarget(
            &dips, &px, &pf, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, scratch_.put())) ||
        !scratch_ ||
        FAILED(
            scratch_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), white_.put()))) {
        return false;
    }
    scratch_->SetTextAntialiasMode(params_.mode);
    return true;
}

void TextGlyphAtlas::discard() noexcept {
    bitmap_.reset();
    scratch_.reset();
    white_.reset();
    factory_.reset();
    format_.reset();
    owner_ = nullptr;
    params_ = Params{};
    used_ = 0;
    capacity_ = 0;
    failed_ = false;
    ligatures_ = false;
    entries_.clear();
    usable_.clear();
    probe_.reset();
    probe_failed_ = false;
    masks_.clear();
    splits_.clear();
    table_.reset();
    calibration_.clear();
}

// A character whose advance differs from the font's would move the rest of a DrawText line.
bool TextGlyphAtlas::char_usable(char32_t cp) {
    const auto it = usable_.find(cp);
    if (it != usable_.end()) {
        return it->second;
    }
    const std::wstring text = utf16_of(cp);
    ComPtr<IDWriteTextLayout> layout;
    DWRITE_TEXT_METRICS tm{};
    const bool ok = SUCCEEDED(factory_->CreateTextLayout(text.c_str(),
                                                         static_cast<UINT32>(text.size()),
                                                         format_.get(),
                                                         10000.0f,
                                                         1000.0f,
                                                         layout.put())) &&
                    layout && SUCCEEDED(layout->GetMetrics(&tm)) &&
                    std::fabs(tm.widthIncludingTrailingWhitespace - params_.advance) <= 0.02f;
    usable_.emplace(cp, ok);
    return ok;
}

bool TextGlyphAtlas::line_usable(const std::u32string& line) {
    if (failed_ || !bitmap_ || ligatures_) {
        return false;
    }
    return std::all_of(line.begin(), line.end(), [this](char32_t cp) { return char_usable(cp); });
}

D2D1_RECT_F TextGlyphAtlas::slot_rect(int slot) const noexcept {
    const int cell_w = slot_w_ + 2 * gutter;
    const int cell_h = slot_h_ + 2 * gutter;
    const float x = static_cast<float>((slot % cols_) * cell_w);
    const float y = static_cast<float>((slot / cols_) * cell_h);
    return D2D1::RectF(x, y, x + static_cast<float>(cell_w), y + static_cast<float>(cell_h));
}

// Draws `cp` white at the slot's glyph origin (gutter + one cell, gutter + pad rows) plus the
// phase, and copies the whole padded scratch target into the slot.
bool TextGlyphAtlas::rasterise(char32_t cp, int phase, int slot) {
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    scratch_->GetDpi(&dpi_x, &dpi_y);
    const float to_dip_x = 96.0f / dpi_x;
    const float to_dip_y = 96.0f / dpi_y;
    const float ox = static_cast<float>(gutter + cell_) + phase_offset(phase);
    const float oy = static_cast<float>(gutter + pad_y_);
    const std::wstring text = utf16_of(cp);
    const D2D1_RECT_F box = D2D1::RectF(ox * to_dip_x,
                                        oy * to_dip_y,
                                        (ox + 2.0f * params_.advance) * to_dip_x,
                                        (oy + static_cast<float>(params_.row_h)) * to_dip_y);
    scratch_->BeginDraw();
    scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
    scratch_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    scratch_->DrawText(text.c_str(),
                       static_cast<UINT32>(text.size()),
                       format_.get(),
                       box,
                       white_.get(),
                       D2D1_DRAW_TEXT_OPTIONS_NONE,
                       DWRITE_MEASURING_MODE_NATURAL);
    ComPtr<ID2D1Bitmap> src;
    if (FAILED(scratch_->EndDraw()) || FAILED(scratch_->GetBitmap(src.put())) || !src) {
        return false;
    }
    const D2D1_RECT_F r = slot_rect(slot);
    const D2D1_POINT_2U dst =
        D2D1::Point2U(static_cast<UINT32>(r.left), static_cast<UINT32>(r.top));
    const D2D1_RECT_U whole = D2D1::RectU(
        0, 0, static_cast<UINT32>(slot_w_ + 2 * gutter), static_cast<UINT32>(slot_h_ + 2 * gutter));
    return SUCCEEDED(bitmap_->CopyFromBitmap(&dst, src.get(), &whole));
}

int TextGlyphAtlas::find_or_add(char32_t cp, int phase) {
    const std::uint64_t key = entry_key(cp, phase);
    const auto it = entries_.find(key);
    if (it != entries_.end()) {
        return it->second;
    }
    int slot = -1;
    if (used_ < capacity_ && rasterise(cp, phase, used_)) {
        slot = used_++;
        ++rasterised_;
    }
    entries_.emplace(key, slot);
    return slot;
}

void TextGlyphAtlas::draw_slot(ID2D1RenderTarget* target,
                               ID2D1Brush* brush,
                               int slot,
                               float x,
                               float y,
                               float cut_left,
                               float cut_right) {
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    D2D1_RECT_F src = slot_rect(slot);
    const float w = src.right - src.left;
    const float left = std::clamp(cut_left, 0.0f, w);
    const float right = std::clamp(w - cut_right, left, w);
    if (right <= left) {
        return;
    }
    src.right = src.left + right;
    src.left += left;
    const float to_dip_x = 96.0f / dpi_x;
    const D2D1_RECT_F dst = D2D1::RectF(
        x + left * to_dip_x, y, x + right * to_dip_x, y + (src.bottom - src.top) * 96.0f / dpi_y);
    const D2D1_ANTIALIAS_MODE prev = target->GetAntialiasMode();
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED); // required by FillOpacityMask
    target->FillOpacityMask(bitmap_.get(), brush, D2D1_OPACITY_MASK_CONTENT_TEXT_NATURAL, dst, src);
    target->SetAntialiasMode(prev);
}

float TextGlyphAtlas::snapped_origin(float dev_x, int& phase) const noexcept {
    float whole_x = std::floor(dev_x);
    if (table_) {
        int step = 0;
        phase_for_fraction(*table_, dev_x - whole_x, phase, step);
        return whole_x + static_cast<float>(step);
    }
    phase = static_cast<int>(std::lround((dev_x - whole_x) * static_cast<float>(phases_)));
    if (phase == phases_) {
        phase = 0;
        whole_x += 1.0f;
    }
    return whole_x;
}

bool TextGlyphAtlas::draw(
    ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy) {
    return draw(target, brush, cp, gx, gy, CellClip{});
}

bool TextGlyphAtlas::draw(ID2D1RenderTarget* target,
                          ID2D1Brush* brush,
                          char32_t cp,
                          float gx,
                          float gy,
                          const CellClip& clip) {
    if (failed_ || !bitmap_ || target == nullptr || brush == nullptr || !char_usable(cp)) {
        return false;
    }
    D2D1_MATRIX_3X2_F m{};
    target->GetTransform(&m);
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    const float sx = dpi_x / 96.0f;
    const float sy = dpi_y / 96.0f;
    const bool scaled = m._11 != 1.0f || m._22 != 1.0f || m._12 != 0.0f || m._21 != 0.0f;
    // Device pixel position of the layout box; scaled glow copies use phase 0 and resample.
    const float dev_x = scaled ? gx * sx : (gx + m._31) * sx;
    const float dev_y = scaled ? gy * sy : (gy + m._32) * sy;
    int phase = 0;
    const float whole_x = snapped_origin(dev_x, phase);
    const int slot = find_or_add(cp, scaled ? 0 : phase);
    if (slot < 0) {
        return false;
    }
    // Slot origin in device pixels: the glyph origin sits one cell and the gutter right of it,
    // and the snapped baselines of the scratch and the screen must coincide.
    const float slot_x = whole_x - static_cast<float>(gutter + cell_);
    const float oy = static_cast<float>(gutter + pad_y_);
    const float slot_y = snap(dev_y + baseline_ * sy) - snap(oy + baseline_ * sy);
    float cut_left = 0.0f;
    float cut_right = 0.0f;
    if (!scaled) {
        clip_cuts(clip, cp, whole_x, slot_x, m, sx, cut_left, cut_right);
    }
    const float x = scaled ? slot_x / sx : slot_x / sx - m._31;
    const float y = scaled ? slot_y / sy : slot_y / sy - m._32;
    draw_slot(target, brush, slot, x, y, cut_left, cut_right);
    ++draws_;
    return true;
}

namespace {

// Software WIC target for the per-character probe.
struct ProbeTarget {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<ID2D1RenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> white;
};

bool create_probe_target(UINT w, UINT h, ProbeTarget& t) {
    return create_wic_factory(t.wic) && create_d2d_factory(t.d2d) &&
           create_wic_target(t.wic.get(),
                             t.d2d.get(),
                             w,
                             h,
                             offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, 96.0f),
                             t.bmp,
                             t.rt) &&
           SUCCEEDED(
               t.rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), t.white.put()));
}

bool read_probe(ProbeTarget& t, UINT w, UINT h, std::vector<std::uint8_t>& out) {
    const WICRect rect = {0, 0, static_cast<INT>(w), static_cast<INT>(h)};
    ComPtr<IWICBitmapLock> lock;
    UINT stride = 0;
    UINT size = 0;
    BYTE* data = nullptr;
    if (FAILED(t.bmp->Lock(&rect, WICBitmapLockRead, lock.put())) || !lock ||
        FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &data)) ||
        data == nullptr || stride < w * 4U || size < stride * (h - 1U) + w * 4U) {
        return false;
    }
    out.assign(static_cast<std::size_t>(w) * 4U * h, 0U);
    for (UINT y = 0; y < h; ++y) {
        std::memcpy(&out[static_cast<std::size_t>(y) * w * 4U], data + y * stride, w * 4U);
    }
    return true;
}

// Renders `text` whole (per_char false) or one character at a time at multiples of `advance`.
bool render_probe(ProbeTarget& t,
                  IDWriteTextFormat* format,
                  const std::wstring& text,
                  float advance,
                  bool per_char,
                  UINT w,
                  UINT h,
                  std::vector<std::uint8_t>& out) {
    t.rt->BeginDraw();
    t.rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    const float row = static_cast<float>(h);
    if (per_char) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            const float x = 4.0f + static_cast<float>(i) * advance;
            t.rt->DrawText(&text[i],
                           1,
                           format,
                           D2D1::RectF(x, 0.0f, x + 4.0f * advance, row),
                           t.white.get(),
                           D2D1_DRAW_TEXT_OPTIONS_NONE,
                           DWRITE_MEASURING_MODE_NATURAL);
        }
    } else {
        t.rt->DrawText(text.c_str(),
                       static_cast<UINT32>(text.size()),
                       format,
                       D2D1::RectF(4.0f, 0.0f, static_cast<float>(w), row),
                       t.white.get(),
                       D2D1_DRAW_TEXT_OPTIONS_NONE,
                       DWRITE_MEASURING_MODE_NATURAL);
    }
    return SUCCEEDED(t.rt->EndDraw()) && read_probe(t, w, h, out);
}

// Whole and per-character renders match: a ligature, kerning or a fallback font moves or
// replaces glyphs (differences near 255); overlapping neighbours ("##") only blend their shared
// edge pixels twice (a few levels), which is not a reason to draw whole lines.
bool same_glyphs(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])) > 32) {
            return false;
        }
    }
    return true;
}

} // namespace

bool font_draws_per_character(IDWriteTextFormat* format,
                              float advance,
                              D2D1_TEXT_ANTIALIAS_MODE mode) {
    // Common programming ligatures and kerning pairs, each tested on its own (ASCII only:
    // characters the font lacks are drawn by a fallback font and are caught by the advance
    // check instead).
    static constexpr std::array<const wchar_t*, 24> probes = {
        L"==", L"->", L"--", L"<=", L">=", L"!=", L"::", L"=>", L"<-", L"www", L"/*", L"&&",
        L"||", L"++", L"..", L"fi", L"fl", L"##", L"__", L"~~", L"<>", L"|>",  L"AV", L"To"};
    if (format == nullptr || advance < 1.0f) {
        return false;
    }
    const UINT w = static_cast<UINT>(std::ceil(advance * 8.0f));
    const UINT h = static_cast<UINT>(std::ceil(format->GetFontSize() * 2.0f)) + 4U;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ProbeTarget t;
    bool same = create_probe_target(w, h, t);
    if (same) {
        t.rt->SetTextAntialiasMode(mode);
        std::vector<std::uint8_t> whole;
        std::vector<std::uint8_t> split;
        for (const wchar_t* text : probes) {
            same = same && render_probe(t, format, text, advance, false, w, h, whole) &&
                   render_probe(t, format, text, advance, true, w, h, split) &&
                   same_glyphs(whole, split);
        }
    }
    t = ProbeTarget{};
    if (SUCCEEDED(co)) {
        CoUninitialize();
    }
    return same;
}

struct TextGlyphAtlas::InkProbe {
    HRESULT co = E_FAIL;
    ProbeTarget target;
    UINT width = 0;
    UINT height = 0;

    InkProbe() = default;
    InkProbe(const InkProbe&) = delete;
    InkProbe& operator=(const InkProbe&) = delete;
    ~InkProbe() {
        target = ProbeTarget{};
        if (SUCCEEDED(co)) {
            CoUninitialize();
        }
    }
};

bool TextGlyphAtlas::ensure_probe() {
    if (probe_ || probe_failed_) {
        return probe_ != nullptr;
    }
    auto probe = std::make_shared<InkProbe>();
    probe->co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    probe->width = static_cast<UINT>(slot_w_ + 2 * gutter);
    probe->height = static_cast<UINT>(slot_h_ + 2 * gutter);
    if (!create_probe_target(probe->width, probe->height, probe->target)) {
        probe_failed_ = true;
        return false;
    }
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    owner_->GetDpi(&dpi_x, &dpi_y);
    probe->target.rt->SetDpi(dpi_x, dpi_y);
    probe->target.rt->SetTextAntialiasMode(params_.mode);
    probe_ = std::move(probe);
    return true;
}

bool TextGlyphAtlas::probe_render(char32_t cp, float offset, std::vector<std::uint8_t>& bgra) {
    if (!ensure_probe()) {
        return false;
    }
    // Same layout box as rasterise(), so rows and the origin match the slot.
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    probe_->target.rt->GetDpi(&dpi_x, &dpi_y);
    const float ox = static_cast<float>(gutter + cell_) + offset;
    const float oy = static_cast<float>(gutter + pad_y_);
    const std::wstring text = utf16_of(cp);
    const D2D1_RECT_F box = D2D1::RectF(ox * 96.0f / dpi_x,
                                        oy * 96.0f / dpi_y,
                                        (ox + 2.0f * params_.advance) * 96.0f / dpi_x,
                                        (oy + static_cast<float>(params_.row_h)) * 96.0f / dpi_y);
    ProbeTarget& t = probe_->target;
    t.rt->BeginDraw();
    t.rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    t.rt->DrawText(text.c_str(),
                   static_cast<UINT32>(text.size()),
                   format_.get(),
                   box,
                   t.white.get(),
                   D2D1_DRAW_TEXT_OPTIONS_NONE,
                   DWRITE_MEASURING_MODE_NATURAL);
    return SUCCEEDED(t.rt->EndDraw()) && read_probe(t, probe_->width, probe_->height, bgra);
}

void TextGlyphAtlas::calibrate() {
    table_.reset();
    if (supported_phases(params_.phases)) {
        phases_ = params_.phases;
        calibration_ = "forced " + std::to_string(phases_);
        return;
    }
    // Renders of a few glyphs with distinct stems at every 1/32 px offset, and one pixel right.
    static constexpr std::array<char32_t, 4> samples = {U'H', U'l', U'I', U'0'};
    std::vector<std::vector<std::uint8_t>> images(calibration_offsets + 1);
    bool ok = true;
    std::vector<std::uint8_t> one;
    for (int k = 0; ok && k <= calibration_offsets; ++k) {
        for (const char32_t cp : samples) {
            ok = ok && probe_render(cp, static_cast<float>(k) / calibration_offsets, one);
            auto& img = images[static_cast<std::size_t>(k)];
            img.insert(img.end(), one.begin(), one.end());
        }
    }
    const std::vector<std::uint8_t> shifted = ok ? images.back() : std::vector<std::uint8_t>{};
    images.pop_back();
    table_ = ok ? classify_phases(images, shifted) : std::nullopt;
    if (!table_) {
        phases_ = resolve_phases(0, params_.mode);
        calibration_ = "fixed " + std::to_string(phases_);
        return;
    }
    phases_ = table_->classes;
    calibration_ = "calibrated " + std::to_string(phases_) + " classes (first offsets/32";
    for (int c = 0; c < phases_; ++c) {
        calibration_ += " " + std::to_string(table_->first_offset[static_cast<std::size_t>(c)]);
    }
    calibration_ += ")";
    for (int k = 0; k < calibration_offsets; ++k) {
        if (table_->next_pixel[static_cast<std::size_t>(k)] != 0U) {
            calibration_ += ", next pixel from " + std::to_string(k) + "/32";
            break;
        }
    }
}

float TextGlyphAtlas::phase_offset(int phase) const noexcept {
    if (table_) {
        return class_offset(*table_, phase);
    }
    return static_cast<float>(phase) / static_cast<float>(phases_);
}

const InkMask* TextGlyphAtlas::ink_mask(char32_t cp) {
    const auto it = masks_.find(cp);
    if (it != masks_.end()) {
        return it->second.ink.empty() ? nullptr : &it->second;
    }
    InkMask& mask = masks_[cp];
    std::vector<std::uint8_t> bgra;
    if (!probe_render(cp, 0.0f, bgra)) {
        return nullptr;
    }
    mask.width = static_cast<int>(probe_->width);
    mask.height = static_cast<int>(probe_->height);
    mask.origin_x = gutter + cell_;
    mask.ink.resize(bgra.size() / 4U);
    for (std::size_t i = 0; i < mask.ink.size(); ++i) {
        mask.ink[i] = bgra[i * 4U + 3U] != 0U ? 1U : 0U; // any coverage counts as ink
    }
    return &mask;
}

std::optional<int> TextGlyphAtlas::pair_split(char32_t a, char32_t b, int gap) {
    constexpr int no_split = std::numeric_limits<int>::min();
    const std::uint64_t key = (static_cast<std::uint64_t>(a) << 29U) |
                              (static_cast<std::uint64_t>(b) << 8U) |
                              static_cast<std::uint64_t>((gap + 128) & 0xFF);
    const auto it = splits_.find(key);
    if (it != splits_.end()) {
        return it->second == no_split ? std::nullopt : std::optional<int>(it->second);
    }
    const InkMask* ma = ink_mask(a);
    const InkMask* mb = ma != nullptr ? ink_mask(b) : nullptr;
    const std::optional<int> split =
        (ma != nullptr && mb != nullptr) ? lossless_split(*ma, *mb, gap) : std::nullopt;
    splits_.emplace(key, split ? *split : no_split);
    return split;
}

void TextGlyphAtlas::clip_cuts(const CellClip& clip,
                               char32_t cp,
                               float origin_x,
                               float slot_x,
                               const D2D1_MATRIX_3X2_F& m,
                               float sx,
                               float& cut_left,
                               float& cut_right) {
    int phase = 0;
    if (clip.prev != 0) {
        const float prev_x = snapped_origin((clip.prev_gx + m._31) * sx, phase);
        const std::optional<int> s = pair_split(clip.prev, cp, static_cast<int>(origin_x - prev_x));
        if (s) {
            cut_left = origin_x + static_cast<float>(*s) - slot_x;
        }
    }
    if (clip.next != 0) {
        const float next_x = snapped_origin((clip.next_gx + m._31) * sx, phase);
        const std::optional<int> s = pair_split(cp, clip.next, static_cast<int>(next_x - origin_x));
        if (s) {
            const float width = static_cast<float>(slot_w_ + 2 * gutter);
            cut_right = width - (next_x + static_cast<float>(*s) - slot_x);
        }
    }
}

} // namespace pmnfo
