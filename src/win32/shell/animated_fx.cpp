#include "pmnfo/shell/animated_fx.h"

#include "pmnfo/shell/theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pmnfo {

namespace {

struct EffectFlag {
    bool Settings::* flag;
    AnimatedEffect effect;
};

constexpr std::array<EffectFlag, animated_effect_count> effect_flags = {{
    {&Settings::fx_gradient_words, AnimatedEffect::gradient_words},
    {&Settings::fx_liquid_dream, AnimatedEffect::liquid_dream},
    {&Settings::fx_summer_flames, AnimatedEffect::summer_flames},
    {&Settings::fx_bad_dreams, AnimatedEffect::bad_dreams},
    {&Settings::fx_hologram_panda, AnimatedEffect::hologram_panda},
    {&Settings::fx_matrix_flow, AnimatedEffect::matrix_flow},
    {&Settings::fx_blooming_spring, AnimatedEffect::blooming_spring},
    {&Settings::fx_rainbow_hearts, AnimatedEffect::rainbow_hearts},
    {&Settings::fx_rolling_chrome, AnimatedEffect::rolling_chrome},
    {&Settings::fx_smooth_ripple, AnimatedEffect::smooth_ripple},
    {&Settings::fx_arcade_nights, AnimatedEffect::arcade_nights},
    {&Settings::fx_ocean_waves, AnimatedEffect::ocean_waves},
}};

constexpr float rebuild_interval_sec = 1.0f / 30.0f;

bool same_grid(const FxTextGrid& a, const FxTextGrid& b) noexcept {
    return a.base_x == b.base_x && a.base_y == b.base_y && a.advance_w == b.advance_w &&
           a.row_h == b.row_h && a.viewport_x == b.viewport_x && a.viewport_y == b.viewport_y &&
           a.viewport_w == b.viewport_w && a.viewport_h == b.viewport_h &&
           a.window_x == b.window_x && a.window_y == b.window_y && a.window_w == b.window_w &&
           a.window_h == b.window_h;
}

D2D1_MATRIX_3X2_F layer_transform(const FxFrame& f) noexcept {
    return D2D1::Matrix3x2F::Scale(f.sample_w, f.sample_h) *
           D2D1::Matrix3x2F::Translation(f.origin_x, f.origin_y);
}

} // namespace

std::optional<AnimatedEffect> active_color_effect(const Settings& settings) noexcept {
    for (const EffectFlag& e : effect_flags) {
        if (is_color_effect(e.effect) && settings.*e.flag) {
            return e.effect;
        }
    }
    return std::nullopt;
}

bool any_animated_effect(const Settings& settings) noexcept {
    return std::any_of(effect_flags.begin(), effect_flags.end(), [&](const EffectFlag& e) {
        return settings.*e.flag;
    });
}

std::optional<FxBackground> effect_page_background(const Settings& settings) noexcept {
    const std::optional<AnimatedEffect> effect = active_color_effect(settings);
    if (!effect.has_value()) {
        return std::nullopt;
    }
    const FxBackground bg = effect_background(*effect);
    return bg.has ? std::optional<FxBackground>(bg) : std::nullopt;
}

void AnimatedFxRenderer::discard() noexcept {
    stripes_.reset();
    stripes_effect_.reset();
    fill_gpu_ = GpuLayer{};
    ghost_gpu_ = GpuLayer{};
    halo_gpu_ = GpuLayer{};
    grain_.reset();
    bg_gpu_ = GpuLayer{};
    owner_ = nullptr;
    last_build_time_ = -1.0f;
}

bool AnimatedFxRenderer::needs_rebuild(const FxTextGrid& grid, float now) const noexcept {
    return last_build_time_ < 0.0f || now < last_build_time_ ||
           now - last_build_time_ >= rebuild_interval_sec || !same_grid(grid, last_grid_);
}

