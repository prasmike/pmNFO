#include "pmnfo/fx_field.h"
#include "pmnfo/fx_field_internal.h"

#include <algorithm>
#include <cmath>

// C++ ports of the text-to-ascii WebGL effect shaders. Each shader mixes a glyph mask `m` with
// procedural colour: the m = 1 colour becomes the fill layer (the text brush), the shaders'
// small mask-offset taps become glyph-shaped glow passes, and Summer Flames' displaced-mask
// term becomes a ghost layer drawn on glyph copies shifted upward.

namespace pmnfo {

namespace {

constexpr float two_pi = 6.2831853f;
constexpr float pi = 3.14159265f;

float clamp01(float v) noexcept {
    return std::clamp(v, 0.0f, 1.0f);
}

float fract(float v) noexcept {
    return v - std::floor(v);
}

float mixf(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

FxColor mix(const FxColor& a, const FxColor& b, float t) noexcept {
    return {mixf(a.r, b.r, t), mixf(a.g, b.g, t), mixf(a.b, b.b, t)};
}

FxColor scale(const FxColor& c, float k) noexcept {
    return {c.r * k, c.g * k, c.b * k};
}

FxColor clamp_color(const FxColor& c) noexcept {
    return {clamp01(c.r), clamp01(c.g), clamp01(c.b)};
}

float smoothstep(float e0, float e1, float x) noexcept {
    const float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

// 0.5 + 0.5 * cos(2π(h + (0, 0.33, 0.67))): the shaders' rainbow palette.
FxColor cosine_palette(float h) noexcept {
    // cos(x + k) = cos x cos k - sin x sin k: one sin/cos pair for all three channels.
    static const float c1 = std::cos(two_pi * 0.33f);
    static const float s1 = std::sin(two_pi * 0.33f);
    static const float c2 = std::cos(two_pi * 0.67f);
    static const float s2 = std::sin(two_pi * 0.67f);
    const float cx = std::cos(two_pi * h);
    const float sx = std::sin(two_pi * h);
    return {0.5f + 0.5f * cx, 0.5f + 0.5f * (cx * c1 - sx * s1), 0.5f + 0.5f * (cx * c2 - sx * s2)};
}

std::uint32_t pack_premultiplied(const FxColor& c, float alpha) noexcept {
    const float a = clamp01(alpha);
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(clamp01(v) * 255.0f + 0.5f);
    };
    return (byte(a) << 24U) | (byte(c.r * a) << 16U) | (byte(c.g * a) << 8U) | byte(c.b * a);
}

// Sample position in document terms: u/v scaled by the viewport (v upward, as in the shaders),
// x/y in document pixels (y downward).
struct SamplePos {
    float u = 0.0f;
    float v = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
};

SamplePos sample_pos(const FxFrame& f, int c, int r) noexcept {
    const float x = f.origin_x + (static_cast<float>(c) + 0.5f) * f.sample_w - f.doc_x;
    const float y = f.origin_y + (static_cast<float>(r) + 0.5f) * f.sample_h - f.doc_y;
    const float w = std::max(1.0f, f.viewport_w);
    const float h = std::max(1.0f, f.viewport_h);
    return {x / w, 1.0f - y / h, x, y};
}

FxColor gradient_words(const SamplePos& p, float t) noexcept {
    static const std::array<FxColor, 3> stops = {FxColor{1.0f, 0.369f, 0.612f},
                                                 FxColor{0.486f, 0.357f, 1.0f},
                                                 FxColor{0.212f, 0.773f, 1.0f}};
    const float s = fract(p.u * 0.9f + p.v * 0.1f - t * 0.15f) * 3.0f;
    const auto i = static_cast<std::size_t>(std::min(2.0f, std::floor(s)));
    return mix(stops[i], stops[(i + 1U) % 3U], smoothstep(0.0f, 1.0f, s - std::floor(s)));
}

FxColor liquid_dream(const SamplePos& p, float t) noexcept {
    const float qx = p.u * 3.0f;
    const float qy = p.v * 2.0f;
    const float tt = t * 0.25f;
    const float n = fx_fbm(qx + fx_fbm(qx + tt, qy + tt), qy + fx_fbm(qx - tt, qy - tt));
    // The reference plasma: deep violet -> pink -> cyan. The violet is a translucent cloud over
    // the pink (at most 40 %), so no glyph sinks below a readable brightness.
    const float cloud = 0.6f * (1.0f - smoothstep(0.2f, 0.6f, n));
    FxColor col = mix({1.0f, 0.2f, 0.6f}, {0.05f, 0.0f, 0.25f}, cloud);
    return mix(col, {0.15f, 0.85f, 1.0f}, smoothstep(0.55f, 0.95f, n));
}

FxColor fire_ramp(float f) noexcept {
    FxColor col{0.0f, 0.0f, 0.0f};
    col = mix(col, {0.7f, 0.05f, 0.0f}, smoothstep(0.05f, 0.35f, f));
    col = mix(col, {1.0f, 0.5f, 0.0f}, smoothstep(0.3f, 0.65f, f));
    return mix(col, {1.0f, 0.95f, 0.6f}, smoothstep(0.62f, 0.95f, f));
}

// Three-octave fbm rescaled to the 5-octave range: finer octaves fall below one grid sample
// (flames use 8 x 4 px samples) and would only cost time.
float fbm3(float x, float y) noexcept {
    const float v = 0.5f * fx_noise(x, y) + 0.25f * fx_noise(x * 2.0f, y * 2.0f) +
                    0.125f * fx_noise(x * 4.0f, y * 4.0f);
    return v * (0.96875f / 0.875f);
}

// fbm(uv.x * 5, uv.y * 6 - t * 1.3) of the shader in document pixels; the pattern rises.
float fire_noise(const SamplePos& p, float t) noexcept {
    return fbm3(p.x / 60.0f, p.y / 30.0f + t * 1.3f);
}

FxColor hologram_panda(const SamplePos& p, float t) noexcept {
    FxColor col{0.01f + 0.04f, 0.03f + 0.9f, 0.05f + 1.0f};
    // Shallow scan modulation: a deep dark band would stripe the glyphs and hurt readability.
    col = scale(col, 0.9f + 0.1f * std::sin(p.y * 0.5f + t * 4.0f));
    const float band = fract(p.v - t * 0.12f);
    const float hi = smoothstep(0.46f, 0.5f, band) * (1.0f - smoothstep(0.5f, 0.54f, band));
    col = {col.r + hi * 0.2f, col.g + hi * 1.2f, col.b + hi * 1.2f};
    return clamp_color(scale(col, 0.96f + 0.04f * std::sin(t * 9.0f)));
}

// Matrix Flow text tint: the window-anchored rain cell at the sample's window position.
FxColor matrix_text(const FxFrame& f, int c, int r) noexcept {
    const float x = f.origin_x + (static_cast<float>(c) + 0.5f) * f.sample_w - f.window_x;
    const float y = f.origin_y + (static_cast<float>(r) + 0.5f) * f.sample_h - f.window_y;
    const float rain = matrix_rain(
        static_cast<int>(std::floor(x / 16.0f)), static_cast<int>(std::floor(y / 12.0f)), f.time);
    return clamp_color({0.66f + rain * 0.3f, 1.0f, 0.78f + rain * 0.2f});
}

FxColor rolling_chrome(const SamplePos& p, float t) noexcept {
    const float b = std::sin((p.u * 1.5f + p.v) * 14.0f + t * 1.5f) * 0.5f + 0.5f;
    // Darkest tone is a light steel grey (the shader's navy-black is unreadable on dark pages).
    FxColor metal = mix({0.55f, 0.6f, 0.7f}, {0.95f, 0.98f, 1.0f}, b);
    const FxColor tint = cosine_palette(b);
    metal = {metal.r + 0.08f * (tint.r * 2.0f - 1.0f),
             metal.g + 0.08f * (tint.g * 2.0f - 1.0f),
             metal.b + 0.08f * (tint.b * 2.0f - 1.0f)};
    return clamp_color(metal);
}

FxColor smooth_ripple(const SamplePos& p, float t) noexcept {
    const float d = std::hypot(p.u - 0.5f, p.v - 0.5f);
    return mix(
        {0.1f, 0.5f, 0.95f}, {0.5f, 0.9f, 1.0f}, 0.5f + 0.5f * std::sin(d * 20.0f - t * 3.0f));
}

FxColor arcade_nights(const SamplePos& p, float t) noexcept {
    // The shader's bottom-pink / top-cyan gradient, repeated every two screen heights.
    const float k = 0.5f + 0.5f * std::cos(pi * (1.0f - p.v));
    const FxColor grad = mix({1.0f, 0.3f, 0.75f}, {0.35f, 0.8f, 1.0f}, k);
    return clamp_color(scale(grad, 0.88f + 0.12f * std::sin(p.y * 0.5f + t)));
}

FxColor blooming_spring(float t) noexcept {
    return mix({1.0f, 1.0f, 1.0f}, bloom_neon_color(t), 0.15f);
}

void prepare_layer(FxLayer& out, int cols, int rows, bool nearest) {
    out.cols = std::max(0, cols);
    out.rows = std::max(0, rows);
    out.nearest = nearest;
    out.pixels.assign(static_cast<std::size_t>(out.cols) * static_cast<std::size_t>(out.rows), 0U);
}

// Effects whose colour varies slowly across the page: odd columns are interpolated.
bool horizontally_smooth(AnimatedEffect e) noexcept {
    switch (e) {
    case AnimatedEffect::gradient_words:
    case AnimatedEffect::liquid_dream:
    case AnimatedEffect::summer_flames:
    case AnimatedEffect::rainbow_hearts:
    case AnimatedEffect::rolling_chrome:
    case AnimatedEffect::smooth_ripple:
    case AnimatedEffect::ocean_waves:
        return true;
    default:
        return false;
    }
}

// One row of fill colours; Hologram/Arcade depend only on the row, smooth effects are computed
// on even columns and interpolated in between.
void fill_row(
    AnimatedEffect effect, const FxFrame& frame, int cols, int r, std::vector<FxColor>& row) {
    if (effect == AnimatedEffect::hologram_panda || effect == AnimatedEffect::arcade_nights) {
        row.assign(static_cast<std::size_t>(cols), effect_fill_color(effect, frame, 0, r));
        return;
    }
    const int step = horizontally_smooth(effect) ? 2 : 1;
    for (int c = 0; c < cols; c += step) {
        row[static_cast<std::size_t>(c)] = effect_fill_color(effect, frame, c, r);
    }
    if (step == 2) {
        for (int c = 1; c < cols; c += 2) {
            const FxColor& a = row[static_cast<std::size_t>(c - 1)];
            row[static_cast<std::size_t>(c)] =
                (c + 1 < cols) ? mix(a, row[static_cast<std::size_t>(c + 1)], 0.5f) : a;
        }
    }
}

} // namespace

FxBackground effect_background(AnimatedEffect effect) noexcept {
    FxBackground b;
    b.has = true;
    switch (effect) {
    case AnimatedEffect::gradient_words:
        b.color = {0.039f, 0.027f, 0.071f}; // #0a0712
        break;
    case AnimatedEffect::arcade_nights:
        // Vapor: col *= 0.88 + 0.12 sin(y * 0.5 + t) over the purple base -> dark stripes.
        b.color = {0.12f, 0.02f, 0.18f};
        b.stripe_amp = 0.24f;
        b.stripe_freq = 0.5f;
        b.stripe_speed = 1.0f;
        b.stripe_rgb = {0.0f, 0.0f, 0.0f};
        break;
    case AnimatedEffect::hologram_panda:
        // Hologram: dark teal base with the moving scan modulation (0.7 + 0.3 sin(y * 0.5 - 4t)).
        b.color = {0.01f, 0.03f, 0.05f};
        b.stripe_amp = 0.08f;
        b.stripe_freq = 0.5f;
        b.stripe_speed = -4.0f;
        b.stripe_rgb = {0.1f, 0.9f, 1.0f};
        break;
    case AnimatedEffect::liquid_dream:
        b.color = {0.02f, 0.02f, 0.06f};
        break;
    case AnimatedEffect::matrix_flow:
        b.color = {0.0f, 0.03f, 0.0f};
        break;
    case AnimatedEffect::rolling_chrome:
        b.color = {0.03f, 0.03f, 0.05f};
        break;
    default:
        b.has = false;
        break;
    }
    return b;
}

bool is_color_effect(AnimatedEffect effect) noexcept {
    return effect != AnimatedEffect::bad_dreams;
}

float fx_hash(int x, int y) noexcept {
    std::uint32_t h =
        static_cast<std::uint32_t>(x) * 374761393U + static_cast<std::uint32_t>(y) * 668265263U;
    h = (h ^ (h >> 13U)) * 1274126177U;
    h ^= h >> 16U;
    return static_cast<float>(h & 0xFFFFFFU) / 16777216.0f;
}

float fx_noise(float x, float y) noexcept {
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const int ix = static_cast<int>(fx);
    const int iy = static_cast<int>(fy);
    float tx = x - fx;
    float ty = y - fy;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    const float a = fx_hash(ix, iy);
    const float b = fx_hash(ix + 1, iy);
    const float c = fx_hash(ix, iy + 1);
    const float d = fx_hash(ix + 1, iy + 1);
    return mixf(mixf(a, b, tx), mixf(c, d, tx), ty);
}

float fx_fbm(float x, float y) noexcept {
    float v = 0.0f;
    float a = 0.5f;
    for (int i = 0; i < 5; ++i) {
        v += a * fx_noise(x, y);
        x *= 2.0f;
        y *= 2.0f;
        a *= 0.5f;
    }
    return v;
}

int effect_subrows(AnimatedEffect effect) noexcept {
    switch (effect) {
    case AnimatedEffect::hologram_panda:
    case AnimatedEffect::arcade_nights:
        return 8; // ~2 px rows: the 12.5 px scan wave must not alias while scrolling
    case AnimatedEffect::summer_flames:
        return 4; // flame tongues need ~4 px rows
    default:
        return 2;
    }
}

FxColor effect_fill_color(AnimatedEffect effect, const FxFrame& frame, int c, int r) noexcept {
    const SamplePos p = sample_pos(frame, c, r);
    const float t = frame.time;
    switch (effect) {
    case AnimatedEffect::gradient_words:
        return gradient_words(p, t);
    case AnimatedEffect::liquid_dream:
        return liquid_dream(p, t);
    case AnimatedEffect::summer_flames:
        return fire_ramp(clamp01(0.6f + 0.7f * fire_noise(p, t)));
    case AnimatedEffect::hologram_panda:
        return hologram_panda(p, t);
    case AnimatedEffect::matrix_flow:
        return matrix_text(frame, c, r);
    case AnimatedEffect::blooming_spring:
        return blooming_spring(t);
    case AnimatedEffect::rainbow_hearts:
        return cosine_palette(fract(p.u * 0.8f + p.v * 0.2f + t * 0.2f));
    case AnimatedEffect::rolling_chrome:
        return rolling_chrome(p, t);
    case AnimatedEffect::smooth_ripple: {
        // The original Smooth Ripple is centred on the window, not anchored to the document.
        SamplePos screen = p;
        const float x = frame.origin_x + (static_cast<float>(c) + 0.5f) * frame.sample_w;
        const float y = frame.origin_y + (static_cast<float>(r) + 0.5f) * frame.sample_h;
        screen.u = (x - frame.viewport_x) / std::max(1.0f, frame.viewport_w);
        screen.v = 1.0f - (y - frame.viewport_y) / std::max(1.0f, frame.viewport_h);
        return smooth_ripple(screen, t);
    }
    case AnimatedEffect::arcade_nights:
        return arcade_nights(p, t);
    case AnimatedEffect::ocean_waves:
        return smooth_ripple(p, t); // document-anchored water colours
    case AnimatedEffect::bad_dreams:
    default:
        return {1.0f, 1.0f, 1.0f};
    }
}

void detail::build_fill_layer_generic(
    AnimatedEffect effect, const FxFrame& frame, int cols, int rows, FxLayer& out) {
    prepare_layer(out, cols, rows, false);
    std::vector<FxColor> row(static_cast<std::size_t>(out.cols));
    for (int r = 0; r < out.rows; ++r) {
        fill_row(effect, frame, out.cols, r, row);
        const auto base = static_cast<std::size_t>(r) * static_cast<std::size_t>(out.cols);
        for (int c = 0; c < out.cols; ++c) {
            out.pixels[base + static_cast<std::size_t>(c)] =
                pack_premultiplied(row[static_cast<std::size_t>(c)], 1.0f);
        }
    }
}

void detail::build_flame_ghost_layer_reference(const FxFrame& frame,
                                               int cols,
                                               int rows,
                                               FxLayer& out) {
    prepare_layer(out, cols, rows, false);
    // The shader's bl * 0.5 * n: red-to-orange flames whose coverage flickers with a finer,
    // faster noise so the glyph copies break up into tongues. Tongues are vertical streaks, so
    // the noise is evaluated on even columns and interpolated horizontally.
    std::vector<float> n(static_cast<std::size_t>(out.cols));
    for (int r = 0; r < out.rows; ++r) {
        for (int c = 0; c < out.cols; c += 2) {
            const SamplePos p = sample_pos(frame, c, r);
            n[static_cast<std::size_t>(c)] = fbm3(p.x / 24.0f, p.y / 9.0f + frame.time * 2.6f);
        }
        for (int c = 1; c < out.cols; c += 2) {
            const float left = n[static_cast<std::size_t>(c - 1)];
            n[static_cast<std::size_t>(c)] =
                (c + 1 < out.cols) ? 0.5f * (left + n[static_cast<std::size_t>(c + 1)]) : left;
        }
        const auto base = static_cast<std::size_t>(r) * static_cast<std::size_t>(out.cols);
        for (int c = 0; c < out.cols; ++c) {
            const float v = n[static_cast<std::size_t>(c)];
            out.pixels[base + static_cast<std::size_t>(c)] =
                pack_premultiplied(fire_ramp(0.25f + 0.45f * v), smoothstep(0.38f, 0.7f, v) * 0.9f);
        }
    }
}

void detail::RowNoise3::Octave::set_y(float y) noexcept {
    // As fx_noise: fy, iy and the smoothed ty.
    const float fy = std::floor(y);
    iy = static_cast<int>(fy);
    float t = y - fy;
    t = t * t * (3.0f - 2.0f * t);
    ty = t;
    last_ix = INT_MIN;
}

float detail::RowNoise3::Octave::at(float x) noexcept {
    const float fx = std::floor(x);
    const int ix = static_cast<int>(fx);
    float tx = x - fx;
    tx = tx * tx * (3.0f - 2.0f * tx);
    if (ix != last_ix) {
        a = fx_hash(ix, iy);
        b = fx_hash(ix + 1, iy);
        c = fx_hash(ix, iy + 1);
        d = fx_hash(ix + 1, iy + 1);
        last_ix = ix;
    }
    return mixf(mixf(a, b, tx), mixf(c, d, tx), ty);
}

void detail::RowNoise3::set_y(float y) noexcept {
    o1_.set_y(y);
    o2_.set_y(y * 2.0f);
    o4_.set_y(y * 4.0f);
}

float detail::RowNoise3::at(float x) noexcept {
    // fbm3's expression and order: 0.5 n(x) + 0.25 n(2x) + 0.125 n(4x), rescaled.
    const float v = 0.5f * o1_.at(x) + 0.25f * o2_.at(x * 2.0f) + 0.125f * o4_.at(x * 4.0f);
    return v * (0.96875f / 0.875f);
}

float detail::fbm3_value(float x, float y) noexcept {
    return fbm3(x, y);
}

namespace {

// Document x of every column and y of row `r`, with sample_pos's expressions.
std::vector<float> column_x(const FxFrame& f, int cols) {
    std::vector<float> xs(static_cast<std::size_t>(std::max(0, cols)));
    for (int c = 0; c < cols; ++c) {
        xs[static_cast<std::size_t>(c)] =
            f.origin_x + (static_cast<float>(c) + 0.5f) * f.sample_w - f.doc_x;
    }
    return xs;
}

float row_y(const FxFrame& f, int r) noexcept {
    return f.origin_y + (static_cast<float>(r) + 0.5f) * f.sample_h - f.doc_y;
}

// Summer Flames fill row: fire_ramp(clamp01(0.6 + 0.7 fire_noise)) on even columns, the odd
// ones mixed from their neighbours (as fill_row for horizontally smooth effects).
void flame_fill_row(const FxFrame& f,
                    const std::vector<float>& xs,
                    int r,
                    detail::RowNoise3& noise,
                    std::vector<FxColor>& row) {
    const int cols = static_cast<int>(xs.size());
    noise.set_y(row_y(f, r) / 30.0f + f.time * 1.3f);
    for (int c = 0; c < cols; c += 2) {
        const float n = noise.at(xs[static_cast<std::size_t>(c)] / 60.0f);
        row[static_cast<std::size_t>(c)] = fire_ramp(clamp01(0.6f + 0.7f * n));
    }
    for (int c = 1; c < cols; c += 2) {
        const FxColor& a = row[static_cast<std::size_t>(c - 1)];
        row[static_cast<std::size_t>(c)] =
            (c + 1 < cols) ? mix(a, row[static_cast<std::size_t>(c + 1)], 0.5f) : a;
    }
}

void build_flame_fill_layer(const FxFrame& frame, int cols, int rows, FxLayer& out) {
    prepare_layer(out, cols, rows, false);
    const std::vector<float> xs = column_x(frame, out.cols);
    std::vector<FxColor> row(static_cast<std::size_t>(out.cols));
    detail::RowNoise3 noise;
    for (int r = 0; r < out.rows; ++r) {
        flame_fill_row(frame, xs, r, noise, row);
        const auto base = static_cast<std::size_t>(r) * static_cast<std::size_t>(out.cols);
        for (int c = 0; c < out.cols; ++c) {
            out.pixels[base + static_cast<std::size_t>(c)] =
                pack_premultiplied(row[static_cast<std::size_t>(c)], 1.0f);
        }
    }
}

} // namespace

void build_fill_layer(
    AnimatedEffect effect, const FxFrame& frame, int cols, int rows, FxLayer& out) {
    if (effect == AnimatedEffect::summer_flames) {
        build_flame_fill_layer(frame, cols, rows, out);
        return;
    }
    detail::build_fill_layer_generic(effect, frame, cols, rows, out);
}

void build_flame_ghost_layer(const FxFrame& frame, int cols, int rows, FxLayer& out) {
    prepare_layer(out, cols, rows, false);
    const std::vector<float> xs = column_x(frame, out.cols);
    std::vector<float> n(static_cast<std::size_t>(out.cols));
    detail::RowNoise3 noise;
    for (int r = 0; r < out.rows; ++r) {
        noise.set_y(row_y(frame, r) / 9.0f + frame.time * 2.6f);
        for (int c = 0; c < out.cols; c += 2) {
            n[static_cast<std::size_t>(c)] = noise.at(xs[static_cast<std::size_t>(c)] / 24.0f);
        }
        for (int c = 1; c < out.cols; c += 2) {
            const float left = n[static_cast<std::size_t>(c - 1)];
            n[static_cast<std::size_t>(c)] =
                (c + 1 < out.cols) ? 0.5f * (left + n[static_cast<std::size_t>(c + 1)]) : left;
        }
        const auto base = static_cast<std::size_t>(r) * static_cast<std::size_t>(out.cols);
        for (int c = 0; c < out.cols; ++c) {
            const float v = n[static_cast<std::size_t>(c)];
            out.pixels[base + static_cast<std::size_t>(c)] =
                pack_premultiplied(fire_ramp(0.25f + 0.45f * v), smoothstep(0.38f, 0.7f, v) * 0.9f);
        }
    }
}

float flame_flicker_px(std::size_t index, float time) noexcept {
    const float k = static_cast<float>(index) + 1.0f;
    return 0.6f * k * std::sin(time * (11.0f + 3.0f * k) + k * 1.7f);
}

void build_ripple_halo_layer(
    const std::vector<std::uint8_t>& mask, int cols, int rows, const FxLayer& fill, FxLayer& out) {
    prepare_layer(out, cols, rows, false);
    const auto cell = [&](int c, int r) -> float {
        if (c < 0 || r < 0 || c >= cols || r >= rows) {
            return 0.0f;
        }
        return mask[static_cast<std::size_t>(r) * static_cast<std::size_t>(cols) +
                    static_cast<std::size_t>(c)] != 0U
                   ? 1.0f
                   : 0.0f;
    };
    const bool fill_ok = fill.cols == cols && fill.rows == rows;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            float sum = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    sum += cell(c + dx, r + dy);
                }
            }
            const float alpha = clamp01(sum / 9.0f * 0.2f);
            if (alpha <= 0.0f || !fill_ok) {
                continue;
            }
            const std::size_t i = static_cast<std::size_t>(r) * static_cast<std::size_t>(cols) +
                                  static_cast<std::size_t>(c);
            const std::uint32_t px = fill.pixels[i];
            const FxColor col{static_cast<float>((px >> 16U) & 0xFFU) / 255.0f,
                              static_cast<float>((px >> 8U) & 0xFFU) / 255.0f,
                              static_cast<float>(px & 0xFFU) / 255.0f};
            out.pixels[i] = pack_premultiplied(col, alpha);
        }
    }
}

