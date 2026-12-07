#pragma once

#include "pmnfo/ansi.h"
#include "pmnfo/document.h"
#include "pmnfo/shell/com_ptr.h"

#include <cstddef>
#include <cstdint>
#include <d2d1.h>
#include <vector>

namespace pmnfo {

// Per-cell colours of ANSI art for a band of rows: one pixel per cell, scaled to the text grid
// with nearest-neighbour sampling. The background bitmap is drawn behind the text; the
// foreground bitmap is the brush the glyphs are filled with. The band covers only the visible
// rows (plus a margin), so tall art never exceeds the Direct2D bitmap size limits, and it is
// rebuilt only when the band, the document or the render target changes. A third bitmap holds
// the average colour of the shade glyphs, drawn over them while the art moves.
class AnsiColorLayer {
  public:
    // How ░ ▒ ▓ are drawn at the current scale (see ShellDocumentView::calibrate_shades);
    // `key` changes whenever they change. Without them the font's pixel shares are used.
    struct ShadeLook {
        const std::array<ShadeHistogram, 3>* histograms = nullptr;
        std::uint64_t key = 0;
    };
    // Prepares rows [first, first + count) of `doc` (document `generation`); false when the
    // document is not ANSI art or the bitmaps cannot be created.
    bool prepare(ID2D1RenderTarget* target,
                 const Document& doc,
                 std::uint64_t generation,
                 std::size_t first,
                 std::size_t count,
                 const ShadeLook& shades);
    // Draws the cell backgrounds; base_x/base_y is the top-left of document row 0.
    void draw_background(
        ID2D1RenderTarget* target, float base_x, float base_y, float cell_w, float row_h) const;
    // Covers the shade glyphs (░ ▒ ▓) with their average colour at `opacity` (0 = the exact
    // pattern): while scrolling, their 1-pixel checkerboard would otherwise flicker.
    void draw_shade_smoothing(ID2D1RenderTarget* target,
                              float base_x,
                              float base_y,
                              float cell_w,
                              float row_h,
                              float opacity) const;
    // The foreground brush, aligned to the same grid (nullptr when not prepared).
    ID2D1Brush* foreground(float base_x, float base_y, float cell_w, float row_h) const;
    void discard() noexcept;

  private:
    bool build(ID2D1RenderTarget* target, const Document& doc, const ShadeLook& shades);
    D2D1_MATRIX_3X2_F grid_transform(float base_x, float base_y, float cell_w, float row_h) const;

    ComPtr<ID2D1Bitmap> fg_;
    ComPtr<ID2D1Bitmap> bg_;
    ComPtr<ID2D1Bitmap> shade_;
    ComPtr<ID2D1BitmapBrush> brush_;
    ID2D1RenderTarget* owner_ = nullptr; // identity only
    std::uint64_t generation_ = 0;
    std::uint64_t shade_key_ = 0;
    std::size_t first_ = 0;
    std::size_t count_ = 0;
    int cols_ = 0;
    bool valid_ = false;
};

} // namespace pmnfo
