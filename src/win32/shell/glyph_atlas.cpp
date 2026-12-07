#include "pmnfo/shell/glyph_atlas.h"

#include "pmnfo/shell/offscreen_target.h"

#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace pmnfo {

namespace {

constexpr float phase_steps = 256.0f;

std::uint64_t entry_key(char32_t cp, int qx, int qy) noexcept {
    return (static_cast<std::uint64_t>(cp) << 18U) | (static_cast<std::uint64_t>(qx) << 9U) |
           static_cast<std::uint64_t>(qy);
}

} // namespace

bool GlyphAtlas::prepare(
    ID2D1RenderTarget* owner, BitmapFontId font, int cell_w, int row_h, int effect_key) {
    if (owner == nullptr || cell_w < 1 || row_h < 1) {
        return false;
    }
    if (owner_ == owner && font_ == font && cell_w_ == cell_w && row_h_ == row_h) {
        if (effect_key != effect_key_) {
            effect_key_ = effect_key;
            evict_all_phases();
        }
        return !failed_ && bitmap_;
    }
    discard();
    effect_key_ = effect_key;
    owner_ = owner;
    font_ = font;
    cell_w_ = cell_w;
    row_h_ = row_h;
    const D2D1_SIZE_U size = D2D1::SizeU(static_cast<UINT32>((cell_w + 1 + 2 * gutter) * slot_cols),
                                         static_cast<UINT32>((row_h + 1 + 2 * gutter) * slot_rows));
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    // Start fully transparent so the gutters stay empty.
    const std::vector<std::uint32_t> clear(static_cast<std::size_t>(size.width) * size.height, 0U);
    failed_ =
        FAILED(owner->CreateBitmap(size, clear.data(), size.width * 4U, props, bitmap_.put())) ||
        !bitmap_;
    return !failed_;
}

void GlyphAtlas::discard() noexcept {
    bitmap_.reset();
    owner_ = nullptr;
    cell_w_ = 0;
    row_h_ = 0;
    used_ = 0;
    failed_ = false;
    entries_.clear();
    phases_.clear();
    free_slots_.clear();
    checked_qy_ = -1.0f;
}

