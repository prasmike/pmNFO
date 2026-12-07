#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pmnfo {

// Animated text effects ported from the text-to-ascii WebGL shaders.
enum class AnimatedEffect : int {
    gradient_words = 0,
    liquid_dream,
    summer_flames,
    bad_dreams,
    hologram_panda,
    matrix_flow,
    blooming_spring,
    rainbow_hearts,
    rolling_chrome,
    smooth_ripple,
    arcade_nights,
    ocean_waves,
};

constexpr std::size_t animated_effect_count = 12;

// True for effects that replace the glyph colour (all except Bad Dreams).
bool is_color_effect(AnimatedEffect effect) noexcept;

struct FxColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

// Premultiplied BGRA pixels (0xAARRGGBB) ready for a Direct2D bitmap.
struct FxLayer {
    int cols = 0;
    int rows = 0;
    bool nearest = false; // sample with nearest-neighbour (crisp blocks) instead of linear
    std::vector<std::uint32_t> pixels;
};

// Placement of a sample grid on screen. Sample (c, r) covers the screen rectangle starting at
// origin + (c * sample_w, r * sample_h). Patterns are evaluated in document coordinates
// (screen position minus doc_x/doc_y, the screen position of the document origin), so they
// scroll together with the text; the viewport size only scales them.
struct FxFrame {
    float time = 0.0f;
    float viewport_x = 0.0f; // screen position of the viewport's top-left corner
    float viewport_y = 0.0f;
    float viewport_w = 1.0f;
    float viewport_h = 1.0f;
    float doc_x = 0.0f; // screen position of the document origin (column 0, line 0)
    float doc_y = 0.0f;
    // Screen position of the window that window-anchored patterns (Matrix rain) belong to: the
    // viewport on screen, the whole image when exporting.
    float window_x = 0.0f;
    float window_y = 0.0f;
    float origin_x = 0.0f;
    float origin_y = 0.0f;
    float sample_w = 8.0f;
    float sample_h = 8.0f;
};

// Shader helpers: integer lattice hash in [0, 1), smooth value noise and 5-octave fbm.
float fx_hash(int x, int y) noexcept;
float fx_noise(float x, float y) noexcept;
float fx_fbm(float x, float y) noexcept;

// Samples per text row the effect's fill needs (finer for scanline-modulated effects).
int effect_subrows(AnimatedEffect effect) noexcept;

// Glyph colour of `effect` at sample (c, r) of the grid described by `frame`.
FxColor effect_fill_color(AnimatedEffect effect, const FxFrame& frame, int c, int r) noexcept;

// Fills `out` (cols x rows, opaque) with the glyph colours of `effect`.
void build_fill_layer(
    AnimatedEffect effect, const FxFrame& frame, int cols, int rows, FxLayer& out);

// Summer Flames: colour and coverage of the rising glyph-shaped flame ghosts (the shader's
// displaced-mask term) on the same grid as the fill layer.
void build_flame_ghost_layer(const FxFrame& frame, int cols, int rows, FxLayer& out);
// Summer Flames ghost copies: upward offsets (fractions of a row) and opacities.
struct FxFlameGhost {
    float rise = 0.0f;
    float opacity = 0.0f;
};
constexpr std::array<FxFlameGhost, 3> flame_ghosts = {{{0.3f, 0.85f}, {0.6f, 0.5f}, {0.9f, 0.25f}}};
// Horizontal flicker (pixels) of flame ghost `index` at `time`.
float flame_flicker_px(std::size_t index, float time) noexcept;

// Smooth Ripple's original soft halo: the glyph-occupancy `mask` (cols x rows, 1 = glyph) blurred
// with a 3 x 3 box, at 20 % strength, in the fill layer's colours.
void build_ripple_halo_layer(
    const std::vector<std::uint8_t>& mask, int cols, int rows, const FxLayer& fill, FxLayer& out);

// Matrix Flow rain behind the text on its own 16x12 px cell grid anchored to the document;
// `frame` describes that grid on return. Returns false for every other effect.
bool build_background_layer(AnimatedEffect effect, FxFrame& frame, FxLayer& out);

// Extra glyph passes that form an effect's glow/halo: offset in pixels and opacity, drawn with
// the fill brush or (neon) with the Blooming Spring colour.
struct FxGlowPass {
    float dx = 0.0f;
    float dy = 0.0f;
    float opacity = 0.0f;
    bool neon = false;
};
std::vector<FxGlowPass> glow_passes(AnimatedEffect effect, float row_h);
// Soft blurred glow behind the glyphs, drawn from a downsampled copy of the text: opacity of the
// quarter-size copy and of an extra eighth-size copy, its colour source (fill brush, Blooming
// neon or black mask) and a vertical offset in rows.
struct FxSoftGlow {
    float quarter = 0.0f;
    float eighth = 0.0f;
    bool neon = false;
    bool black = false;
    float dy_rows = 0.0f;
    float spread = 0.0f; // extra halo width in pixels (Blooming Spring)
};
FxSoftGlow soft_glow(AnimatedEffect effect) noexcept;
// Blooming Spring glow colour (pink <-> cyan pulse).
FxColor bloom_neon_color(float time) noexcept;

// Reference page background of a colouring effect (the shader's base colour) and optional
// horizontal stripes: a sine of `stripe_freq` radians per pixel moving at `stripe_speed` radians
// per second, drawn as `stripe_rgb` with opacity stripe_amp * (0.5 + 0.5 sin(phase)).
struct FxBackground {
    bool has = false;
    FxColor color;
    float stripe_amp = 0.0f;
    float stripe_freq = 0.0f;
    float stripe_speed = 0.0f;
    FxColor stripe_rgb;
};
FxBackground effect_background(AnimatedEffect effect) noexcept;

// Bad Dreams: calm for several seconds (only faint grain), then a short burst. The schedule is
// a fixed 7 s cycle with one burst of 0.35-0.7 s starting 3.5-6 s into the cycle, so calm
// stretches last at least ~3.8 s.
struct GlitchState {
    static constexpr int bands = 16;
    bool burst = false;
    int tick = 0;                    // 15 Hz re-roll counter during bursts
    float split_px = 0.0f;           // red/blue channel split during a burst (2..5 px, signed)
    std::array<bool, bands> flash{}; // document-anchored bands flashing this tick
};
GlitchState glitch_state(float time) noexcept;
// Horizontal shift of document line `line` (fraction of the viewport width): 0 while calm; during
// a burst about 15 % of the lines, chosen independently, move by 1-4 %.
float glitch_line_shift(long line, float time) noexcept;

// Smooth Ripple displacement of a glyph at (u, v), in viewport fractions (v upward).
struct FxOffset {
    float du = 0.0f;
    float dv = 0.0f;
};
FxOffset ripple_offset(float u, float v, float time) noexcept;

// Matrix Flow rain brightness (0..1) of the 16x12 px rain cell (col, row) counted from the
// document origin; the bright head of each column moves downward over time.
float matrix_rain(int col, int row, float time) noexcept;

// CRT Scanlines: one scanline period in device pixels. While CRT is on, the drawn scroll offset
// (in DIPs, `px_per_dip` device pixels each) is snapped to whole periods, like content on a real
// tube raster, so glyphs always meet the scanlines the same way and scrolling cannot shimmer.
constexpr int crt_scanline_period_px = 3;
float crt_snap_scroll(float scroll_dip, float px_per_dip) noexcept;

} // namespace pmnfo
