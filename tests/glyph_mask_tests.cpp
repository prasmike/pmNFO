#include "pmnfo/bitmap_font.h"
#include "pmnfo/glyph_mask.h"
#include "test_support.h"

#include <cmath>
#include <vector>

namespace {

// Reference: the rectangle path's coverage count at an absolute origin (x, y), exactly as
// render_bitmap_line computes it, on the grid that starts at whole pixel (ix, iy).
std::vector<int>
absolute_count(const std::uint8_t* rows, int cell_w, int row_h, float x, float y, int ix, int iy) {
    const int w = cell_w + 1;
    const int h = row_h + 1;
    std::vector<int> count(static_cast<std::size_t>(w * h), 0);
    const float px_w = static_cast<float>(cell_w) / 8.0f;
    const float px_h = static_cast<float>(row_h) / 16.0f;
    for (int row = 0; row < 16; ++row) {
        const float py = y + static_cast<float>(row) * px_h;
        for (int b = 0; b < 8; ++b) {
            const bool set = (rows[row] & (0x80U >> b)) != 0;
            const bool run_start = set && (b == 0 || (rows[row] & (0x80U >> (b - 1))) == 0);
            if (!run_start) {
                continue;
            }
            int e = b;
            while (e < 8 && (rows[row] & (0x80U >> e)) != 0) {
                ++e;
            }
            const int x0 = static_cast<int>(std::floor(x + static_cast<float>(b) * px_w)) - ix;
            const int x1 = static_cast<int>(std::ceil(x + static_cast<float>(e) * px_w)) - ix;
            const int y0 = static_cast<int>(std::floor(py)) - iy;
            const int y1 = static_cast<int>(std::ceil(py + px_h)) - iy;
            for (int yy = y0; yy < y1; ++yy) {
                for (int xx = x0; xx < x1; ++xx) {
                    if (xx >= 0 && xx < w && yy >= 0 && yy < h) {
                        ++count[static_cast<std::size_t>(yy * w + xx)];
                    } else {
                        count.back() = -1000; // outside the mask grid: can never match
                    }
                }
            }
        }
    }
    return count;
}

// Layers drawn at the split origin reproduce the absolute coverage count of every pixel.
bool layers_match(const std::uint8_t* rows, int cell_w, int row_h, float x, float y) {
    int ix = 0;
    int iy = 0;
    const float qx = pmnfo::split_phase(x, ix);
    const float qy = pmnfo::split_phase(y, iy);
    pmnfo::GlyphLayers g;
    if (!pmnfo::rasterize_glyph_layers(rows, cell_w, row_h, qx, qy, g)) {
        return false;
    }
    const std::vector<int> ref = absolute_count(rows, cell_w, row_h, x, y, ix, iy);
    for (std::size_t i = 0; i < ref.size(); ++i) {
        int n = 0;
        for (const auto& layer : g.layers) {
            n += layer[i] == 255 ? 1 : 0;
        }
        if (n != ref[i]) {
            return false;
        }
    }
    return true;
}

// The rectangle edges of every glyph row at y equal the whole pixel plus the edges at the
// quantised phase (the identity the phase masks rely on).
bool row_edges_match(float y, int row_h) {
    int iy = 0;
    const float qy = pmnfo::split_phase(y, iy);
    const float px_h = static_cast<float>(row_h) / 16.0f;
    for (int row = 0; row < 16; ++row) {
        const float py = y + static_cast<float>(row) * px_h;
        const float pq = qy + static_cast<float>(row) * px_h;
        if (std::floor(py) != static_cast<float>(iy) + std::floor(pq) ||
            std::ceil(py + px_h) != static_cast<float>(iy) + std::ceil(pq + px_h)) {
            return false;
        }
    }
    return true;
}

void sweep_arcade_offsets(const std::uint8_t* rows) {
    // Arcade Nights smear offsets (row_h * 0.08 .. 0.32) at every whole line position: the
    // phase masks match the rectangle path exactly.
    for (const int row_h : {16, 24, 32}) {
        const float rh = static_cast<float>(row_h);
        for (const float dy : {rh * 0.08f, rh * 0.16f, rh * 0.24f, rh * 0.32f}) {
            for (int base = -64; base <= 20000; ++base) {
                TEST_ASSERT(row_edges_match(static_cast<float>(base) + dy, row_h));
            }
            for (int base = -64; base <= 20000; base += 997) {
                TEST_ASSERT(
                    layers_match(rows, row_h / 2, row_h, 16.0f, static_cast<float>(base) + dy));
            }
        }
    }
}

// Random fractional offsets (Ocean-like): whenever both edge checks accept the quantised phase,
// the layers reproduce the rectangle path exactly; some offsets must be rejected.
void sweep_random_offsets() {
    std::uint32_t state = 12345U;
    const auto next = [&state]() {
        state = state * 1664525U + 1013904223U;
        return static_cast<float>(state >> 8U) / 16777216.0f;
    };
    int rejected = 0;
    int mismatched = 0;
    for (const char32_t cp : {U'A', U'#', U'\u2588', U'g'}) {
        const std::uint8_t* rows = pmnfo::find_bitmap_glyph(pmnfo::BitmapFontId::vga, cp).bitmap;
        TEST_ASSERT(rows != nullptr);
        for (const int row_h : {16, 24, 20}) {
            const int cell_w = row_h / 2;
            const float px_w = static_cast<float>(cell_w) / 8.0f;
            const float px_h = static_cast<float>(row_h) / 16.0f;
            for (int i = 0; i < 4000; ++i) {
                const float x = next() * 1900.0f;
                const float y = next() * 20000.0f - 50.0f;
                int ix = 0;
                int iy = 0;
                const float qx = pmnfo::split_phase(x, ix);
                const float qy = pmnfo::split_phase(y, iy);
                if (!pmnfo::phase_x_matches(x, ix, qx, px_w) ||
                    !pmnfo::phase_y_matches(y, iy, qy, px_h)) {
                    ++rejected;
                    // Rejections are real: without the check some of them would be off a pixel.
                    mismatched += layers_match(rows, cell_w, row_h, x, y) ? 0 : 1;
                    continue;
                }
                TEST_ASSERT(layers_match(rows, cell_w, row_h, x, y));
            }
        }
    }
    TEST_ASSERT(rejected > 0 && mismatched > 0);
}

} // namespace