// Sample grid over the viewport plus a margin of 4 columns and 2 text rows on every side, so
// brushes never clamp visibly at the edges; cells are aligned to the document's text cells.
FxFrame AnimatedFxRenderer::make_frame(const FxTextGrid& grid,
                                       int subrows,
                                       int& cols,
                                       int& rows) const noexcept {
    const float adv = std::max(1.0f, grid.advance_w);
    const float row_h = std::max(1.0f, grid.row_h);
    const int first_col = static_cast<int>(std::floor((grid.viewport_x - grid.base_x) / adv)) - 4;
    const int first_line =
        static_cast<int>(std::floor((grid.viewport_y - grid.base_y) / row_h)) - 2;
    cols = static_cast<int>(std::ceil(grid.viewport_w / adv)) + 9;
    rows = (static_cast<int>(std::ceil(grid.viewport_h / row_h)) + 5) * subrows;
    FxFrame f;
    f.time = time_;
    f.viewport_x = grid.viewport_x;
    f.viewport_y = grid.viewport_y;
    f.viewport_w = grid.viewport_w;
    f.viewport_h = grid.viewport_h;
    f.doc_x = grid.base_x;
    f.doc_y = grid.base_y;
    f.window_x = grid.window_x;
    f.window_y = grid.window_y;
    f.origin_x = grid.base_x + static_cast<float>(first_col) * adv;
    f.origin_y = grid.base_y + static_cast<float>(first_line) * row_h;
    f.sample_w = adv;
    f.sample_h = row_h / static_cast<float>(subrows);
    return f;
}

// Glyph occupancy of the grid cells described by `frame` (1 = a non-space character).
void AnimatedFxRenderer::build_glyph_mask(const Document& doc,
                                          const FxFrame& frame,
                                          int cols,
                                          int rows) {
    mask_.assign(static_cast<std::size_t>(cols) * static_cast<std::size_t>(rows), 0U);
    const float row_h = frame.sample_h * 2.0f; // smooth ripple uses two samples per text row
    for (int r = 0; r < rows; ++r) {
        const float y = frame.origin_y + (static_cast<float>(r) + 0.5f) * frame.sample_h;
        const long line = static_cast<long>(std::floor((y - frame.doc_y) / row_h));
        if (line < 0 || static_cast<std::size_t>(line) >= doc.lines.size()) {
            continue;
        }
        const std::u32string& text = doc.lines[static_cast<std::size_t>(line)];
        for (int c = 0; c < cols; ++c) {
            const float x = frame.origin_x + (static_cast<float>(c) + 0.5f) * frame.sample_w;
            const long col = static_cast<long>(std::floor((x - frame.doc_x) / frame.sample_w));
            if (col >= 0 && static_cast<std::size_t>(col) < text.size() &&
                text[static_cast<std::size_t>(col)] != U' ' &&
                text[static_cast<std::size_t>(col)] != U'\t') {
                mask_[static_cast<std::size_t>(r) * static_cast<std::size_t>(cols) +
                      static_cast<std::size_t>(c)] = 1U;
            }
        }
    }
}

bool AnimatedFxRenderer::upload(ID2D1RenderTarget* target,
                                const FxLayer& layer,
                                const FxFrame& frame,
                                GpuLayer& gpu) {
    if (layer.cols <= 0 || layer.rows <= 0) {
        gpu.valid = false;
        return false;
    }
    const UINT32 pitch = static_cast<UINT32>(layer.cols) * 4U;
    if (!gpu.bitmap || gpu.cols != layer.cols || gpu.rows != layer.rows) {
        gpu = GpuLayer{};
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        const D2D1_SIZE_U size =
            D2D1::SizeU(static_cast<UINT32>(layer.cols), static_cast<UINT32>(layer.rows));
        if (FAILED(
                target->CreateBitmap(size, layer.pixels.data(), pitch, props, gpu.bitmap.put())) ||
            !gpu.bitmap) {
            gpu = GpuLayer{};
            return false;
        }
        gpu.cols = layer.cols;
        gpu.rows = layer.rows;
    } else if (FAILED(gpu.bitmap->CopyFromMemory(nullptr, layer.pixels.data(), pitch))) {
        gpu = GpuLayer{};
        return false;
    }
    const D2D1_BITMAP_INTERPOLATION_MODE interp =
        layer.nearest ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                      : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
    if (!gpu.brush &&
        FAILED(target->CreateBitmapBrush(
            gpu.bitmap.get(),
            D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, interp),
            D2D1::BrushProperties(),
            gpu.brush.put()))) {
        gpu = GpuLayer{};
        return false;
    }
    gpu.brush->SetInterpolationMode(interp);
    gpu.brush->SetTransform(layer_transform(frame));
    gpu.frame = frame;
    gpu.valid = true;
    return true;
}

