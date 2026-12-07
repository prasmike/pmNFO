#pragma once

#include "pmnfo/shell/com_ptr.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

namespace pmnfo {

// Factories and WIC bitmap render targets for offscreen rendering (screenshots, probes and
// checks). Every function returns false when a step fails and leaves no partial result to use.

bool create_wic_factory(ComPtr<IWICImagingFactory>& out) noexcept;
// Single-threaded Direct2D factory.
bool create_d2d_factory(ComPtr<ID2D1Factory>& out) noexcept;
// Shared DirectWrite factory.
bool create_dwrite_factory(ComPtr<IDWriteFactory>& out) noexcept;

// Premultiplied BGRA target properties; a dpi of 0 keeps Direct2D's default.
D2D1_RENDER_TARGET_PROPERTIES offscreen_target_properties(D2D1_RENDER_TARGET_TYPE type,
                                                          float dpi) noexcept;

// A width x height 32bpp premultiplied BGRA WIC bitmap and a render target drawing into it.
bool create_wic_target(IWICImagingFactory* wic,
                       ID2D1Factory* d2d,
                       UINT width,
                       UINT height,
                       const D2D1_RENDER_TARGET_PROPERTIES& props,
                       ComPtr<IWICBitmap>& bitmap,
                       ComPtr<ID2D1RenderTarget>& target) noexcept;

} // namespace pmnfo