void GlyphAtlas::evict_phase(std::size_t index) {
    const std::uint64_t phase = static_cast<std::uint64_t>(phases_[index].key);
    for (auto it = entries_.begin(); it != entries_.end();) {
        if ((it->first & 0x3FFFFU) == phase) {
            free_slots_.insert(free_slots_.end(), it->second.slots.begin(), it->second.slots.end());
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
    phases_.erase(phases_.begin() + static_cast<std::ptrdiff_t>(index));
}

void GlyphAtlas::evict_all_phases() {
    while (!phases_.empty()) {
        evict_phase(phases_.size() - 1);
    }
}

// Marks a sub-pixel phase as used in this frame; a new one evicts the least recently used phase
// that was not used in this frame. False when all phases are busy (rectangle path).
bool GlyphAtlas::touch_phase(int phase) {
    std::size_t lru = phases_.size();
    for (std::size_t i = 0; i < phases_.size(); ++i) {
        if (phases_[i].key == phase) {
            phases_[i].last_frame = frame_;
            return true;
        }
        if (phases_[i].last_frame < frame_ &&
            (lru == phases_.size() || phases_[i].last_frame < phases_[lru].last_frame)) {
            lru = i;
        }
    }
    if (static_cast<int>(phases_.size()) >= max_phases) {
        if (lru == phases_.size()) {
            return false;
        }
        evict_phase(lru);
    }
    phases_.push_back({phase, frame_});
    return true;
}

D2D1_RECT_F GlyphAtlas::slot_rect(int slot) const noexcept {
    const float x = static_cast<float>((slot % slot_cols) * (cell_w_ + 1 + 2 * gutter) + gutter);
    const float y = static_cast<float>((slot / slot_cols) * (row_h_ + 1 + 2 * gutter) + gutter);
    return D2D1::RectF(
        x, y, x + static_cast<float>(cell_w_ + 1), y + static_cast<float>(row_h_ + 1));
}

bool GlyphAtlas::upload_layer(const std::vector<std::uint8_t>& layer, int slot) {
    std::vector<std::uint32_t> pixels(layer.size());
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = layer[i] != 0 ? 0xFFFFFFFFU : 0U;
    }
    const D2D1_RECT_F r = slot_rect(slot);
    const D2D1_RECT_U dst = D2D1::RectU(static_cast<UINT32>(r.left),
                                        static_cast<UINT32>(r.top),
                                        static_cast<UINT32>(r.right),
                                        static_cast<UINT32>(r.bottom));
    return SUCCEEDED(
        bitmap_->CopyFromMemory(&dst, pixels.data(), static_cast<UINT32>(cell_w_ + 1) * 4U));
}

const GlyphAtlas::Entry* GlyphAtlas::find_or_add(char32_t cp, int qx, int qy) {
    const int phase = qx * 512 + qy;
    // The integer phase is always allowed; sub-pixel phases are limited per frame.
    if (phase != 0 && !touch_phase(phase)) {
        return nullptr; // more new offsets in this frame than phases (Ocean): rectangle path
    }
    const std::uint64_t key = entry_key(cp, qx, qy);
    const auto it = entries_.find(key);
    if (it != entries_.end()) {
        return &it->second;
    }
    const GlyphReference glyph = find_bitmap_glyph(font_, cp);
    const int free_total = static_cast<int>(free_slots_.size()) + slot_cols * slot_rows - used_;
    if (glyph.bitmap == nullptr ||
        !rasterize_glyph_layers(glyph.bitmap,
                                cell_w_,
                                row_h_,
                                static_cast<float>(qx) / phase_steps,
                                static_cast<float>(qy) / phase_steps,
                                scratch_) ||
        static_cast<int>(scratch_.layers.size()) > free_total) {
        return nullptr; // atlas full: rectangle path
    }
    Entry entry;
    for (const auto& layer : scratch_.layers) {
        int slot = used_;
        if (!free_slots_.empty()) {
            slot = free_slots_.back();
            free_slots_.pop_back();
        } else {
            ++used_;
        }
        entry.slots.push_back(slot);
        if (!upload_layer(layer, slot)) {
            free_slots_.insert(free_slots_.end(), entry.slots.begin(), entry.slots.end());
            return nullptr;
        }
    }
    ++rasterised_;
    return &entries_.emplace(key, std::move(entry)).first->second;
}

// The quantised phase reproduces the rectangle path only when every rectangle edge of the
// exact position falls on the same pixel; the row check is cached because all glyphs of a line
// share it.
bool GlyphAtlas::exact_phase(float x, int ix, float qx, float y, int iy, float qy) noexcept {
    const float px_w = static_cast<float>(cell_w_) / 8.0f;
    const float px_h = static_cast<float>(row_h_) / 16.0f;
    if (x != std::floor(x) && !phase_x_matches(x, ix, qx, px_w)) {
        return false;
    }
    if (y == std::floor(y)) {
        return true;
    }
    if (y != checked_y_ || iy != checked_iy_ || qy != checked_qy_) {
        checked_y_ = y;
        checked_iy_ = iy;
        checked_qy_ = qy;
        checked_y_ok_ = phase_y_matches(y, iy, qy, px_h);
    }
    return checked_y_ok_;
}

bool GlyphAtlas::draw(
    ID2D1RenderTarget* target, ID2D1Brush* brush, char32_t cp, float gx, float gy) {
    if (failed_ || !bitmap_ || target == nullptr || brush == nullptr) {
        return false;
    }
    D2D1_MATRIX_3X2_F m{};
    target->GetTransform(&m);
    const bool scaled = m._11 != 1.0f || m._22 != 1.0f || m._12 != 0.0f || m._21 != 0.0f;
    // Scaled glow copies resample the mask like the rectangles; unscaled glyphs are split into
    // a whole device pixel and a sub-pixel phase.
    int ix = 0;
    int iy = 0;
    const float qx = scaled ? 0.0f : split_phase(gx + m._31, ix);
    const float qy = scaled ? 0.0f : split_phase(gy + m._32, iy);
    const bool phased = qx != 0.0f || qy != 0.0f;
    if (!scaled && !exact_phase(gx + m._31, ix, qx, gy + m._32, iy, qy)) {
        return false;
    }
    const Entry* entry =
        find_or_add(cp, static_cast<int>(qx * phase_steps), static_cast<int>(qy * phase_steps));
    if (entry == nullptr) {
        return false;
    }
    const float x = scaled ? gx : static_cast<float>(ix) - m._31;
    const float y = scaled ? gy : static_cast<float>(iy) - m._32;
    const D2D1_RECT_F dst =
        D2D1::RectF(x, y, x + static_cast<float>(cell_w_ + 1), y + static_cast<float>(row_h_ + 1));
    const D2D1_ANTIALIAS_MODE prev = target->GetAntialiasMode();
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED); // required by FillOpacityMask
    for (const int slot : entry->slots) {
        target->FillOpacityMask(
            bitmap_.get(), brush, D2D1_OPACITY_MASK_CONTENT_GRAPHICS, dst, slot_rect(slot));
    }
    target->SetAntialiasMode(prev);
    ++draws_;
    phase_draws_ += phased ? 1 : 0;
    return true;
}

