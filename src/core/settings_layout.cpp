#include "pmnfo/settings_layout.h"

#include <algorithm>
#include <cwctype>
#include <string_view>

namespace pmnfo {

namespace {

bool label_less(std::wstring_view a, std::wstring_view b) {
    return std::lexicographical_compare(
        a.begin(), a.end(), b.begin(), b.end(), [](wchar_t x, wchar_t y) {
            return std::towlower(static_cast<wint_t>(x)) < std::towlower(static_cast<wint_t>(y));
        });
}

std::vector<FontPreset> sorted_fonts(std::vector<FontPreset> fonts) {
    std::sort(fonts.begin(), fonts.end(), [](FontPreset a, FontPreset b) {
        return label_less(font_label(a), font_label(b));
    });
    return fonts;
}

SettingsSection make_section(const wchar_t* title, std::vector<SettingsRow> rows) {
    std::sort(rows.begin(), rows.end(), [](SettingsRow a, SettingsRow b) {
        return label_less(settings_row_sort_name(a), settings_row_sort_name(b));
    });
    const auto file = std::find(rows.begin(), rows.end(), SettingsRow::playlist_file);
    if (file != rows.end()) { // keep the file row right below the source row it depends on
        rows.erase(file);
        const auto source = std::find(rows.begin(), rows.end(), SettingsRow::playlist_source);
        rows.insert(source == rows.end() ? rows.end() : source + 1, SettingsRow::playlist_file);
    }
    return SettingsSection{title, std::move(rows)};
}

} // namespace

const wchar_t* font_label(FontPreset font) noexcept {
    switch (font) {
    case FontPreset::cascadia_mono:
        return L"Cascadia Mono";
    case FontPreset::jetbrains_mono:
        return L"JetBrains Mono";
    case FontPreset::monaspace_neon:
        return L"Monaspace Neon";
    case FontPreset::ibm_plex_mono:
        return L"IBM Plex Mono";
    case FontPreset::anonymous_pro:
        return L"Anonymous Pro";
    case FontPreset::comic_mono:
        return L"Comic Mono";
    case FontPreset::fantasma:
        return L"Fantasma (Fantasque)";
    case FontPreset::fira_code:
        return L"Fira Code";
    case FontPreset::meslo_lgs_nf:
        return L"MesloLGS NF";
    case FontPreset::classic_pc:
        return L"Classic PC (VGA 8x16)";
    case FontPreset::amiga:
        return L"Amiga (Topaz 8x16)";
    case FontPreset::modern:
        break;
    }
    return L"Modern (Consolas)";
}

const std::array<std::vector<FontPreset>, 2>& font_menu_groups() {
    static const std::array<std::vector<FontPreset>, 2> groups = {
        sorted_fonts({FontPreset::modern,
                      FontPreset::cascadia_mono,
                      FontPreset::jetbrains_mono,
                      FontPreset::monaspace_neon,
                      FontPreset::ibm_plex_mono,
                      FontPreset::anonymous_pro,
                      FontPreset::comic_mono,
                      FontPreset::fantasma,
                      FontPreset::fira_code,
                      FontPreset::meslo_lgs_nf}),
        sorted_fonts({FontPreset::classic_pc, FontPreset::amiga})};
    return groups;
}

const std::vector<FontPreset>& font_dropdown_order() {
    static const std::vector<FontPreset> order = [] {
        std::vector<FontPreset> all = font_menu_groups()[0];
        all.insert(all.end(), font_menu_groups()[1].begin(), font_menu_groups()[1].end());
        return all;
    }();
    return order;
}

const wchar_t* settings_row_sort_name(SettingsRow row) noexcept {
    switch (row) {
    case SettingsRow::palette:
        return L"Palette";
    case SettingsRow::font_preset:
        return L"Font Preset";
    case SettingsRow::font_size:
        return L"Font Size";
    case SettingsRow::pixel_perfect:
        return L"Pixel-Perfect Mode";
    case SettingsRow::invert:
        return L"Invert Palette";
    case SettingsRow::scroll_speed:
        return L"Auto-Scroll Speed";
    case SettingsRow::minimize_button:
        return L"Minimize Button";
    case SettingsRow::floating_dropzone:
        return L"Floating Dropzone";
    case SettingsRow::playlist_source:
        return L"Playlist Source";
    case SettingsRow::playlist_file:
        return L"Playlist / Music File";
    case SettingsRow::online_music:
        return L"Online Music Playback";
    case SettingsRow::quick_help:
        return L"Show Quick Help on Start";
    case SettingsRow::sid_lengths:
        return L"SID Song Lengths";
    case SettingsRow::ansi_shade:
        return L"ANSI Shade Patterns";
    }
    return L"";
}

const std::vector<SettingsSection>& settings_sections() {
    static const std::vector<SettingsSection> sections = {
        make_section(L"Display",
                     {SettingsRow::palette,
                      SettingsRow::font_preset,
                      SettingsRow::font_size,
                      SettingsRow::pixel_perfect,
                      SettingsRow::invert,
                      SettingsRow::ansi_shade}),
        make_section(L"Music",
                     {SettingsRow::playlist_source,
                      SettingsRow::playlist_file,
                      SettingsRow::online_music,
                      SettingsRow::sid_lengths}),
        make_section(L"Behaviour",
                     {SettingsRow::scroll_speed,
                      SettingsRow::minimize_button,
                      SettingsRow::floating_dropzone,
                      SettingsRow::quick_help})};
    return sections;
}

} // namespace pmnfo