namespace {

// Rain pixel of brightness `rain` (1 = head), premultiplied; dim so the rain stays behind the text.
std::uint32_t rain_pixel(float rain) noexcept {
    const bool head = rain >= 1.0f;
    const FxColor col = head ? FxColor{0.25f, 0.7f, 0.35f} : FxColor{0.0f, 1.0f, 0.35f};
    return pack_premultiplied(col, head ? 0.35f : rain * 0.3f);
}

// Matrix Flow rain: cells of 16 x 12 px, stored as 4 x 4 bitmap pixels whose last column and
// row stay empty, so the cells read as separate glyph blocks along each falling streak. The cell
// grid is anchored to the window, so the rain stays put while the text scrolls.
void build_cell_rain_layer(FxFrame& frame, FxLayer& out) {
    constexpr int sub = 4;
    const float anchor_x = frame.window_x;
    const float anchor_y = frame.window_y;
    const int first_col = static_cast<int>(std::floor((frame.viewport_x - anchor_x) / 16.0f));
    const int first_row = static_cast<int>(std::floor((frame.viewport_y - anchor_y) / 12.0f));
    const int cols = static_cast<int>(std::ceil(frame.viewport_w / 16.0f)) + 2;
    const int rows = static_cast<int>(std::ceil(frame.viewport_h / 12.0f)) + 2;
    prepare_layer(out, cols * sub, rows * sub, true);
    frame.origin_x = anchor_x + static_cast<float>(first_col) * 16.0f;
    frame.origin_y = anchor_y + static_cast<float>(first_row) * 12.0f;
    frame.sample_w = 16.0f / sub;
    frame.sample_h = 12.0f / sub;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const std::uint32_t px =
                rain_pixel(matrix_rain(first_col + c, first_row + r, frame.time));
            for (int y = 0; y < sub - 1; ++y) {
                const auto base = static_cast<std::size_t>((r * sub + y) * out.cols + c * sub);
                for (int x = 0; x < sub - 1; ++x) {
                    out.pixels[base + static_cast<std::size_t>(x)] = px;
                }
            }
        }
    }
}

} // namespace

