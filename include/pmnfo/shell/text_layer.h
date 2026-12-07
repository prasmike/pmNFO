#pragma once

#include "pmnfo/shell/com_ptr.h"
#include "pmnfo/text_layer_math.h"

#include <d2d1.h>

#include <functional>
#include <vector>

namespace pmnfo {

// A frame's text drawn once in white into an alpha mask (A8; BGRA if A8 fails), anchored at a
// whole device pixel of the document view. Effect passes draw it with FillOpacityMask instead of
// drawing every glyph again; taller layers are split into bands of at most 4096 px.
class TextLayer {
  public:
    using DrawTextFn = std::function<void(ID2D1RenderTarget*, ID2D1Brush*)>;

    // Readies the layer for `key` (origin and size in device pixels) and redraws it with `draw`
    // (document coordinates in DIPs, white brush) unless the previous frame's layer has the same
    // key. Returns false when the layer is unavailable this frame.
    bool update(ID2D1RenderTarget* owner, const TextLayerKey& key, const DrawTextFn& draw);
    // Fills the layer with `brush` at a whole-pixel offset; `target` may carry a transform
    // (downscaled glow layers), its antialias mode is set to aliased for the fill.
    void fill(ID2D1RenderTarget* target, ID2D1Brush* brush, int ox_px, int oy_px);
    void discard() noexcept;

    bool valid() const noexcept {
        return valid_;
    }
    long builds() const noexcept {
        return builds_;
    }
    long fills() const noexcept {
        return fills_;
    }

    static constexpr int max_band_px = 4096;

  private:
    struct Band {
        int top = 0; // first row in the layer (device pixels)
        int bottom = 0;
        ComPtr<ID2D1BitmapRenderTarget> rt;
        ComPtr<ID2D1Bitmap> bitmap;
    };
    bool create_bands(ID2D1RenderTarget* owner);
    bool draw_band(Band& band, const DrawTextFn& draw);

    std::vector<Band> bands_;
    ID2D1RenderTarget* owner_ = nullptr; // identity only
    TextLayerKey key_{};
    float sx_ = 1.0f; // device pixels per DIP
    float sy_ = 1.0f;
    bool valid_ = false;
    long builds_ = 0;
    long fills_ = 0;
};

} // namespace pmnfo