void run_glyph_mask_tests() {
    const pmnfo::GlyphReference glyph = pmnfo::find_bitmap_glyph(pmnfo::BitmapFontId::vga, U'A');
    TEST_ASSERT(glyph.bitmap != nullptr);
    // Integer origins: one layer at whole scales, two where rows overlap at fractional scales.
    struct Cell {
        int w;
        int h;
        std::size_t layers;
    };
    for (const Cell cell :
         {Cell{8, 16, 1}, Cell{12, 24, 2}, Cell{10, 20, 2}, Cell{16, 32, 1}, Cell{32, 64, 1}}) {
        pmnfo::GlyphLayers g;
        TEST_ASSERT(pmnfo::rasterize_glyph_layers(glyph.bitmap, cell.w, cell.h, 0.0f, 0.0f, g));
        TEST_ASSERT(g.width == cell.w + 1 && g.height == cell.h + 1);
        TEST_ASSERT(g.layers.size() == cell.layers);
        TEST_ASSERT(layers_match(glyph.bitmap, cell.w, cell.h, 40.0f, 96.0f));
    }
    // At 100 % the single layer is the glyph bitmap itself.
    pmnfo::GlyphLayers g;
    TEST_ASSERT(pmnfo::rasterize_glyph_layers(glyph.bitmap, 8, 16, 0.0f, 0.0f, g));
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 8; ++x) {
            const bool bit = (glyph.bitmap[y] & (0x80U >> x)) != 0;
            TEST_ASSERT((g.layers[0][static_cast<std::size_t>(y * 9 + x)] == 255) == bit);
        }
    }
    // A fractional phase covers two pixel rows per glyph row: overlaps give a second layer.
    TEST_ASSERT(pmnfo::rasterize_glyph_layers(glyph.bitmap, 8, 16, 0.0f, 0.28f, g));
    TEST_ASSERT(g.layers.size() == 2);
    sweep_arcade_offsets(glyph.bitmap);
    sweep_random_offsets();
    int whole = 0;
    TEST_ASSERT(pmnfo::split_phase(10.999f, whole) == 0.0f && whole == 11);
    TEST_ASSERT(pmnfo::split_phase(-0.5f, whole) == 0.5f && whole == -1);
    TEST_ASSERT(!pmnfo::rasterize_glyph_layers(nullptr, 8, 16, 0.0f, 0.0f, g));
    TEST_ASSERT(!pmnfo::rasterize_glyph_layers(glyph.bitmap, 0, 16, 0.0f, 0.0f, g));
    TEST_ASSERT(!pmnfo::rasterize_glyph_layers(glyph.bitmap, 8, 300, 0.0f, 0.0f, g));
    TEST_ASSERT(!pmnfo::rasterize_glyph_layers(glyph.bitmap, 8, 16, 1.0f, 0.0f, g));
}