bool build_background_layer(AnimatedEffect effect, FxFrame& frame, FxLayer& out) {
    if (effect != AnimatedEffect::matrix_flow) {
        return false;
    }
    build_cell_rain_layer(frame, out);
    return true;
}

std::vector<FxGlowPass> glow_passes(AnimatedEffect effect, float row_h) {
    if (effect == AnimatedEffect::arcade_nights) {
        // The shader samples the glyph slightly above, so a soft glow hangs below the text:
        // small steps at falling opacity read as a smear rather than a second copy.
        return {{0.0f, row_h * 0.08f, 0.16f, false},
                {0.0f, row_h * 0.16f, 0.11f, false},
                {0.0f, row_h * 0.24f, 0.07f, false},
                {0.0f, row_h * 0.32f, 0.04f, false}};
    }
    return {};
}

FxSoftGlow soft_glow(AnimatedEffect effect) noexcept {
    switch (effect) {
    case AnimatedEffect::blooming_spring:
        return {1.0f, 0.9f, true, false, 0.0f, 3.0f};
    case AnimatedEffect::gradient_words:
        return {0.35f, 0.0f, false, false, 0.0f};
    case AnimatedEffect::liquid_dream:
        return {0.5f, 0.0f, false, false, 0.0f, 1.5f};
    case AnimatedEffect::rainbow_hearts:
        return {0.3f, 0.0f, false, false, 0.0f};
    case AnimatedEffect::smooth_ripple:
        return {}; // its original cell-level halo is built by build_ripple_halo_layer
    case AnimatedEffect::matrix_flow:
        return {0.85f, 0.0f, false, true, 0.0f}; // black mask keeps the text above the rain
    case AnimatedEffect::ocean_waves:
        return {0.3f, 0.0f, false, false, 0.0f, 1.5f};
    case AnimatedEffect::arcade_nights:
        return {0.35f, 0.0f, false, false, 0.15f}; // Vapor's blurred copy below the glyphs
    default:
        return {};
    }
}

