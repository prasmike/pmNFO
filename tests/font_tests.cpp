#include "embedded_fonts.h"
#include "pmnfo/bitmap_font.h"
#include "test_support.h"

using pmnfo::BitmapFontId;
using pmnfo::find_bitmap_glyph;
using pmnfo::find_glyph_index;

void run_font_tests() {
    {
        TEST_ASSERT_EQ(pmnfo::embedded_fonts::glyph_width, 8u);
        TEST_ASSERT_EQ(pmnfo::embedded_fonts::glyph_height, 16u);
        TEST_ASSERT_EQ(pmnfo::embedded_fonts::glyph_count, 256u);
        TEST_ASSERT_EQ(pmnfo::embedded_fonts::bytes_per_font, 4096u);
    }

    {
        auto index = find_glyph_index(BitmapFontId::vga, U' ');
        TEST_ASSERT(index.has_value());
        TEST_ASSERT_EQ(index.value(), 0x20u);
    }

    {
        // CP437 box drawing character in VGA font.
        auto index = find_glyph_index(BitmapFontId::vga, U'\u2554');
        TEST_ASSERT(index.has_value());
        auto ref = find_bitmap_glyph(BitmapFontId::vga, U'\u2554');
        TEST_ASSERT(ref.bitmap != nullptr);
        TEST_ASSERT_EQ(ref.from_fallback, false);
    }

    {
        // Topaz contains Latin-1 'é' at index 0xE9.
        auto index = find_glyph_index(BitmapFontId::topaz, U'\u00E9');
        TEST_ASSERT(index.has_value());
        TEST_ASSERT_EQ(index.value(), 0xE9u);
    }

    {
        // Topaz does not contain CP437 box drawing; falls back to VGA.
        auto ref = find_bitmap_glyph(BitmapFontId::topaz, U'\u2550');
        TEST_ASSERT(ref.bitmap != nullptr);
        TEST_ASSERT_EQ(ref.from_fallback, true);
    }

    {
        // Missing glyph returns null bitmap.
        auto ref = find_bitmap_glyph(BitmapFontId::vga, U'\U0001D11E');
        TEST_ASSERT(ref.bitmap == nullptr);
    }
}
