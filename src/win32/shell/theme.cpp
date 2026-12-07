#include "pmnfo/shell/theme.h"

namespace pmnfo {

ThemeColors resolve_theme(bool is_dark) noexcept {
    if (is_dark) {
        return ThemeColors{0x1E1E24,
                           0x282830,
                           0x363642,
                           0x3D3D4A,
                           0x15A6F0,
                           0xE6E6EC,
                           0xD4D4DC,
                           0xB8B8C4,
                           0xFFFFFF,
                           0xFFFFFF,
                           0xE01B24,
                           0xFFFFFF};
    }
    return ThemeColors{0xF7F7F9,
                       0xEBEBEF,
                       0xD6D6DE,
                       0xC8C8D2,
                       0x15A6F0,
                       0x22222A,
                       0x24242C,
                       0x555562,
                       0x18181E,
                       0x000000,
                       0xE01B24,
                       0x000000};
}

D2D1_COLOR_F to_d2d_color(std::uint32_t rgb, float alpha) noexcept {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
                        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                        static_cast<float>(rgb & 0xFF) / 255.0f,
                        alpha);
}

} // namespace pmnfo
