#include "pmnfo/water_sim.h"

#include <algorithm>
#include <cmath>

namespace pmnfo {

namespace {

constexpr float wave_c2 = 0.1f;  // (c * dt / dx)^2, about 300 px/s: slower than a moving pointer
constexpr float damping = 0.98f; // per step: the wake fades within about a second
constexpr float settle_epsilon = 0.01f; // the faint tail below this is cleared
constexpr float finger_sigma_px = 8.0f; // reference brush size for push amounts
constexpr float bow_sigma_px = 4.0f;    // narrow, sharp bow wave and trough
constexpr float bow_offset_px = 6.0f;
constexpr float side_sigma_px = 14.0f; // wide side pushes: long waves
constexpr float side_offset_px = 18.0f;
constexpr float hull_sigma_px = 14.0f;      // wide trough along the path (water pushed aside)
constexpr float push_per_px = 0.03f;        // surface push per pixel of pointer travel
constexpr float refraction_px = 14.0f;      // glyph shift per unit of surface slope
constexpr float max_displacement_px = 5.0f; // glyphs never move further than this
constexpr float dead_zone_px = 0.6f;        // residual ringing below this does not move glyphs

// Refraction to a whole-pixel glyph shift: a dead zone swallows faint residual waves and the
// result is rounded, so glyphs never hover around half a pixel and flip between two roundings.
float glyph_shift(float raw) noexcept {
    const float magnitude = std::max(0.0f, std::fabs(raw) - dead_zone_px);
    const float shifted = std::min(max_displacement_px, std::round(magnitude));
    return raw < 0.0f ? -shifted : shifted;
}

} // namespace

std::size_t WaterSim::index(int c, int r) const noexcept {
    return static_cast<std::size_t>(r) * static_cast<std::size_t>(cols_) +
           static_cast<std::size_t>(c);
}

void WaterSim::clear() noexcept {
    std::fill(h_.begin(), h_.end(), 0.0f);
    std::fill(prev_.begin(), prev_.end(), 0.0f);
    active_ = false;
    accumulator_ = 0.0f;
}

void WaterSim::resize(float width, float height) {
    const int c = std::max(1, static_cast<int>(std::ceil(width / cell_px)));
    const int r = std::max(1, static_cast<int>(std::ceil(height / cell_px)));
    if (c == cols_ && r == rows_) {
        return;
    }
    cols_ = c;
    rows_ = r;
    const std::size_t n = static_cast<std::size_t>(c) * static_cast<std::size_t>(r);
    h_.assign(n, 0.0f);
    prev_.assign(n, 0.0f);
    next_.assign(n, 0.0f);
    active_ = false;
}

float WaterSim::height_at(int c, int r) const noexcept {
    if (cols_ == 0 || rows_ == 0) {
        return 0.0f;
    }
    // Clamped reads give reflecting (Neumann) edges.
    return h_[index(std::clamp(c, 0, cols_ - 1), std::clamp(r, 0, rows_ - 1))];
}

void WaterSim::stamp(float x, float y, float amount, float sigma_px) noexcept {
    const float sigma = std::max(0.25f, sigma_px / cell_px);
    const float cx = x / cell_px;
    const float cy = y / cell_px;
    const int reach = static_cast<int>(std::ceil(sigma * 3.0f));
    // Cell centres sit at index + 0.5: centre the covered range on the brush.
    const auto lo = [&](float centre) {
        return static_cast<int>(std::floor(centre - 0.5f - static_cast<float>(reach)));
    };
    const auto hi = [&](float centre) {
        return static_cast<int>(std::ceil(centre - 0.5f + static_cast<float>(reach)));
    };
    const int c0 = std::max(0, lo(cx));
    const int c1 = std::min(cols_ - 1, hi(cx));
    const int r0 = std::max(0, lo(cy));
    const int r1 = std::min(rows_ - 1, hi(cy));
    for (int r = r0; r <= r1; ++r) {
        for (int c = c0; c <= c1; ++c) {
            const float dx = static_cast<float>(c) + 0.5f - cx;
            const float dy = static_cast<float>(r) + 0.5f - cy;
            h_[index(c, r)] -= amount * std::exp(-(dx * dx + dy * dy) / (2.0f * sigma * sigma));
        }
    }
}

void WaterSim::push(float x0, float y0, float x1, float y1) {
    if (cols_ == 0 || rows_ == 0) {
        return;
    }
    // Only pointer travel makes waves: the push is proportional to the distance moved, so a
    // click without movement does not splash and fast strokes do not hit harder.
    const float len = std::hypot(x1 - x0, y1 - y0);
    if (len < 0.5f) {
        return;
    }
    // The pointer cuts the water like the narrow hull of a boat: per stroke step a small, sharp
    // bow wave ahead and trough behind, and wide pushes to both sides that send long waves out.
    // Moving faster than the waves, this leaves a V-shaped wake instead of circular rings.
    // Amounts are normalised by the brush area, so the wide pushes do not dominate by size.
    const float ux = (x1 - x0) / len;
    const float uy = (y1 - y0) / len;
    const float spacing = bow_sigma_px * 0.75f;
    const int steps = std::max(1, static_cast<int>(std::ceil(len / spacing)));
    const float amount = 2.5f * push_per_px * len / static_cast<float>(steps);
    const auto area = [](float sigma) {
        return (finger_sigma_px * finger_sigma_px) / (sigma * sigma);
    };
    const float bow = 0.2f * amount * area(bow_sigma_px);
    const float side = 0.7f * amount * area(side_sigma_px);
    // The water pushed aside comes from under the hull, so the path itself sinks.
    const float hull = 1.4f * amount * area(hull_sigma_px);
    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float x = x0 + (x1 - x0) * t;
        const float y = y0 + (y1 - y0) * t;
        stamp(x + ux * bow_offset_px, y + uy * bow_offset_px, -bow, bow_sigma_px); // bow
        stamp(x - ux * bow_offset_px, y - uy * bow_offset_px, bow, bow_sigma_px);  // trough
        stamp(x, y, hull, hull_sigma_px); // the hull displaces water: a trough along the path
        stamp(x - uy * side_offset_px, y + ux * side_offset_px, -side, side_sigma_px); // one side
        stamp(x + uy * side_offset_px, y - ux * side_offset_px, -side, side_sigma_px); // other
    }
    active_ = true;
}

