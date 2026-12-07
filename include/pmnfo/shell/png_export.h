#pragma once

#include "pmnfo/document.h"
#include "pmnfo/settings.h"
#include "pmnfo/shell/theme.h"

#include <wincodec.h>
#include <windows.h>

#include <string>

namespace pmnfo {

// State of the effects at the moment of export.
struct ExportEffects {
    float time = 0.0f;      // effect time (seconds) the still frame is taken at
    bool background = true; // the colouring effect's reference background is shown
};

// Renders the complete document (full content width and height) with the current font,
// palette, invert, zoom and pixel-perfect settings and the current static effects as a still
// frame at `effects.time`: the colouring effect (background, glow), Drop Shadow, Phosphor Bloom,
// CRT Scanlines (without the vignette), Copper Bars and the Ocean Waves / Smooth Ripple
// displacement; window-anchored effects use the whole image as their window. Transient effects,
// selection and search highlights are not rendered. On failure `error` describes the problem
// and no partial file is left at `out_path`.
bool export_document_png(const Document& doc,
                         const Settings& settings,
                         const ThemeColors& theme,
                         const ExportEffects& effects,
                         const wchar_t* out_path,
                         std::wstring& error);

// Encodes a whole 32bpp PBGRA WIC bitmap (opaque content) as a PNG file.
bool write_wic_bitmap_png(IWICImagingFactory* wic,
                          IWICBitmap* bitmap,
                          const wchar_t* out_path,
                          std::wstring& error);

} // namespace pmnfo
