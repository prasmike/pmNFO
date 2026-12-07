#pragma once

#include "pmnfo/settings.h"

#include <array>
#include <vector>

namespace pmnfo {

// Display label of a font preset ("Modern (Consolas)", "Amiga (Topaz 8x16)").
const wchar_t* font_label(FontPreset font) noexcept;

// Fonts as listed in the Fonts menu: [0] the vector fonts, [1] the bitmap fonts, each in
// case-insensitive alphabetical order of their label.
const std::array<std::vector<FontPreset>, 2>& font_menu_groups();

// The same fonts as one list (vector fonts first), used by the Settings font dropdown.
const std::vector<FontPreset>& font_dropdown_order();

// The Settings rows. The values are the row ids the window's click handlers use (hit = id + 1),
// so they must not change when the visible order changes.
enum class SettingsRow : int {
    palette = 0,
    font_preset,
    font_size,
    pixel_perfect,
    invert,
    scroll_speed,
    minimize_button,
    floating_dropzone,
    playlist_source,
    playlist_file,
    online_music,
    quick_help,
    sid_lengths,
    ansi_shade,
};
constexpr int settings_row_total = 14;

// Stable name a row is sorted by (its visible label without variable parts).
const wchar_t* settings_row_sort_name(SettingsRow row) noexcept;

struct SettingsSection {
    const wchar_t* title = L"";
    std::vector<SettingsRow> rows;
};

// Display, Music and Behaviour, each sorted by settings_row_sort_name (case-insensitive), except
// that the playlist file row directly follows the playlist source row it depends on.
const std::vector<SettingsSection>& settings_sections();

} // namespace pmnfo
