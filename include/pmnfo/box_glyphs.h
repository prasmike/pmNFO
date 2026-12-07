#pragma once

#include <cstdint>
#include <vector>

namespace pmnfo {

// Box-drawing characters (U+2500-U+257F), block elements (U+2580-U+259F) and the black square
// (U+25A0) drawn by the viewer itself when the chosen font has no glyph for them. The shapes are
// computed in whole device pixels for one cell, so neighbouring cells join without gaps.

// One filled rectangle in device pixels, half-open: [x0, x1) x [y0, y1).
struct PixelRect {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
};

// The cell in device pixels, half-open.
struct PixelCell {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
};

struct BuiltinGlyphShape {
    std::vector<PixelRect> rects; // filled at full opacity
    float shade = 0.0f;           // > 0: the whole cell filled at this coverage (░ ▒ ▓)
    int diagonals = 0;            // bit 1: '/' (bottom-left to top-right), bit 2: '\'
    int line_px = 1;              // light stroke width in pixels (for the diagonals)
};

// True for every code point builtin_glyph_shape() can draw.
bool has_builtin_glyph(char32_t cp) noexcept;

// Shape of `cp` in `cell`; empty when there is no built-in shape for it or the cell is empty.
BuiltinGlyphShape builtin_glyph_shape(char32_t cp, const PixelCell& cell);

} // namespace pmnfo
