#pragma once

#include <dwrite.h>

namespace pmnfo {

IDWriteFontCollection* get_embedded_font_collection(IDWriteFactory* write_factory);
void release_embedded_font_collection(IDWriteFactory* write_factory) noexcept;

} // namespace pmnfo
