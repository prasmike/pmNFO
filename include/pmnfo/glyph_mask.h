#pragma once

#include <cstdint>
#include <vector>

namespace pmnfo {

// Coverage of one 8x16 bitmap-font glyph scaled to a cell of cell_w x row_h device pixels,
// exactly as the rectangle path draws it with its top-left corner at a sub-pixel phase
// (phase_x, phase_y) in [0, 1): each run of set bits in glyph row r becomes the rectangle
// [floor(phase_x + start * px_w), ceil(phase_x + end * px_w)) x
// [floor(phase_y + r * px_h), ceil(phase_y + r * px_h + px_h)) with px_w = cell_w / 8 and
// px_h = row_h / 16, on a (cell_w + 1) x (row_h + 1) grid (a fractional phase can reach one
// pixel further). Rectangles can share pixels (fractional phase or scale); the rectangle path
// then blends such a pixel once per rectangle. Layer k (0-based) marks the pixels covered at
// least k + 1 times, so drawing every layer once with the same brush reproduces that exactly.
struct GlyphLayers {
    int width = 0;
    int height = 0;
    std::vector<std::vector<std::uint8_t>> layers; // width x height each, 0 or 255
};

// Fills `out` for the 16 glyph rows `rows16`. A glyph without set pixels gives no layers.
// Returns false for a null glyph, a cell outside 1..256 pixels or a phase outside [0, 1).
bool rasterize_glyph_layers(const std::uint8_t* rows16,
                            int cell_w,
                            int row_h,
                            float phase_x,
                            float phase_y,
                            GlyphLayers& out);

// Splits a device coordinate into its whole pixel (`whole`) and a phase in [0, 1) quantised to
// 1/256 pixel (a phase that rounds up to 1 moves to the next whole pixel).
float split_phase(float v, int& whole) noexcept;

// True when a glyph at device coordinate `x` (whole pixel `whole`, quantised phase `q`) gets
// exactly the same rectangle column edges as at `whole + q`: floor and ceil of x + b * px_w for
// every bit boundary b = 0..8, computed with the rectangle path's float expressions.
bool phase_x_matches(float x, int whole, float q, float px_w) noexcept;
// The same for rows: floor(y + r * px_h) and ceil(y + r * px_h + px_h) for r = 0..15.
bool phase_y_matches(float y, int whole, float q, float px_h) noexcept;

} // namespace pmnfo