void AnimatedFxRenderer::prepare(ID2D1RenderTarget* target,
                                 const Settings& settings,
                                 const Document& doc,
                                 const FxTextGrid& grid,
                                 float now) {
    const std::optional<AnimatedEffect> active = active_color_effect(settings);
    bad_dreams_ = settings.fx_bad_dreams;
    time_ = now;
    grid_ = grid;
    if (grid_.window_w <= 0.0f || grid_.window_h <= 0.0f) {
        grid_.window_x = grid.viewport_x;
        grid_.window_y = grid.viewport_y;
        grid_.window_w = grid.viewport_w;
        grid_.window_h = grid.viewport_h;
    }
    glitch_ = bad_dreams_ ? glitch_state(now) : GlitchState{};
    if (active == AnimatedEffect::ocean_waves && grid.row_h > 0.0f) {
        // The simulated lines: one above the window's first line to two below its last one (the
        // window is the viewport on screen, the whole image when exporting).
        const long first =
            static_cast<long>(std::floor((grid_.window_y - grid.base_y) / grid.row_h)) - 1;
        const float first_slot =
            (grid.base_y + static_cast<float>(first) * grid.row_h - grid_.window_y) / grid.row_h;
        ocean_.set_view(
            first, static_cast<int>(std::ceil(grid_.window_h / grid.row_h)) + 3, first_slot);
        ocean_.advance_to(now);
    }
    if (target != owner_ || active != effect_) {
        discard();
        owner_ = target;
        effect_ = active;
        glow_ = effect_.has_value() ? glow_passes(*effect_, grid.row_h) : std::vector<FxGlowPass>{};
    }
    if (target == nullptr || !effect_.has_value() || !needs_rebuild(grid, now)) {
        return;
    }
    const AnimatedEffect e = *effect_;
    int cols = 0;
    int rows = 0;
    const FxFrame frame = make_frame(grid_, effect_subrows(e), cols, rows);
    build_fill_layer(e, frame, cols, rows, fill_cpu_);
    upload(target, fill_cpu_, frame, fill_gpu_);
    if (e == AnimatedEffect::summer_flames) {
        build_flame_ghost_layer(frame, cols, rows, ghost_cpu_);
        upload(target, ghost_cpu_, frame, ghost_gpu_);
    }
    halo_gpu_.valid = false;
    if (e == AnimatedEffect::smooth_ripple) {
        build_glyph_mask(doc, frame, cols, rows);
        build_ripple_halo_layer(mask_, cols, rows, fill_cpu_, halo_cpu_);
        upload(target, halo_cpu_, frame, halo_gpu_);
    }
    FxFrame bg_frame = frame;
    if (build_background_layer(e, bg_frame, bg_cpu_)) {
        upload(target, bg_cpu_, bg_frame, bg_gpu_);
    } else {
        bg_gpu_.valid = false;
    }
    last_build_time_ = now;
    last_grid_ = grid;
}

ID2D1Brush* AnimatedFxRenderer::fill_brush() const noexcept {
    return (effect_.has_value() && fill_gpu_.valid) ? fill_gpu_.brush.get() : nullptr;
}

ID2D1Brush* AnimatedFxRenderer::flame_ghost_brush() const noexcept {
    return (effect_ == AnimatedEffect::summer_flames && ghost_gpu_.valid) ? ghost_gpu_.brush.get()
                                                                          : nullptr;
}

D2D1_COLOR_F AnimatedFxRenderer::neon_color() const noexcept {
    const FxColor c = bloom_neon_color(time_);
    return D2D1::ColorF(c.r, c.g, c.b, 1.0f);
}

// One stripe period as a 1 x 16 premultiplied bitmap; the brush transform stretches it to the
// real period and moves it with the document and over time.
bool AnimatedFxRenderer::ensure_stripes(ID2D1RenderTarget* target,
                                        AnimatedEffect stripe_effect,
                                        const FxBackground& bg) {
    if (stripes_ && stripes_effect_ == stripe_effect) {
        return true;
    }
    stripes_.reset();
    std::array<std::uint32_t, 16> px{};
    for (std::size_t i = 0; i < px.size(); ++i) {
        const float phase = 6.2831853f * (static_cast<float>(i) + 0.5f) / 16.0f;
        const float a = std::clamp(bg.stripe_amp * (0.5f + 0.5f * std::sin(phase)), 0.0f, 1.0f);
        const auto ch = [a](float v) {
            return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * a * 255.0f + 0.5f);
        };
        px[i] = (static_cast<std::uint32_t>(a * 255.0f + 0.5f) << 24U) |
                (ch(bg.stripe_rgb.r) << 16U) | (ch(bg.stripe_rgb.g) << 8U) | ch(bg.stripe_rgb.b);
    }
    ComPtr<ID2D1Bitmap> bitmap;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(target->CreateBitmap(D2D1::SizeU(1, 16), px.data(), 4U, props, bitmap.put())) ||
        FAILED(target->CreateBitmapBrush(
            bitmap.get(),
            D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP,
                                        D2D1_EXTEND_MODE_WRAP,
                                        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR),
            stripes_.put()))) {
        stripes_.reset();
        return false;
    }
    stripes_effect_ = stripe_effect;
    return true;
}

