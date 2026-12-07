#include "pmnfo/settings_layout.h"
#include "test_support.h"

#include <algorithm>
#include <cwctype>
#include <set>
#include <string>
#include <vector>

using pmnfo::FontPreset;
using pmnfo::SettingsRow;

namespace {

std::wstring lower(const wchar_t* s) {
    std::wstring out(s);
    for (wchar_t& c : out) {
        c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
    }
    return out;
}

void test_font_groups() {
    const auto& groups = pmnfo::font_menu_groups();
    const std::vector<FontPreset> vector_fonts = {FontPreset::anonymous_pro,
                                                  FontPreset::cascadia_mono,
                                                  FontPreset::comic_mono,
                                                  FontPreset::fantasma,
                                                  FontPreset::fira_code,
                                                  FontPreset::ibm_plex_mono,
                                                  FontPreset::jetbrains_mono,
                                                  FontPreset::meslo_lgs_nf,
                                                  FontPreset::modern,
                                                  FontPreset::monaspace_neon};
    TEST_ASSERT(groups[0] == vector_fonts);
    TEST_ASSERT((groups[1] == std::vector<FontPreset>{FontPreset::amiga, FontPreset::classic_pc}));
    const auto& flat = pmnfo::font_dropdown_order();
    TEST_ASSERT(flat.size() == 12);
    TEST_ASSERT(std::set<FontPreset>(flat.begin(), flat.end()).size() == 12);
    TEST_ASSERT(flat.front() == FontPreset::anonymous_pro && flat.back() == FontPreset::classic_pc);
    for (const auto& g : groups) {
        for (std::size_t i = 1; i < g.size(); ++i) {
            TEST_ASSERT(lower(pmnfo::font_label(g[i - 1])) < lower(pmnfo::font_label(g[i])));
        }
    }
}

void test_settings_sections() {
    const auto& s = pmnfo::settings_sections();
    TEST_ASSERT(s.size() == 3);
    TEST_ASSERT(std::wstring(s[0].title) == L"Display");
    TEST_ASSERT(std::wstring(s[1].title) == L"Music");
    TEST_ASSERT(std::wstring(s[2].title) == L"Behaviour");
    TEST_ASSERT((s[0].rows == std::vector<SettingsRow>{SettingsRow::ansi_shade,
                                                       SettingsRow::font_preset,
                                                       SettingsRow::font_size,
                                                       SettingsRow::invert,
                                                       SettingsRow::palette,
                                                       SettingsRow::pixel_perfect}));
    TEST_ASSERT((s[1].rows == std::vector<SettingsRow>{SettingsRow::online_music,
                                                       SettingsRow::playlist_source,
                                                       SettingsRow::playlist_file,
                                                       SettingsRow::sid_lengths}));
    TEST_ASSERT((s[2].rows == std::vector<SettingsRow>{SettingsRow::scroll_speed,
                                                       SettingsRow::floating_dropzone,
                                                       SettingsRow::minimize_button,
                                                       SettingsRow::quick_help}));
    std::set<int> ids;
    for (const auto& sec : s) {
        for (SettingsRow r : sec.rows) {
            ids.insert(static_cast<int>(r));
        }
    }
    TEST_ASSERT(ids.size() == static_cast<std::size_t>(pmnfo::settings_row_total));
    TEST_ASSERT(*ids.begin() == 0 && *ids.rbegin() == pmnfo::settings_row_total - 1);
}

} // namespace

void run_settings_layout_tests() {
    test_font_groups();
    test_settings_sections();
}
