#pragma once

#include <cstdint>
#include <d2d1.h>

namespace pmnfo {

struct ThemeColors {
    std::uint32_t bg;
    std::uint32_t titleBg;
    std::uint32_t divider;
    std::uint32_t border;
    std::uint32_t accent;
    std::uint32_t titleText;
    std::uint32_t nfoText;
    std::uint32_t btnIcon;
    std::uint32_t btnIconHover;
    std::uint32_t btnHoverCircle;
    std::uint32_t closeHoverCircle;
    std::uint32_t overlayBase;
};

ThemeColors resolve_theme(bool is_dark) noexcept;

D2D1_COLOR_F to_d2d_color(std::uint32_t rgb, float alpha = 1.0f) noexcept;

} // namespace pmnfo