void WaterSim::step() noexcept {
    float max_abs = 0.0f;
    for (int r = 0; r < rows_; ++r) {
        for (int c = 0; c < cols_; ++c) {
            const std::size_t i = index(c, r);
            const float lap = height_at(c - 1, r) + height_at(c + 1, r) + height_at(c, r - 1) +
                              height_at(c, r + 1) - 4.0f * h_[i];
            const float v = (2.0f * h_[i] - prev_[i] + wave_c2 * lap) * damping;
            next_[i] = v;
            max_abs = std::max(max_abs, std::fabs(v));
        }
    }
    prev_.swap(h_);
    h_.swap(next_);
    if (max_abs < settle_epsilon) {
        clear();
    }
}

void WaterSim::update(float dt) {
    if (!active_ || cols_ == 0) {
        return;
    }
    accumulator_ = std::min(accumulator_ + std::max(0.0f, dt),
                            static_cast<float>(max_steps_per_update) / step_hz);
    while (active_ && accumulator_ >= 1.0f / step_hz) {
        step();
        accumulator_ -= 1.0f / step_hz;
    }
}

float WaterSim::height_bilinear(float x, float y) const noexcept {
    const float fx = x / cell_px - 0.5f;
    const float fy = y / cell_px - 0.5f;
    const int c = static_cast<int>(std::floor(fx));
    const int r = static_cast<int>(std::floor(fy));
    const float tx = fx - static_cast<float>(c);
    const float ty = fy - static_cast<float>(r);
    const float top = height_at(c, r) + (height_at(c + 1, r) - height_at(c, r)) * tx;
    const float bottom = height_at(c, r + 1) + (height_at(c + 1, r + 1) - height_at(c, r + 1)) * tx;
    return top + (bottom - top) * ty;
}

void WaterSim::sample(float x, float y, float& dx, float& dy) const noexcept {
    dx = 0.0f;
    dy = 0.0f;
    if (!active_ || cols_ == 0) {
        return; // a settled surface is exactly flat: every glyph is at home
    }
    // Slope per cell from a bilinear height field, so glyphs move smoothly between cells.
    const float gx = 0.5f * (height_bilinear(x + cell_px, y) - height_bilinear(x - cell_px, y));
    const float gy = 0.5f * (height_bilinear(x, y + cell_px) - height_bilinear(x, y - cell_px));
    dx = glyph_shift(-gx * refraction_px);
    dy = glyph_shift(-gy * refraction_px);
}

} // namespace pmnfo