FxColor bloom_neon_color(float time) noexcept {
    return mix({1.0f, 0.15f, 0.7f}, {0.15f, 0.85f, 1.0f}, 0.5f + 0.5f * std::sin(time * 0.8f));
}

namespace {

constexpr float glitch_cycle_sec = 7.0f;

// Start and length of the burst in cycle `k`.
void burst_window(int k, float& start, float& length) noexcept {
    start = static_cast<float>(k) * glitch_cycle_sec + 3.5f + 2.5f * fx_hash(k, 401);
    length = 0.35f + 0.35f * fx_hash(k, 409);
}

} // namespace

GlitchState glitch_state(float time) noexcept {
    GlitchState g;
    const int k = static_cast<int>(std::floor(time / glitch_cycle_sec));
    float start = 0.0f;
    float length = 0.0f;
    burst_window(k, start, length);
    g.burst = time >= start && time < start + length;
    g.tick = static_cast<int>(std::floor(time * 15.0f));
    if (!g.burst) {
        return g;
    }
    const float mag = 2.0f + 3.0f * fx_hash(g.tick, 5);
    g.split_px = fx_hash(g.tick, 11) < 0.5f ? -mag : mag;
    for (int b = 0; b < GlitchState::bands; ++b) {
        g.flash[static_cast<std::size_t>(b)] = fx_hash(g.tick, b + 97) > 0.97f;
    }
    return g;
}

