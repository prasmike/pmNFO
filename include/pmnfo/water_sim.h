#pragma once

#include <cstddef>
#include <vector>

namespace pmnfo {

// Playing With Water: a damped 2-D wave equation on a grid of `cell_px` pixel cells covering the
// viewport (screen-anchored, like water on the glass). Pointer movement (hover or drag) cuts the
// surface like a narrow hull; the waves are slower than the pointer, so it leaves a V-shaped wake
// that spreads, reflects at the edges, interferes and fades out.
class WaterSim {
  public:
    static constexpr float cell_px = 8.0f;
    static constexpr float step_hz = 120.0f;
    static constexpr int max_steps_per_update = 8;

    // Resizes to a viewport of `width` x `height` pixels; keeps the surface when unchanged.
    void resize(float width, float height);
    // Cuts the surface along the pointer path (viewport pixels) like a narrow hull: a small sharp
    // bow wave and trough, and wide pushes to both sides, in proportion to the distance
    // travelled; a path shorter than half a pixel does nothing.
    void push(float x0, float y0, float x1, float y1);
    // Advances the simulation by `dt` seconds in fixed steps.
    void update(float dt);
    // False once the surface has settled (no repaints needed).
    bool active() const noexcept {
        return active_;
    }
    // Whole-pixel refraction offset (|offset| <= 5, 0 for faint residual waves) of a glyph at
    // viewport position (x, y); exactly 0 once the surface has settled.
    void sample(float x, float y, float& dx, float& dy) const noexcept;
    float height_at(int c, int r) const noexcept;
    int cols() const noexcept {
        return cols_;
    }
    int rows() const noexcept {
        return rows_;
    }
    void clear() noexcept;

  private:
    void step() noexcept;
    void stamp(float x, float y, float amount, float sigma_px) noexcept;
    std::size_t index(int c, int r) const noexcept;
    float height_bilinear(float x, float y) const noexcept;

    int cols_ = 0;
    int rows_ = 0;
    std::vector<float> h_;
    std::vector<float> prev_;
    std::vector<float> next_;
    float accumulator_ = 0.0f;
    bool active_ = false;
};

} // namespace pmnfo
