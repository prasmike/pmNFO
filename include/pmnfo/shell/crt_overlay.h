#pragma once

#include "pmnfo/shell/com_ptr.h"

#include <d2d1.h>

namespace pmnfo {

// CRT Scanlines & Vignette: soft scanlines (3-device-pixel gradient profile, <= 28 % dark) laid
// out in device pixels and a corner vignette, fixed to the window (they do not scroll). Brushes are
// cached per render target.
class CrtOverlay {
  public:
    void discard() noexcept;
    // Scanlines over `area`, plus the vignette unless `vignette` is false (PNG export).
    void draw(ID2D1RenderTarget* target, const D2D1_RECT_F& area, bool vignette = true);

  private:
    bool ensure_brushes(ID2D1RenderTarget* target);
    bool ensure_vignette(ID2D1RenderTarget* target, const D2D1_RECT_F& area);

    ID2D1RenderTarget* owner_ = nullptr; // identity only
    ComPtr<ID2D1BitmapBrush> scanlines_;
    ComPtr<ID2D1RadialGradientBrush> vignette_;
    D2D1_RECT_F vignette_area_{};
};

} // namespace pmnfo
