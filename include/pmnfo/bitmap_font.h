#pragma once

#include "embedded_fonts.h"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace pmnfo {

enum class BitmapFontId { vga, topaz };

struct GlyphReference {
    const std::uint8_t* bitmap = nullptr;
    bool from_fallback = false;
};

std::optional<std::size_t> find_glyph_index(BitmapFontId font, char32_t codepoint) noexcept;
GlyphReference find_bitmap_glyph(BitmapFontId font, char32_t codepoint) noexcept;

} // namespace pmnfo
