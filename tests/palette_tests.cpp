#include "pmnfo/palette.h"
#include "test_support.h"

#include <array>
#include <string_view>

using pmnfo::find_palette;
using pmnfo::Palette;
using pmnfo::palettes;
using pmnfo::resolve_palette;

namespace {

constexpr std::array<std::string_view, 37> expected_names = {
    "1-Bit Chill",
    "1-Bit Dark Ages",
    "1-Bit GB",
    "1-Bit Monitor Glow",
    "1-Bit Pink Dark",
    "4AM",
    "BitBee",
    "Casio Basic",
    "Cornsole2",
    "COS's SeptemBit 25",
    "Default",
    "Game Boy Nostalgia",
    "Gato Roboto - Coffee Stain",
    "Gato Roboto Goop",
    "Gato Roboto Soft",
    "Generic Milk Carton",
    "IBM 51",
    "Mac Paint",
    "Mumblebee",
    "Neon City",
    "Neon Dawn",
    "Neon Moonlight",
    "Noire Truth",
    "Obra Dinn - IBM 5151",
    "Obra Dinn - IBM 8503",
    "Obra Dinn - Zenith ZVM 1240",
    "Paperback-2",
    "Pastelito2",
    "Pixel Ink",
    "Red On Black On Red",
    "Runes & Spells",
    "TY Abrupt Horror 2",
    "Underdark",
    "Virtual Boy",
    "Y'S Flowers And Asbestos",
    "Y's Neutral Green",
    "Y's Post-Apocalyptic Sunset",
};

} // namespace

void run_palette_tests() {
    {
        const auto& table = palettes();
        TEST_ASSERT_EQ(table.size(), expected_names.size());
        for (std::size_t i = 0; i < expected_names.size(); ++i) {
            TEST_ASSERT_EQ(table[i].name, expected_names[i]);
        }
    }

    {
        const auto* palette = find_palette("Default");
        TEST_ASSERT(palette != nullptr);
        TEST_ASSERT_EQ(palette->background.r, 0u);
        TEST_ASSERT_EQ(palette->background.g, 0u);
        TEST_ASSERT_EQ(palette->background.b, 0u);
        TEST_ASSERT_EQ(palette->foreground.r, 204u);
        TEST_ASSERT_EQ(palette->foreground.g, 204u);
        TEST_ASSERT_EQ(palette->foreground.b, 204u);
    }

    {
        const auto* palette = find_palette("Neon City");
        TEST_ASSERT(palette != nullptr);
        TEST_ASSERT_EQ(palette->background.r, 0x05u);
        TEST_ASSERT_EQ(palette->background.g, 0x06u);
        TEST_ASSERT_EQ(palette->background.b, 0x0Fu);
        TEST_ASSERT_EQ(palette->foreground.r, 0x2Bu);
        TEST_ASSERT_EQ(palette->foreground.g, 0xFFu);
        TEST_ASSERT_EQ(palette->foreground.b, 0xE0u);
    }

    {
        const auto* palette = find_palette("Game Boy Nostalgia");
        TEST_ASSERT(palette != nullptr);
        TEST_ASSERT_EQ(palette->background.r, 0xD0u);
        TEST_ASSERT_EQ(palette->background.g, 0xD0u);
        TEST_ASSERT_EQ(palette->background.b, 0x58u);
        TEST_ASSERT_EQ(palette->foreground.r, 0x40u);
        TEST_ASSERT_EQ(palette->foreground.g, 0x50u);
        TEST_ASSERT_EQ(palette->foreground.b, 0x10u);
    }

    {
        TEST_ASSERT(find_palette("Nonexistent") == nullptr);
    }

    {
        const auto* palette = find_palette("Default");
        auto resolved = resolve_palette(*palette, false);
        TEST_ASSERT_EQ(resolved.background.r, 0u);
        TEST_ASSERT_EQ(resolved.foreground.r, 204u);

        auto inverted = resolve_palette(*palette, true);
        TEST_ASSERT_EQ(inverted.background.r, 204u);
        TEST_ASSERT_EQ(inverted.foreground.r, 0u);
    }
}
