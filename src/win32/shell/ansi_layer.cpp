#include "pmnfo/shell/ansi_layer.h"

#include "pmnfo/ansi.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace pmnfo {

namespace {

constexpr std::uint32_t opaque = 0xFF000000U;

// One B8G8R8A8 pixel per cell for rows [first, first + count): foreground or background.
std::vector<std::uint32_t>
cell_pixels(const Document& doc, std::size_t first, std::size_t count, int cols, bool foreground) {
    std::vector<std::uint32_t> px(static_cast<std::size_t>(cols) * count,
                                  foreground ? (opaque | CellColor{}.fg) : 0U);
    for (std::size_t r = 0; r < count && first + r < doc.cells.size(); ++r) {
        const std::vector<CellColor>& row = doc.cells[first + r];
        const std::size_t n = std::min(row.size(), static_cast<std::size_t>(cols));
        for (std::size_t c = 0; c < n; ++c) {
            const std::uint32_t rgb = foreground ? row[c].fg : row[c].bg;
            // A black background stays transparent: the page (black) and effects drawn behind
            // the text, such as Copper Bars, show through as on a plain document.
            px[r * static_cast<std::size_t>(cols) + c] =
                (!foreground && rgb == 0) ? 0U : (opaque | rgb);
        }
    }
    return px;
}

// One pixel per cell: the colour shade glyphs (░ ▒ ▓) look like as drawn (from the measured
// histograms, or else the font's pixel share; mixed in linear light), transparent elsewhere.
std::vector<std::uint32_t> shade_pixels(const Document& doc,
                                        std::size_t first,
                                        std::size_t count,
                                        int cols,
                                        const AnsiColorLayer::ShadeLook& shades) {
    std::vector<std::uint32_t> px(static_cast<std::size_t>(cols) * count, 0U);
    for (std::size_t r = 0; r < count && first + r < doc.lines.size(); ++r) {
        const std::u32string& text = doc.lines[first + r];
        const std::vector<CellColor>& colors = doc.cells[first + r];
        const std::size_t n =
            std::min({text.size(), colors.size(), static_cast<std::size_t>(cols)});
        for (std::size_t c = 0; c < n; ++c) {
            const std::optional<float> cover = shade_glyph_coverage(text[c]);
            if (!cover) {
                continue;
            }
            const CellColor& cc = colors[c];
            const auto glyph = static_cast<std::size_t>(text[c] - U'\u2591');
            const std::uint32_t rgb =
                shades.histograms != nullptr
                    ? pattern_mix_rgb(cc.fg, cc.bg, (*shades.histograms)[glyph])
                    : pattern_mix_rgb(cc.fg, cc.bg, *cover);
            px[r * static_cast<std::size_t>(cols) + c] = opaque | rgb;
        }
    }
    return px;
}

ComPtr<ID2D1Bitmap> make_bitmap(ID2D1RenderTarget* target,
                                const std::vector<std::uint32_t>& px,
                                int cols,
                                std::size_t rows) {
    ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(
            target->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(cols), static_cast<UINT32>(rows)),
                                 px.data(),
                                 static_cast<UINT32>(cols) * 4U,
                                 props,
                                 bmp.put()))) {
        return ComPtr<ID2D1Bitmap>();
    }
    return bmp;
}

} // namespace

bool AnsiColorLayer::build(ID2D1RenderTarget* target,
                           const Document& doc,
                           const ShadeLook& shades) {
    std::size_t widest = static_cast<std::size_t>(std::max(1, doc.columns));
    for (std::size_t r = first_; r < first_ + count_ && r < doc.lines.size(); ++r) {
        widest = std::max(widest, doc.lines[r].size());
    }
    cols_ = static_cast<int>(std::min<std::size_t>(widest, 4096));
    fg_ = make_bitmap(target, cell_pixels(doc, first_, count_, cols_, true), cols_, count_);
    bg_ = make_bitmap(target, cell_pixels(doc, first_, count_, cols_, false), cols_, count_);
    shade_ = make_bitmap(target, shade_pixels(doc, first_, count_, cols_, shades), cols_, count_);
    brush_.reset();
    if (!fg_ || !bg_ || !shade_ ||
        FAILED(target->CreateBitmapBrush(
            fg_.get(),
            D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP,
                                        D2D1_EXTEND_MODE_CLAMP,
                                        D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR),
            D2D1::BrushProperties(),
            brush_.put()))) {
        discard();
        return false;
    }
    return true;
}

bool AnsiColorLayer::prepare(ID2D1RenderTarget* target,
                             const Document& doc,
                             std::uint64_t generation,
                             std::size_t first,
                             std::size_t count,
                             const ShadeLook& shades) {
    if (target == nullptr || !doc.ansi || count == 0) {
        valid_ = false;
        return false;
    }
    if (valid_ && owner_ == target && generation_ == generation && first_ == first &&
        count_ == count && shade_key_ == shades.key) {
        return true;
    }
    owner_ = target;
    generation_ = generation;
    first_ = first;
    count_ = count;
    shade_key_ = shades.key;
    valid_ = build(target, doc, shades);
    return valid_;
}

D2D1_MATRIX_3X2_F
AnsiColorLayer::grid_transform(float base_x, float base_y, float cell_w, float row_h) const {
    return D2D1::Matrix3x2F::Scale(cell_w, row_h) *
           D2D1::Matrix3x2F::Translation(base_x, base_y + static_cast<float>(first_) * row_h);
}

void AnsiColorLayer::draw_background(
    ID2D1RenderTarget* target, float base_x, float base_y, float cell_w, float row_h) const {
    if (!valid_ || target == nullptr) {
        return;
    }
    const float top = base_y + static_cast<float>(first_) * row_h;
    const D2D1_RECT_F dst = D2D1::RectF(base_x,
                                        top,
                                        base_x + static_cast<float>(cols_) * cell_w,
                                        top + static_cast<float>(count_) * row_h);
    target->DrawBitmap(
        bg_.get(), dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr);
}

void AnsiColorLayer::draw_shade_smoothing(ID2D1RenderTarget* target,
                                          float base_x,
                                          float base_y,
                                          float cell_w,
                                          float row_h,
                                          float opacity) const {
    if (!valid_ || target == nullptr || opacity <= 0.0f) {
        return;
    }
    const float top = base_y + static_cast<float>(first_) * row_h;
    const D2D1_RECT_F dst = D2D1::RectF(base_x,
                                        top,
                                        base_x + static_cast<float>(cols_) * cell_w,
                                        top + static_cast<float>(count_) * row_h);
    target->DrawBitmap(shade_.get(),
                       dst,
                       std::min(1.0f, opacity),
                       D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                       nullptr);
}

ID2D1Brush*
AnsiColorLayer::foreground(float base_x, float base_y, float cell_w, float row_h) const {
    if (!valid_) {
        return nullptr;
    }
    brush_->SetTransform(grid_transform(base_x, base_y, cell_w, row_h));
    return brush_.get();
}

void AnsiColorLayer::discard() noexcept {
    fg_.reset();
    bg_.reset();
    shade_.reset();
    brush_.reset();
    owner_ = nullptr;
    valid_ = false;
}

} // namespace pmnfo