float glitch_line_shift(long line, float time) noexcept {
    const GlitchState g = glitch_state(time);
    if (!g.burst) {
        return 0.0f;
    }
    const int l = static_cast<int>(line % 1000003L);
    if (fx_hash(l, g.tick) <= 0.85f) {
        return 0.0f;
    }
    const float mag = 0.01f + 0.03f * fx_hash(l, g.tick + 13);
    return fx_hash(l, g.tick + 7) < 0.5f ? -mag : mag;
}

FxOffset ripple_offset(float u, float v, float time) noexcept {
    const float dx = u - 0.5f;
    const float dy = v - 0.5f;
    const float d = std::hypot(dx, dy);
    const float len = std::max(d, 1e-5f);
    const float k = std::sin(d * 32.0f - time * 3.0f) * 0.012f;
    // The shader samples the glyph at uv + off, so the glyph appears displaced by -off.
    return {-dx / len * k, -dy / len * k};
}

float matrix_rain(int col, int row, float time) noexcept {
    // Half the shader's speed so the rain stays calm behind the text.
    const float speed = (0.35f + 0.65f * fx_hash(col, 3)) * 0.5f;
    const float phase = fx_hash(col, 9);
    const float y = (static_cast<float>(row) + 0.5f) * 12.0f;
    // Moving downward: the head sits where s wraps from 1 to 0; the tail fades upward.
    const float s = fract(y / 200.0f - time * speed + phase);
    const float tail = s * s * s;
    const bool head = s > 0.94f;
    const int seed = static_cast<int>(std::floor(time * 1.0f + phase * 7.0f));
    const bool glyph = fx_hash(col * 131 + row, seed) > 0.25f;
    return head ? 1.0f : (glyph ? tail * 0.9f : tail * 0.1f);
}

float crt_snap_scroll(float scroll_dip, float px_per_dip) noexcept {
    const float scale = px_per_dip > 0.0f ? px_per_dip : 1.0f;
    const auto period = static_cast<float>(crt_scanline_period_px);
    return std::round(scroll_dip * scale / period) * period / scale;
}

} // namespace pmnfo