namespace {

// Left half red, right half transparent in the 4 x 4 self-test bitmap.
bool mask_result_ok(IWICBitmap* bmp) {
    const WICRect rect = {0, 0, 4, 4};
    ComPtr<IWICBitmapLock> lock;
    UINT stride = 0;
    UINT size = 0;
    BYTE* data = nullptr;
    if (FAILED(bmp->Lock(&rect, WICBitmapLockRead, lock.put())) || !lock ||
        FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &data)) ||
        data == nullptr || stride < 16U || size < stride * 3U + 16U) {
        return false;
    }
    const auto px = [&](UINT x, UINT y) {
        const BYTE* p = data + y * stride + x * 4U;
        return (static_cast<std::uint32_t>(p[3]) << 24U) |
               (static_cast<std::uint32_t>(p[2]) << 16U) |
               (static_cast<std::uint32_t>(p[1]) << 8U) | p[0];
    };
    return px(0, 1) == 0xFFFF0000U && px(1, 2) == 0xFFFF0000U && px(2, 1) == 0U && px(3, 2) == 0U;
}

// Draws a 4 x 4 mask (left half opaque) with a red brush into a software WIC target and checks
// the pixels: red on the left, transparent on the right.
bool fill_opacity_mask_paints() {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<ID2D1RenderTarget> rt;
    if (!create_wic_factory(wic) || !create_d2d_factory(d2d) ||
        !create_wic_target(wic.get(),
                           d2d.get(),
                           4,
                           4,
                           offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, 0.0f),
                           bmp,
                           rt)) {
        return false;
    }
    std::array<std::uint32_t, 16> mask{};
    for (std::size_t i = 0; i < mask.size(); ++i) {
        mask[i] = (i % 4) < 2 ? 0xFFFFFFFFU : 0U;
    }
    ComPtr<ID2D1Bitmap> mask_bmp;
    ComPtr<ID2D1SolidColorBrush> red;
    const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(4, 4), mask.data(), 16U, bp, mask_bmp.put())) ||
        FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 0.0f, 0.0f, 1.0f), red.put()))) {
        return false;
    }
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    const D2D1_RECT_F r = D2D1::RectF(0.0f, 0.0f, 4.0f, 4.0f);
    rt->FillOpacityMask(mask_bmp.get(), red.get(), D2D1_OPACITY_MASK_CONTENT_GRAPHICS, r, r);
    if (FAILED(rt->EndDraw())) {
        return false;
    }
    return mask_result_ok(bmp.get());
}

} // namespace

bool glyph_atlas_supported() {
    static const bool supported = [] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool ok = fill_opacity_mask_paints();
        if (SUCCEEDED(co)) {
            CoUninitialize();
        }
        return ok;
    }();
    return supported;
}

} // namespace pmnfo
