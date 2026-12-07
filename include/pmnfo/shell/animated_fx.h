#pragma once

#include "pmnfo/document.h"
#include "pmnfo/fx_field.h"
#include "pmnfo/ocean_sim.h"
#include "pmnfo/settings.h"
#include "pmnfo/shell/com_ptr.h"

#include <cstddef>
#include <d2d1.h>
#include <optional>
#include <vector>

namespace pmnfo {

// Where the text cells lie on the render target this frame.
struct FxTextGrid {
    float base_x = 0.0f;     // screen x of document column 0
    float base_y = 0.0f;     // screen y of document line 0
    float advance_w = 8.0f;  // horizontal advance per character
    float row_h = 16.0f;     // line height
    float viewport_x = 0.0f; // visible area
    float viewport_y = 0.0f;
    float viewport_w = 1.0f;
    float viewport_h = 1.0f;
    // Window that window-anchored effects (Matrix rain, Smooth Ripple centre, Ocean front) belong
    // to: the viewport on screen, the whole image when exporting. Width 0: the viewport.
    float window_x = 0.0f;
    float window_y = 0.0f;
    float window_w = 0.0f;
    float window_h = 0.0f;
};

// The colouring animated effect enabled in `settings` (at most one), if any.
std::optional<AnimatedEffect> active_color_effect(const Settings& settings) noexcept;
// True when any of the animated effects is enabled.
bool any_animated_effect(const Settings& settings) noexcept;
// Reference page background of the enabled colouring effect, if it has one.
std::optional<FxBackground> effect_page_background(const Settings& settings) noexcept;

// Turns the procedural fields of the animated effects into Direct2D resources: a bitmap brush
// for the glyphs, a flame-ghost brush (Summer Flames) and the Matrix rain bitmap. Fields are
// anchored to the document and rebuilt at most 30 times per second unless the text moved.
class AnimatedFxRenderer {
  public:
    void discard() noexcept;

    // Rebuilds the fields when needed and uploads them to `target`.
    void prepare(ID2D1RenderTarget* target,
                 const Settings& settings,
                 const Document& doc,
                 const FxTextGrid& grid,
                 float time);

    // Brush for the glyphs, or nullptr when no colouring effect is enabled.
    ID2D1Brush* fill_brush() const noexcept;
    // Summer Flames ghost brush for glyph copies shifted upward, or nullptr.
    ID2D1Brush* flame_ghost_brush() const noexcept;
    // Glyph passes forming the active effect's glow (empty when it has none).
    const std::vector<FxGlowPass>& glow() const noexcept {
        return glow_;
    }
    // Blooming Spring glow colour for this frame.
    D2D1_COLOR_F neon_color() const noexcept;
    // Whether the effect's reference background (and its stripes) is shown; the window turns it
    // off when the user picks a palette.
    void set_background_override(bool enabled) noexcept {
        background_override_ = enabled;
    }
    // Draws the background stripes and the Matrix rain (after the page fill, before the text).
    void draw_background(ID2D1RenderTarget* target);

    std::optional<AnimatedEffect> effect() const noexcept {
        return effect_;
    }
    float time() const noexcept {
        return time_;
    }
    bool bad_dreams() const noexcept {
        return bad_dreams_;
    }
    bool smooth_ripple() const noexcept {
        return effect_ == AnimatedEffect::smooth_ripple;
    }
    // True when glyphs are drawn one by one with an offset (Smooth Ripple, Ocean Waves).
    bool displaces_glyphs() const noexcept {
        return effect_ == AnimatedEffect::smooth_ripple || effect_ == AnimatedEffect::ocean_waves;
    }
    // Bad Dreams: true while a glitch burst is running.
    bool glitch_burst() const noexcept {
        return bad_dreams_ && glitch_.burst;
    }
    // Bad Dreams sideways shift (pixels) of document line `line`; 0 outside bursts.
    float glitch_line_shift_px(std::size_t line) const noexcept;
    // Red/blue split (pixels) during a burst, 0 otherwise.
    float glitch_split_px() const noexcept;
    // Bad Dreams overlay: faint grain while calm, band flashes during bursts.
    void draw_bad_dreams_overlay(ID2D1RenderTarget* target);
    // Smooth Ripple displacement (pixels) of a glyph centred at the given screen position.
    D2D1_POINT_2F ripple_offset_px(float screen_x, float screen_y) const noexcept;

  private:
    struct GpuLayer {
        ComPtr<ID2D1Bitmap> bitmap;
        ComPtr<ID2D1BitmapBrush> brush;
        int cols = 0;
        int rows = 0;
        FxFrame frame;
        bool valid = false;
    };
    FxFrame make_frame(const FxTextGrid& grid, int subrows, int& cols, int& rows) const noexcept;
    bool
    upload(ID2D1RenderTarget* target, const FxLayer& layer, const FxFrame& frame, GpuLayer& gpu);
    bool needs_rebuild(const FxTextGrid& grid, float time) const noexcept;
    bool ensure_grain(ID2D1RenderTarget* target);
    void build_glyph_mask(const Document& doc, const FxFrame& frame, int cols, int rows);

    std::optional<AnimatedEffect> effect_;
    bool bad_dreams_ = false;
    float time_ = 0.0f;
    float last_build_time_ = -1.0f;
    FxTextGrid last_grid_{};
    ID2D1RenderTarget* owner_ = nullptr; // identity only
    FxLayer fill_cpu_;
    FxLayer ghost_cpu_;
    FxLayer bg_cpu_;
    FxLayer halo_cpu_;
    GpuLayer halo_gpu_;
    std::vector<std::uint8_t> mask_;
    GpuLayer fill_gpu_;
    GpuLayer ghost_gpu_;
    GpuLayer bg_gpu_;
    std::vector<FxGlowPass> glow_;
    GlitchState glitch_{};
    OceanSim ocean_;
    bool background_override_ = true;
    ComPtr<ID2D1BitmapBrush> stripes_;
    std::optional<AnimatedEffect> stripes_effect_;
    bool ensure_stripes(ID2D1RenderTarget* target, AnimatedEffect effect, const FxBackground& bg);
    ComPtr<ID2D1BitmapBrush> grain_;
    FxTextGrid grid_{};
};

} // namespace pmnfo
