#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace pmnfo {

struct RgbaColor {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
};

struct Palette {
    std::string name;
    RgbaColor background;
    RgbaColor foreground;
};

struct ResolvedColors {
    RgbaColor background;
    RgbaColor foreground;
};

const std::array<Palette, 37>& palettes() noexcept;
const Palette* find_palette(std::string_view name) noexcept;
ResolvedColors resolve_palette(const Palette& palette, bool inverted) noexcept;

} // namespace pmnfo