void AnimatedFxRenderer::draw_background(ID2D1RenderTarget* target) {
    if (target == nullptr || !effect_.has_value()) {
        return;
    }
    const D2D1_RECT_F area = D2D1::RectF(grid_.viewport_x,
                                         grid_.viewport_y,
                                         grid_.viewport_x + grid_.viewport_w,
                                         grid_.viewport_y + grid_.viewport_h);
    const FxBackground bg = effect_background(*effect_);
    if (background_override_ && bg.has && bg.stripe_amp > 0.0f && bg.stripe_freq > 0.0f &&
        ensure_stripes(target, *effect_, bg)) {
        // sin(freq * y_window + speed * t): one period is 2 pi / freq pixels, shifted by -speed t /
        // freq.
        const float period = 6.2831853f / bg.stripe_freq;
        // Background stripes are fixed to the window: only time moves them, scrolling does not.
        const float anchor = std::floor(area.top);
        const float shift = anchor - bg.stripe_speed * time_ / bg.stripe_freq;
        stripes_->SetTransform(D2D1::Matrix3x2F::Scale(1.0f, period / 16.0f) *
                               D2D1::Matrix3x2F::Translation(0.0f, shift));
        target->FillRectangle(area, stripes_.get());
    }
    for (const GpuLayer* layer : {&bg_gpu_, &halo_gpu_}) {
        if (!layer->valid || !layer->brush) {
            continue;
        }
        const FxFrame& f = layer->frame;
        const D2D1_RECT_F rect =
            D2D1::RectF(f.origin_x,
                        f.origin_y,
                        f.origin_x + static_cast<float>(layer->cols) * f.sample_w,
                        f.origin_y + static_cast<float>(layer->rows) * f.sample_h);
        target->FillRectangle(rect, layer->brush.get());
    }
}

namespace {

// Document-anchored band index (0..15) of a screen y for Bad Dreams flashes.
int glitch_band(const FxTextGrid& grid, float screen_y) noexcept {
    const float band_h = std::max(1.0f, grid.viewport_h / static_cast<float>(GlitchState::bands));
    const int band = static_cast<int>(std::floor((screen_y - grid.base_y) / band_h));
    return ((band % GlitchState::bands) + GlitchState::bands) % GlitchState::bands;
}

constexpr UINT32 grain_size = 256;
constexpr float grain_rate_hz = 12.0f;

// Strong 32-bit avalanche hash (lowbias32): unlike the value-noise lattice hash it shows no
// diagonal or wave-like structure on a dense pixel grid.
std::uint32_t grain_hash(std::uint32_t x) noexcept {
    x ^= x >> 16U;
    x *= 0x7feb352dU;
    x ^= x >> 15U;
    x *= 0x846ca68bU;
    x ^= x >> 16U;
    return x;
}

float grain_unit(std::uint32_t a, std::uint32_t b) noexcept {
    return static_cast<float>(grain_hash(a * 0x9E3779B9U ^ grain_hash(b + 0x632BE5ABU)) >> 8U) /
           16777216.0f;
}

} // namespace

float AnimatedFxRenderer::glitch_line_shift_px(std::size_t line) const noexcept {
    if (!bad_dreams_ || !glitch_.burst) {
        return 0.0f;
    }
    return glitch_line_shift(static_cast<long>(line), time_) * grid_.viewport_w;
}

float AnimatedFxRenderer::glitch_split_px() const noexcept {
    return (bad_dreams_ && glitch_.burst) ? glitch_.split_px : 0.0f;
}

// TV grain: a 256 x 256 tile of light and dark specks (about 18 % of the pixels, 16-31 %
// opacity, premultiplied) from a strong hash. It is drawn after the glyphs, so it lies over the
// text as well.
bool AnimatedFxRenderer::ensure_grain(ID2D1RenderTarget* target) {
    if (grain_) {
        return true;
    }
    std::vector<std::uint32_t> px(static_cast<std::size_t>(grain_size) * grain_size, 0U);
    for (UINT32 y = 0; y < grain_size; ++y) {
        for (UINT32 x = 0; x < grain_size; ++x) {
            const float h = grain_unit(x, y);
            if (h < 0.09f || h > 0.91f) {
                const std::uint32_t a =
                    40U + static_cast<std::uint32_t>(grain_unit(y + 7919U, x) * 40.0f);
                const std::uint32_t c = h > 0.5f ? a : 0U; // light speck or dark speck
                px[static_cast<std::size_t>(y) * grain_size + x] =
                    (a << 24U) | (c << 16U) | (c << 8U) | c;
            }
        }
    }
    ComPtr<ID2D1Bitmap> bitmap;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(target->CreateBitmap(D2D1::SizeU(grain_size, grain_size),
                                    px.data(),
                                    grain_size * 4U,
                                    props,
                                    bitmap.put())) ||
        FAILED(target->CreateBitmapBrush(
            bitmap.get(),
            D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP,
                                        D2D1_EXTEND_MODE_WRAP,
                                        D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR),
            grain_.put()))) {
        grain_.reset();
        return false;
    }
    return true;
}

