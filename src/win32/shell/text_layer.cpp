#include "pmnfo/shell/text_layer.h"

#include <utility>

namespace pmnfo {

namespace {

bool same_size(const TextLayerKey& a, const TextLayerKey& b) noexcept {
    return a.width_px == b.width_px && a.height_px == b.height_px;
}

ComPtr<ID2D1BitmapRenderTarget>
create_mask_target(ID2D1RenderTarget* owner, int w, int h, float sx, float sy) {
    const D2D1_SIZE_U px = D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h));
    const D2D1_SIZE_F dips = D2D1::SizeF(static_cast<float>(w) / sx, static_cast<float>(h) / sy);
    for (const DXGI_FORMAT format : {DXGI_FORMAT_A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM}) {
        const D2D1_PIXEL_FORMAT pf = D2D1::PixelFormat(format, D2D1_ALPHA_MODE_PREMULTIPLIED);
        ComPtr<ID2D1BitmapRenderTarget> rt;
        if (SUCCEEDED(owner->CreateCompatibleRenderTarget(
                &dips, &px, &pf, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, rt.put())) &&
            rt) {
            return rt;
        }
    }
    return {};
}

} // namespace

bool TextLayer::create_bands(ID2D1RenderTarget* owner) {
    bands_.clear();
    if (key_.width_px <= 0 || key_.width_px > max_band_px || key_.height_px <= 0) {
        return false;
    }
    for (const auto& [top, bottom] : layer_bands(key_.height_px, max_band_px)) {
        Band band;
        band.top = top;
        band.bottom = bottom;
        band.rt = create_mask_target(owner, key_.width_px, bottom - top, sx_, sy_);
        if (!band.rt) {
            bands_.clear();
            return false;
        }
        bands_.push_back(std::move(band));
    }
    return true;
}

bool TextLayer::draw_band(Band& band, const DrawTextFn& draw) {
    ID2D1BitmapRenderTarget* rt = band.rt.get();
    ComPtr<ID2D1SolidColorBrush> white;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), white.put())) ||
        !white) {
        return false;
    }
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    // Layer pixel (0, 0) of this band is document device pixel (origin, origin + top).
    rt->SetTransform(
        D2D1::Matrix3x2F::Translation(-static_cast<float>(key_.origin_x) / sx_,
                                      -static_cast<float>(key_.origin_y + band.top) / sy_));
    rt->SetTextAntialiasMode(key_.pixel_perfect ? D2D1_TEXT_ANTIALIAS_MODE_ALIASED
                                                : D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    // The screen's mode: bitmap glyphs at fractional positions and rectangle glyphs need it.
    rt->SetAntialiasMode(key_.pixel_perfect ? D2D1_ANTIALIAS_MODE_ALIASED
                                            : D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    draw(rt, white.get());
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    band.bitmap.reset();
    return SUCCEEDED(rt->EndDraw()) && SUCCEEDED(rt->GetBitmap(band.bitmap.put())) && band.bitmap;
}

bool TextLayer::update(ID2D1RenderTarget* owner, const TextLayerKey& key, const DrawTextFn& draw) {
    if (owner == nullptr) {
        valid_ = false;
        return false;
    }
    if (valid_ && owner == owner_ && key == key_) {
        return true;
    }
    float dpi_x = 96.0f;
    float dpi_y = 96.0f;
    owner->GetDpi(&dpi_x, &dpi_y);
    const bool recreate = owner != owner_ || !same_size(key, key_) || bands_.empty() ||
                          sx_ != dpi_x / 96.0f || sy_ != dpi_y / 96.0f;
    owner_ = owner;
    key_ = key;
    sx_ = dpi_x / 96.0f;
    sy_ = dpi_y / 96.0f;
    valid_ = !recreate || create_bands(owner);
    for (Band& band : bands_) {
        valid_ = valid_ && draw_band(band, draw);
    }
    builds_ += valid_ ? 1 : 0;
    return valid_;
}

void TextLayer::fill(ID2D1RenderTarget* target, ID2D1Brush* brush, int ox_px, int oy_px) {
    if (!valid_ || target == nullptr || brush == nullptr) {
        return;
    }
    const D2D1_ANTIALIAS_MODE prev = target->GetAntialiasMode();
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED); // required by FillOpacityMask
    for (const Band& band : bands_) {
        const float w = static_cast<float>(key_.width_px) / sx_;
        const float h = static_cast<float>(band.bottom - band.top) / sy_;
        const float x = static_cast<float>(key_.origin_x + ox_px) / sx_;
        const float y = static_cast<float>(key_.origin_y + band.top + oy_px) / sy_;
        const D2D1_RECT_F dst = D2D1::RectF(x, y, x + w, y + h);
        const D2D1_RECT_F src = D2D1::RectF(0.0f, 0.0f, w, h);
        target->FillOpacityMask(
            band.bitmap.get(), brush, D2D1_OPACITY_MASK_CONTENT_GRAPHICS, dst, src);
        ++fills_;
    }
    target->SetAntialiasMode(prev);
}

void TextLayer::discard() noexcept {
    bands_.clear();
    owner_ = nullptr;
    key_ = TextLayerKey{};
    valid_ = false;
}

} // namespace pmnfo
