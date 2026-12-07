#include "pmnfo/palette.h"

namespace pmnfo {
namespace {

constexpr RgbaColor from_hex(std::uint32_t hex) noexcept {
    return {static_cast<std::uint8_t>((hex >> 16) & 0xFF),
            static_cast<std::uint8_t>((hex >> 8) & 0xFF),
            static_cast<std::uint8_t>(hex & 0xFF),
            255};
}

const std::array<Palette, 37> palette_table = {{
    {"1-Bit Chill", from_hex(0x110c22), from_hex(0xc3dce5)},
    {"1-Bit Dark Ages", from_hex(0x393442), from_hex(0xf7f4e6)},
    {"1-Bit GB", from_hex(0x97bfa4), from_hex(0x18232e)},
    {"1-Bit Monitor Glow", from_hex(0x222323), from_hex(0xf0f6f0)},
    {"1-Bit Pink Dark", from_hex(0x28333f), from_hex(0xe064ca)},
    {"4AM", from_hex(0xe6d4be), from_hex(0x352b30)},
    {"BitBee", from_hex(0x292b30), from_hex(0xcfab4a)},
    {"Casio Basic", from_hex(0x000000), from_hex(0x83b07e)},
    {"Cornsole2", from_hex(0x6495ed), from_hex(0xfff8dc)},
    {"COS's SeptemBit 25", from_hex(0x454d5e), from_hex(0xc5cddb)},
    {"Default", from_hex(0x000000), from_hex(0xcccccc)},
    {"Game Boy Nostalgia", from_hex(0xd0d058), from_hex(0x405010)},
    {"Gato Roboto - Coffee Stain", from_hex(0x280e0b), from_hex(0xffecc9)},
    {"Gato Roboto Goop", from_hex(0x210009), from_hex(0x00ffae)},
    {"Gato Roboto Soft", from_hex(0x363636), from_hex(0xececec)},
    {"Generic Milk Carton", from_hex(0xf5f4e9), from_hex(0x5b88e2)},
    {"IBM 51", from_hex(0x323c39), from_hex(0xd3c9a1)},
    {"Mac Paint", from_hex(0x8bc8fe), from_hex(0x051b2c)},
    {"Mumblebee", from_hex(0x334455), from_hex(0xffbb33)},
    {"Neon City", from_hex(0x05060f), from_hex(0x2bffe0)},
    {"Neon Dawn", from_hex(0x37313c), from_hex(0xed2146)},
    {"Neon Moonlight", from_hex(0x37313c), from_hex(0xf63090)},
    {"Noire Truth", from_hex(0xc6baac), from_hex(0x1e1c32)},
    {"Obra Dinn - IBM 5151", from_hex(0x25342f), from_hex(0x01eb5f)},
    {"Obra Dinn - IBM 8503", from_hex(0x2e3037), from_hex(0xebe5ce)},
    {"Obra Dinn - Zenith ZVM 1240", from_hex(0x3f291e), from_hex(0xfdca55)},
    {"Paperback-2", from_hex(0xb8c2b9), from_hex(0x382b26)},
    {"Pastelito2", from_hex(0x4b475c), from_hex(0xd7dedc)},
    {"Pixel Ink", from_hex(0x3e232c), from_hex(0xedf6d6)},
    {"Red On Black On Red", from_hex(0x392429), from_hex(0x773c30)},
    {"Runes & Spells", from_hex(0x000412), from_hex(0xd9b982)},
    {"TY Abrupt Horror 2", from_hex(0x95a17d), from_hex(0x4a4126)},
    {"Underdark", from_hex(0x30303b), from_hex(0x6b6b88)},
    {"Virtual Boy", from_hex(0x000000), from_hex(0xef0000)},
    {"Y'S Flowers And Asbestos", from_hex(0xc62b69), from_hex(0xedf4ff)},
    {"Y's Neutral Green", from_hex(0x004c3d), from_hex(0xffeaf9)},
    {"Y's Post-Apocalyptic Sunset", from_hex(0x1d0f44), from_hex(0xf44e38)},
}};

} // namespace

const std::array<Palette, 37>& palettes() noexcept {
    return palette_table;
}

const Palette* find_palette(std::string_view name) noexcept {
    for (const auto& palette : palette_table) {
        if (palette.name == name) {
            return &palette;
        }
    }
    return nullptr;
}

ResolvedColors resolve_palette(const Palette& palette, bool inverted) noexcept {
    if (inverted) {
        return {palette.foreground, palette.background};
    }
    return {palette.background, palette.foreground};
}

} // namespace pmnfo
