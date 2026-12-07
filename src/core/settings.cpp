#include "pmnfo/settings.h"

#include "pmnfo/palette.h"

#include <algorithm>

namespace pmnfo {

Settings make_default_settings() {
    return Settings{};
}

void sanitize_settings(Settings& settings) noexcept {
    settings.volume_percent = std::clamp(settings.volume_percent, 0, 100);
    settings.zoom_percent = std::clamp(settings.zoom_percent, 25, 400);
    settings.window_width = std::clamp(settings.window_width, 640, 7680);
    settings.window_height = std::clamp(settings.window_height, 480, 4320);
    const int speed_val = static_cast<int>(settings.scroll_speed);
    if (speed_val < 0 || speed_val > 3) {
        settings.scroll_speed = ScrollSpeed::normal;
    }
    const int consent_val = static_cast<int>(settings.online_music_consent);
    if (consent_val < 0 || consent_val > 2) {
        settings.online_music_consent = OnlineMusicConsent::allow_once;
    }
    const int shade_val = static_cast<int>(settings.ansi_shade_mode);
    if (shade_val < 0 || shade_val > 2) {
        settings.ansi_shade_mode = AnsiShadeMode::always_smooth;
    }
    if (settings.recent_files.size() > 10) {
        settings.recent_files.resize(10);
    }
    if (find_palette(settings.palette_name) == nullptr) {
        settings.palette_name = "Default";
    }
    apply_color_effect_exclusivity(settings);
}

const std::array<bool Settings::*, 11>& color_effect_flags() noexcept {
    static const std::array<bool Settings::*, 11> flags = {&Settings::fx_gradient_words,
                                                           &Settings::fx_liquid_dream,
                                                           &Settings::fx_summer_flames,
                                                           &Settings::fx_hologram_panda,
                                                           &Settings::fx_matrix_flow,
                                                           &Settings::fx_blooming_spring,
                                                           &Settings::fx_rainbow_hearts,
                                                           &Settings::fx_rolling_chrome,
                                                           &Settings::fx_smooth_ripple,
                                                           &Settings::fx_arcade_nights,
                                                           &Settings::fx_ocean_waves};
    return flags;
}

void apply_color_effect_exclusivity(Settings& settings) noexcept {
    bool kept = false;
    for (bool Settings::* flag : color_effect_flags()) {
        if (settings.*flag) {
            settings.*flag = !kept;
            kept = true;
        }
    }
}

void disable_animated_effects(Settings& settings) noexcept {
    for (bool Settings::* flag : color_effect_flags()) {
        settings.*flag = false;
    }
    settings.fx_bad_dreams = false;
    settings.fx_playing_with_water = false;
}

void toggle_effect(Settings& settings, bool Settings::* flag) noexcept {
    const bool enable = !(settings.*flag);
    const auto& colors = color_effect_flags();
    if (enable && std::find(colors.begin(), colors.end(), flag) != colors.end()) {
        for (bool Settings::* other : colors) {
            settings.*other = false;
        }
    }
    settings.*flag = enable;
}

} // namespace pmnfo
