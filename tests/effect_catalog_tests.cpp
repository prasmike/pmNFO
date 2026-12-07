#include "pmnfo/effect_catalog.h"
#include "test_support.h"

#include <algorithm>
#include <cwctype>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

void test_ansi_view_settings() {
    pmnfo::Settings s = pmnfo::make_default_settings();
    s.font = pmnfo::FontPreset::cascadia_mono;
    s.inverted = true;
    s.fx_summer_flames = true;
    s.fx_scanlines = true;
    s.fx_drop_shadow = true;
    s.fx_auto_scroll = true;
    s.palette_name = "Neon City";
    const pmnfo::Settings a = pmnfo::ansi_view_settings(s);
    TEST_ASSERT(a.font == pmnfo::FontPreset::classic_pc);
    TEST_ASSERT(!a.inverted);
    TEST_ASSERT(!a.fx_summer_flames);
    TEST_ASSERT(a.fx_scanlines && a.fx_drop_shadow && a.fx_auto_scroll);
    TEST_ASSERT(a.palette_name == "Neon City"); // ignored while drawing, kept for later
    for (std::size_t i = 0; i < pmnfo::effect_toggle_count; ++i) {
        TEST_ASSERT_EQ(pmnfo::is_colouring_toggle(i), i >= pmnfo::first_color_toggle);
        if (pmnfo::is_colouring_toggle(i)) {
            TEST_ASSERT(!(a.*(pmnfo::effect_toggles()[i].flag)));
        }
    }
}

} // namespace

void run_effect_catalog_tests() {
    test_ansi_view_settings();
    const auto& table = pmnfo::effect_toggles();
    // Every binding is unique, and Auto Scroll is the only plain-letter effect key.
    std::set<std::pair<wchar_t, bool>> seen;
    std::vector<bool pmnfo::Settings::*> flags;
    for (const pmnfo::EffectToggle& t : table) {
        TEST_ASSERT(seen.insert({t.key, t.shift}).second);
        TEST_ASSERT(std::find(flags.begin(), flags.end(), t.flag) == flags.end());
        flags.push_back(t.flag);
        TEST_ASSERT(t.key >= L'A' && t.key <= L'Z');
    }
    for (std::size_t i = 1; i < table.size(); ++i) {
        TEST_ASSERT(table[i].shift);
    }
    TEST_ASSERT(!table[0].shift && table[0].key == L'A');
    // Plain letters used by other commands (Open, Close, Tray, Invert, Pixel, Play, Next) and
    // the old plain effect letters no longer toggle anything.
    for (const wchar_t k : {L'O',
                            L'C',
                            L'T',
                            L'I',
                            L'P',
                            L'M',
                            L'N',
                            L'S',
                            L'D',
                            L'L',
                            L'G',
                            L'B',
                            L'R',
                            L'W',
                            L'V'}) {
        TEST_ASSERT(!pmnfo::find_effect_toggle(k, false).has_value());
    }
    TEST_ASSERT(pmnfo::find_effect_toggle(L'O', true) == 3U);  // Copper Bars
    TEST_ASSERT(pmnfo::find_effect_toggle(L'A', true) == 11U); // Arcade Nights
    TEST_ASSERT(pmnfo::find_effect_toggle(L'A', false) == 0U); // Auto Scroll
    TEST_ASSERT(pmnfo::effect_shortcut_label(table[13]) == L"Shift+G");
    TEST_ASSERT(pmnfo::find_effect_toggle(L'W', true).has_value());
    TEST_ASSERT(table[*pmnfo::find_effect_toggle(L'W', true)].flag ==
                &pmnfo::Settings::fx_playing_with_water);
    TEST_ASSERT(table[*pmnfo::find_effect_toggle(L'Y', true)].flag ==
                &pmnfo::Settings::fx_matrix_reveal);
    TEST_ASSERT(table[*pmnfo::find_effect_toggle(L'E', true)].flag ==
                &pmnfo::Settings::fx_ocean_waves);
    // Matrix Flow is Shift+M; the removed test variants freed Shift+J and Shift+K.
    TEST_ASSERT(table[*pmnfo::find_effect_toggle(L'M', true)].flag ==
                &pmnfo::Settings::fx_matrix_flow);
    TEST_ASSERT(!pmnfo::find_effect_toggle(L'J', true).has_value());
    TEST_ASSERT(!pmnfo::find_effect_toggle(L'K', true).has_value());
    TEST_ASSERT(pmnfo::effect_shortcut_label(table[0]) == L"A");
    TEST_ASSERT(table[pmnfo::first_color_toggle].flag == &pmnfo::Settings::fx_arcade_nights);
    // Both groups are alphabetical (case-insensitive); the colouring group is exactly the
    // mutually exclusive set and the combinable group holds none of it.
    const auto lower = [](const wchar_t* text) {
        std::wstring out(text);
        for (wchar_t& ch : out) {
            ch = static_cast<wchar_t>(std::towlower(ch));
        }
        return out;
    };
    const auto& colors = pmnfo::color_effect_flags();
    for (std::size_t i = 1; i < table.size(); ++i) {
        const bool is_color =
            std::find(colors.begin(), colors.end(), table[i].flag) != colors.end();
        TEST_ASSERT(is_color == (i >= pmnfo::first_color_toggle));
        if (i != 1 && i != pmnfo::first_color_toggle) {
            TEST_ASSERT(lower(table[i - 1].label) < lower(table[i].label));
        }
    }
}