void AnimatedFxRenderer::draw_bad_dreams_overlay(ID2D1RenderTarget* target) {
    if (!bad_dreams_ || target == nullptr) {
        return;
    }
    const D2D1_RECT_F area = D2D1::RectF(grid_.viewport_x,
                                         grid_.viewport_y,
                                         grid_.viewport_x + grid_.viewport_w,
                                         grid_.viewport_y + grid_.viewport_h);
    if (ensure_grain(target)) {
        // A new random grain position (and mirroring) 12 times per second. The grain is an
        // overlay fixed to the window: scrolling does not move it.
        const auto tick =
            static_cast<std::uint32_t>(std::floor(std::max(0.0f, time_) * grain_rate_hz));
        const float flip_x = (grain_hash(tick * 3U + 1U) & 1U) != 0U ? -1.0f : 1.0f;
        const float flip_y = (grain_hash(tick * 3U + 2U) & 1U) != 0U ? -1.0f : 1.0f;
        const auto size = static_cast<float>(grain_size);
        grain_->SetTransform(D2D1::Matrix3x2F::Scale(flip_x, flip_y) *
                             D2D1::Matrix3x2F::Translation(
                                 std::floor(area.left) + std::floor(grain_unit(tick, 3U) * size),
                                 std::floor(area.top) + std::floor(grain_unit(tick, 5U) * size)));
        target->FillRectangle(area, grain_.get());
    }
    if (!glitch_.burst) {
        return;
    }
    ComPtr<ID2D1SolidColorBrush> flash;
    if (FAILED(target->CreateSolidColorBrush(to_d2d_color(0xFFFFFF, 0.12f), flash.put()))) {
        return;
    }
    const float band_h = grid_.viewport_h / static_cast<float>(GlitchState::bands);
    for (float y = area.top; y < area.bottom; y += band_h) {
        if (glitch_.flash[static_cast<std::size_t>(glitch_band(grid_, y + band_h * 0.5f))]) {
            target->FillRectangle(
                D2D1::RectF(area.left, y, area.right, std::min(area.bottom, y + band_h)),
                flash.get());
        }
    }
}

D2D1_POINT_2F AnimatedFxRenderer::ripple_offset_px(float screen_x, float screen_y) const noexcept {
    if (grid_.viewport_w <= 0.0f || grid_.viewport_h <= 0.0f) {
        return D2D1::Point2F(0.0f, 0.0f);
    }
    // Ocean Waves: the lines are pushed into each other by a wave rolling down the window.
    if (effect_ == AnimatedEffect::ocean_waves) {
        if (grid_.row_h <= 0.0f || grid_.advance_w <= 0.0f) {
            return D2D1::Point2F(0.0f, 0.0f);
        }
        // Each document line is its own mass: its motion scrolls with it.
        const long line = static_cast<long>(std::floor((screen_y - grid_.base_y) / grid_.row_h));
        const long col = static_cast<long>(std::floor((screen_x - grid_.base_x) / grid_.advance_w));
        const OceanGlyphOffset o =
            ocean_glyph_offset(ocean_, screen_x - grid_.window_x, line, std::max(col, 0L));
        return D2D1::Point2F(o.dx_px, o.dy_rows * grid_.row_h);
    }
    // Smooth Ripple keeps its original look: the waves radiate from the centre of the window.
    // The window (the whole image when exporting) is the ripple's unit square.
    const float u = (screen_x - grid_.window_x) / grid_.window_w;
    const float v = 1.0f - (screen_y - grid_.window_y) / grid_.window_h;
    const FxOffset o = ripple_offset(u, v, time_);
    // v grows upward in the shader, screen y grows downward.
    const D2D1_POINT_2F off = D2D1::Point2F(o.du * grid_.window_w, -o.dv * grid_.window_h);
    return off;
}

} // namespace pmnfo
