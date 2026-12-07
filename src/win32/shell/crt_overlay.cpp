#include "pmnfo/shell/crt_overlay.h"

#include "pmnfo/fx_field.h"

#include <array>
#include <cmath>
#include <cstdint>

namespace pmnfo {

namespace {

// Soft scanline profile over a 3-device-pixel period: clear, half dark, dark (never > 30 %).
constexpr std::array<float, crt_scanline_period_px> scanline_profile = {0.0f, 0.12f, 0.28f};
constexpr float vignette_alpha = 0.45f;

std::uint32_t premultiplied(std::uint32_t rgb, float alpha) noexcept {
    const auto a = static_cast<std::uint32_t>(alpha * 255.0f + 0.5f);
    const auto ch = [a](std::uint32_t v) { return (v * a + 127U) / 255U; };
    return (a << 24U) | (ch((rgb >> 16U) & 0xFFU) << 16U) | (ch((rgb >> 8U) & 0xFFU) << 8U) |
           ch(rgb & 0xFFU);
}

// Wrapping bitmap brush from a tiny premultiplied BGRA pattern.
ComPtr<ID2D1BitmapBrush>
make_pattern_brush(ID2D1RenderTarget* target, const std::uint32_t* pixels, UINT32 w, UINT32 h) {
    ComPtr<ID2D1Bitmap> bitmap;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(target->CreateBitmap(D2D1::SizeU(w, h), pixels, w * 4U, props, bitmap.put())) ||
        !bitmap) {
        return {};
    }
    ComPtr<ID2D1BitmapBrush> brush;
    if (FAILED(target->CreateBitmapBrush(
            bitmap.get(),
            D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP,
                                        D2D1_EXTEND_MODE_WRAP,
                                        D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR),
            brush.put()))) {
        return {};
    }
    return brush;
}

} // namespace

void CrtOverlay::discard() noexcept {
    scanlines_.reset();
    vignette_.reset();
    owner_ = nullptr;
}

bool CrtOverlay::ensure_brushes(ID2D1RenderTarget* target) {
    if (owner_ != target) {
        discard();
        owner_ = target;
    }
    if (!scanlines_) {
        std::array<std::uint32_t, scanline_profile.size()> rows{};
        for (std::size_t i = 0; i < rows.size(); ++i) {
            rows[i] = premultiplied(0x000000, scanline_profile[i]);
        }
        scanlines_ = make_pattern_brush(target, rows.data(), 1U, static_cast<UINT32>(rows.size()));
    }
    return static_cast<bool>(scanlines_);
}

bool CrtOverlay::ensure_vignette(ID2D1RenderTarget* target, const D2D1_RECT_F& area) {
    const bool same_area = vignette_area_.left == area.left && vignette_area_.top == area.top &&
                           vignette_area_.right == area.right &&
                           vignette_area_.bottom == area.bottom;
    if (vignette_ && same_area) {
        return true;
    }
    vignette_.reset();
    const std::array<D2D1_GRADIENT_STOP, 3> stops = {{
        {0.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)},
        {0.6f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)},
        {1.0f, D2D1::ColorF(0.0f, 0.0f, 0.0f, vignette_alpha)},
    }};
    ComPtr<ID2D1GradientStopCollection> collection;
    if (FAILED(target->CreateGradientStopCollection(
            stops.data(), static_cast<UINT32>(stops.size()), collection.put()))) {
        return false;
    }
    const float cx = (area.left + area.right) * 0.5f;
    const float cy = (area.top + area.bottom) * 0.5f;
    const float rx = (area.right - area.left) * 0.5f * 1.42f; // reaches the corners
    const float ry = (area.bottom - area.top) * 0.5f * 1.42f;
    if (FAILED(target->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rx, ry),
            collection.get(),
            vignette_.put()))) {
        vignette_.reset();
        return false;
    }
    vignette_area_ = area;
    return true;
}

void CrtOverlay::draw(ID2D1RenderTarget* target, const D2D1_RECT_F& area, bool vignette) {
    if (target == nullptr || area.right <= area.left || area.bottom <= area.top ||
        !ensure_brushes(target)) {
        return;
    }
    // The raster is laid out in device pixels with an identity transform, so one pattern row is
    // exactly one device row at any DPI or scroll offset and cannot shimmer.
    D2D1_MATRIX_3X2_F prev_transform{};
    target->GetTransform(&prev_transform);
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    target->GetDpi(&dpi_x, &dpi_y);
    const float px = dpi_y > 0.0f ? dpi_y / 96.0f : 1.0f; // device pixels per DIP
    const auto apply = [&prev_transform](float x, float y) {
        return D2D1::Point2F(x * prev_transform._11 + y * prev_transform._21 + prev_transform._31,
                             x * prev_transform._12 + y * prev_transform._22 + prev_transform._32);
    };
    const D2D1_POINT_2F tl = apply(area.left, area.top);
    const D2D1_POINT_2F br = apply(area.right, area.bottom);
    const D2D1_RECT_F device = D2D1::RectF(std::round(tl.x * px) / px,
                                           std::round(tl.y * px) / px,
                                           std::round(br.x * px) / px,
                                           std::round(br.y * px) / px);
    target->SetTransform(D2D1::Matrix3x2F::Identity());
    scanlines_->SetTransform(D2D1::Matrix3x2F::Scale(1.0f / px, 1.0f / px) *
                             D2D1::Matrix3x2F::Translation(device.left, device.top));
    const D2D1_ANTIALIAS_MODE prev = target->GetAntialiasMode();
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    target->FillRectangle(device, scanlines_.get());
    target->SetAntialiasMode(prev);
    target->SetTransform(prev_transform);
    if (vignette && ensure_vignette(target, area)) {
        target->FillRectangle(area, vignette_.get());
    }
}

} // namespace pmnfo
