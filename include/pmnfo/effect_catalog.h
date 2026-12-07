#pragma once

#include "pmnfo/settings.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>

namespace pmnfo {

// One toggle of the Effects menu: label, the settings flag it switches and its keyboard shortcut
// (an upper-case letter, optionally with Shift).
struct EffectToggle {
    const wchar_t* label;
    bool Settings::* flag;
    wchar_t key;
    bool shift;
};

constexpr std::size_t effect_toggle_count = 22;
// Menu order: Auto Scroll, the combinable effects A-Z, then (after a separator) the mutually
// exclusive glyph-colouring effects A-Z starting at this index.
constexpr std::size_t first_color_toggle = 11;

// All Effects menu toggles in menu order (Screensaver Mode is not a toggle and is not listed).
const std::array<EffectToggle, effect_toggle_count>& effect_toggles() noexcept;

// Toggle bound to `key` (upper-case letter) with the given Shift state, if any.
std::optional<std::size_t> find_effect_toggle(wchar_t key, bool shift) noexcept;

// Shortcut text shown in the menu, e.g. "A" or "Shift+G".
std::wstring effect_shortcut_label(const EffectToggle& toggle);

// True for the toggles that recolour glyphs (the second Effects block).
bool is_colouring_toggle(std::size_t index) noexcept;

// The settings an ANSI art document is drawn with: the VGA bitmap font, no invert
// and no colouring effects (the art keeps its own colours); everything else as in
// `settings`.
Settings ansi_view_settings(Settings settings) noexcept;

} // namespace pmnfo
