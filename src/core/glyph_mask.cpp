#include "pmnfo/glyph_mask.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace pmnfo {

namespace {

void count_rect(std::vector<int>& count, int width, int height, int x0, int y0, int x1, int y1) {
    x0 = std::clamp(x0, 0, width);
    x1 = std::clamp(x1, 0, width);
    y0 = std::clamp(y0, 0, height);
    y1 = std::clamp(y1, 0, height);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            ++count[static_cast<std::size_t>(y * width + x)];
        }
    }
}

// Coverage count of every pixel: the same float arithmetic as
// ShellDocumentView::render_bitmap_line with the origin at (phase_x, phase_y).
void count_glyph(const std::uint8_t* rows16,
                 int cell_w,
                 int row_h,
                 float phase_x,
                 float phase_y,
                 int width,
                 int height,
                 std::vector<int>& count) {
    const float px_w = static_cast<float>(cell_w) / 8.0f;
    const float px_h = static_cast<float>(row_h) / 16.0f;
    for (int row = 0; row < 16; ++row) {
        const unsigned bits = rows16[row];
        const float py = phase_y + static_cast<float>(row) * px_h;
        int bit = 0;
        while (bit < 8) {
            if ((bits & (0x80U >> bit)) == 0) {
                ++bit;
                continue;
            }
            const int start = bit;
            while (bit < 8 && (bits & (0x80U >> bit)) != 0) {
                ++bit;
            }
            count_rect(count,
                       width,
                       height,
                       static_cast<int>(std::floor(phase_x + static_cast<float>(start) * px_w)),
                       static_cast<int>(std::floor(py)),
                       static_cast<int>(std::ceil(phase_x + static_cast<float>(bit) * px_w)),
                       static_cast<int>(std::ceil(py + px_h)));
        }
    }
}

} // namespace

bool rasterize_glyph_layers(const std::uint8_t* rows16,
                            int cell_w,
                            int row_h,
                            float phase_x,
                            float phase_y,
                            GlyphLayers& out) {
    if (rows16 == nullptr || cell_w < 1 || cell_w > 256 || row_h < 1 || row_h > 256 ||
        !(phase_x >= 0.0f && phase_x < 1.0f) || !(phase_y >= 0.0f && phase_y < 1.0f)) {
        return false;
    }
    out.width = cell_w + 1;
    out.height = row_h + 1;
    out.layers.clear();
    std::vector<int> count(
        static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height), 0);
    count_glyph(rows16, cell_w, row_h, phase_x, phase_y, out.width, out.height, count);
    const int deepest = *std::max_element(count.begin(), count.end());
    for (int k = 1; k <= deepest; ++k) {
        std::vector<std::uint8_t> layer(count.size(), 0);
        for (std::size_t i = 0; i < count.size(); ++i) {
            layer[i] = count[i] >= k ? 255 : 0;
        }
        out.layers.push_back(std::move(layer));
    }
    return true;
}

float split_phase(float v, int& whole) noexcept {
    const float base = std::floor(v);
    float q = std::round((v - base) * 256.0f) / 256.0f;
    whole = static_cast<int>(base);
    if (q >= 1.0f) {
        q = 0.0f;
        ++whole;
    }
    return q;
}

bool phase_x_matches(float x, int whole, float q, float px_w) noexcept {
    const float w = static_cast<float>(whole);
    for (int b = 0; b <= 8; ++b) {
        const float a = static_cast<float>(b) * px_w;
        if (std::floor(x + a) != w + std::floor(q + a) ||
            std::ceil(x + a) != w + std::ceil(q + a)) {
            return false;
        }
    }
    return true;
}

bool phase_y_matches(float y, int whole, float q, float px_h) noexcept {
    const float w = static_cast<float>(whole);
    for (int r = 0; r < 16; ++r) {
        const float py = y + static_cast<float>(r) * px_h;
        const float pq = q + static_cast<float>(r) * px_h;
        if (std::floor(py) != w + std::floor(pq) ||
            std::ceil(py + px_h) != w + std::ceil(pq + px_h)) {
            return false;
        }
    }
    return true;
}

} // namespace pmnfo
