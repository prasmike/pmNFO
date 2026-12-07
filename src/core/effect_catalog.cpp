#include "pmnfo/effect_catalog.h"

namespace pmnfo {

const std::array<EffectToggle, effect_toggle_count>& effect_toggles() noexcept {
    static const std::array<EffectToggle, effect_toggle_count> table = {{
        {L"Auto Scroll", &Settings::fx_auto_scroll, L'A', false},
        // Combinable effects, A-Z.
        {L"Audio-Reactive Ripple", &Settings::fx_audio_pulse, L'U', true},
        {L"Bad Dreams", &Settings::fx_bad_dreams, L'B', true},
        {L"Copper Bars (Raster)", &Settings::fx_copper_bars, L'O', true},
        {L"CRT Scanlines & Vignette", &Settings::fx_scanlines, L'T', true},
        {L"Drop Shadow", &Settings::fx_drop_shadow, L'D', true},
        {L"Phosphor Bloom / Glow", &Settings::fx_bloom, L'P', true},
        {L"Playing With Water", &Settings::fx_playing_with_water, L'W', true},
        {L"Sparkle", &Settings::fx_sparkle, L'S', true},
        {L"Typewriter / Matrix Reveal", &Settings::fx_matrix_reveal, L'Y', true},
        {L"VHS / Analog Signal Glitch", &Settings::fx_vhs_glitch, L'V', true},
        // Mutually exclusive glyph-colouring effects, A-Z.
        {L"Arcade Nights", &Settings::fx_arcade_nights, L'A', true},
        {L"Blooming Spring", &Settings::fx_blooming_spring, L'N', true},
        {L"Gradient Words", &Settings::fx_gradient_words, L'G', true},
        {L"Hologram Panda", &Settings::fx_hologram_panda, L'H', true},
        {L"Liquid Dream", &Settings::fx_liquid_dream, L'L', true},
        {L"Matrix Flow", &Settings::fx_matrix_flow, L'M', true},
        {L"Ocean Waves", &Settings::fx_ocean_waves, L'E', true},
        {L"Rainbow Hearts", &Settings::fx_rainbow_hearts, L'R', true},
        {L"Rolling On Chrome", &Settings::fx_rolling_chrome, L'C', true},
        {L"Smooth Ripple", &Settings::fx_smooth_ripple, L'I', true},
        {L"Summer Flames", &Settings::fx_summer_flames, L'F', true},
    }};
    return table;
}

std::optional<std::size_t> find_effect_toggle(wchar_t key, bool shift) noexcept {
    const auto& table = effect_toggles();
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (table[i].key == key && table[i].shift == shift) {
            return i;
        }
    }
    return std::nullopt;
}

std::wstring effect_shortcut_label(const EffectToggle& toggle) {
    std::wstring label = toggle.shift ? L"Shift+" : L"";
    label.push_back(toggle.key);
    return label;
}

bool is_colouring_toggle(std::size_t index) noexcept {
    return index >= first_color_toggle && index < effect_toggle_count;
}

Settings ansi_view_settings(Settings settings) noexcept {
    settings.font = FontPreset::classic_pc;
    settings.inverted = false;
    for (std::size_t i = first_color_toggle; i < effect_toggle_count; ++i) {
        settings.*(effect_toggles()[i].flag) = false;
    }
    return settings;
}

} // namespace pmnfo
