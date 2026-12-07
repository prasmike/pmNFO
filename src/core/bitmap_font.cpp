#include "pmnfo/bitmap_font.h"

#include "embedded_fonts.h"

namespace pmnfo {

std::optional<std::size_t> find_glyph_index(BitmapFontId font, char32_t codepoint) noexcept {
    const auto& table = (font == BitmapFontId::vga) ? embedded_fonts::vga_codepoints
                                                    : embedded_fonts::topaz_codepoints;
    for (std::size_t i = 0; i < embedded_fonts::glyph_count; ++i) {
        if (table[i] == codepoint) {
            return i;
        }
    }
    return std::nullopt;
}

GlyphReference find_bitmap_glyph(BitmapFontId font, char32_t codepoint) noexcept {
    if (auto index = find_glyph_index(font, codepoint)) {
        const auto& bitmap =
            (font == BitmapFontId::vga) ? embedded_fonts::vga : embedded_fonts::topaz;
        return {&bitmap[*index * embedded_fonts::glyph_height], false};
    }
    if (font == BitmapFontId::topaz) {
        if (auto fallback = find_glyph_index(BitmapFontId::vga, codepoint)) {
            return {&embedded_fonts::vga[*fallback * embedded_fonts::glyph_height], true};
        }
    }
    return {nullptr, false};
}

} // namespace pmnfo
