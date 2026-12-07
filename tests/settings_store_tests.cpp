#include "pmnfo/file_io.h"
#include "pmnfo/settings.h"
#include "pmnfo/settings_store.h"
#include "test_support.h"

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace fs = std::filesystem;

using pmnfo::FontPreset;
using pmnfo::load_settings;
using pmnfo::OnlineMusicConsent;
using pmnfo::save_settings;
using pmnfo::Settings;
using pmnfo::UiTheme;

namespace {

fs::path make_temp_dir() {
    return fs::temp_directory_path() / (L"pmnfo_settings_test_" + std::to_wstring(std::rand()));
}

} // namespace

void run_settings_store_tests() {
    TEST_ASSERT(pmnfo::parse_font_key("cascadia_mono") == pmnfo::FontPreset::cascadia_mono);
    TEST_ASSERT(pmnfo::parse_font_key("modern") == pmnfo::FontPreset::modern);
    TEST_ASSERT(!pmnfo::parse_font_key("terminus").has_value()); // retired preset
    TEST_ASSERT(!pmnfo::parse_font_key("Cascadia_Mono").has_value());
    TEST_ASSERT(!pmnfo::parse_font_key("nosuchfont").has_value());
    for (int i = 0; i <= static_cast<int>(pmnfo::FontPreset::amiga); ++i) {
        const auto font = static_cast<pmnfo::FontPreset>(i);
        TEST_ASSERT(pmnfo::parse_font_key(pmnfo::font_key(font)) == font);
    }
    {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "settings.ini";

        Settings original;
        original.theme = UiTheme::light;
        original.font = FontPreset::classic_pc;
        original.palette_name = "Game Boy Nostalgia";
        original.inverted = true;
        original.pixel_perfect = true;
        original.pin_menu_bar = true;
        original.pin_status_bar = true;
        original.zoom_percent = 175;
        original.window_width = 1280;
        original.window_height = 720;
        original.recent_files = {L"C:\\nfo\\a.nfo", L"C:\\nfo\\b.diz"};

        TEST_ASSERT(save_settings(original, path.wstring()));

        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT_EQ(loaded.theme, UiTheme::light);
        TEST_ASSERT_EQ(loaded.font, FontPreset::classic_pc);
        TEST_ASSERT_EQ(loaded.palette_name, "Game Boy Nostalgia");
        TEST_ASSERT_EQ(loaded.inverted, true);
        TEST_ASSERT_EQ(loaded.pixel_perfect, true);
        TEST_ASSERT_EQ(loaded.pin_menu_bar, true);
        TEST_ASSERT_EQ(loaded.pin_status_bar, true);
        TEST_ASSERT_EQ(loaded.zoom_percent, 175);
        TEST_ASSERT_EQ(loaded.window_width, 1280);
        TEST_ASSERT_EQ(loaded.window_height, 720);
        TEST_ASSERT_EQ(loaded.recent_files.size(), 2u);
        TEST_ASSERT_EQ(loaded.recent_files[0], L"C:\\nfo\\a.nfo");
        TEST_ASSERT_EQ(loaded.recent_files[1], L"C:\\nfo\\b.diz");

        fs::remove_all(tmp);
    }

    {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "missing" / "settings.ini";
        Settings loaded;
        TEST_ASSERT(!load_settings(loaded, path.wstring()));
        fs::remove_all(tmp);
    }

    {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "corrupt.ini";
        pmnfo::write_text_file(path.wstring(), "not an ini file");
        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT_EQ(loaded.palette_name, "Default");
        fs::remove_all(tmp);
    }

    // Quick Help visibility: round trip of both values, default when the key is missing.
    for (const bool show : {true, false}) {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "settings.ini";
        Settings original;
        original.show_quick_help = show;
        TEST_ASSERT(save_settings(original, path.wstring()));
        Settings loaded;
        loaded.show_quick_help = !show;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT(loaded.show_quick_help == show);
        fs::remove_all(tmp);
    }
    {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "old.ini";
        TEST_ASSERT(pmnfo::write_text_file(path.wstring(), "palette=Default\n"));
        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT(loaded.show_quick_help);
        fs::remove_all(tmp);
    }
    // The retired Terminus preset loads as Modern and is saved as Modern.
    {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "terminus.ini";
        TEST_ASSERT(pmnfo::write_text_file(path.wstring(), "font=terminus\n"));
        Settings loaded;
        loaded.font = FontPreset::amiga;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT_EQ(loaded.font, FontPreset::modern);
        TEST_ASSERT(save_settings(loaded, path.wstring()));
        const std::optional<std::string> text = pmnfo::read_text_file(path.wstring());
        TEST_ASSERT(text.has_value() && text->find("font=modern") != std::string::npos);
        TEST_ASSERT(text.has_value() && text->find("terminus") == std::string::npos);
        fs::remove_all(tmp);
    }

    // Merging a window's own changes onto the file: settings saved by another window survive.
    {
        Settings base;
        base.online_music_consent = OnlineMusicConsent::allow_once;
        base.zoom_percent = 100;
        base.palette_name = "Default";
        base.recent_files = {L"C:\\a.nfo"};
        // Window B saved Always Allow and another palette meanwhile.
        Settings other = base;
        other.online_music_consent = OnlineMusicConsent::always_allow;
        other.palette_name = "Game Boy Nostalgia";
        // Window A (older snapshot) changed the zoom and the palette.
        Settings mine = base;
        mine.zoom_percent = 150;
        mine.palette_name = "Neon City";
        Settings merged;
        pmnfo::settings_from_text(pmnfo::merge_settings_text(pmnfo::settings_to_text(other),
                                                             pmnfo::settings_to_text(base),
                                                             pmnfo::settings_to_text(mine)),
                                  merged);
        TEST_ASSERT(merged.online_music_consent == OnlineMusicConsent::always_allow);
        TEST_ASSERT_EQ(merged.zoom_percent, 150);
        TEST_ASSERT_EQ(merged.palette_name, std::string("Neon City")); // own change wins
        TEST_ASSERT_EQ(merged.recent_files.size(), 1u);

        // Recent files are one group: an unchanged list keeps the other window's list,
        Settings other_recent = base;
        other_recent.recent_files = {L"C:\\b.nfo", L"C:\\a.nfo"};
        pmnfo::settings_from_text(pmnfo::merge_settings_text(pmnfo::settings_to_text(other_recent),
                                                             pmnfo::settings_to_text(base),
                                                             pmnfo::settings_to_text(mine)),
                                  merged);
        TEST_ASSERT_EQ(merged.recent_files.size(), 2u);
        TEST_ASSERT_EQ(merged.recent_files[0], L"C:\\b.nfo");
        // while a list changed here replaces it as a whole.
        Settings mine_recent = base;
        mine_recent.recent_files = {L"C:\\c.nfo", L"C:\\a.nfo"};
        pmnfo::settings_from_text(pmnfo::merge_settings_text(pmnfo::settings_to_text(other_recent),
                                                             pmnfo::settings_to_text(base),
                                                             pmnfo::settings_to_text(mine_recent)),
                                  merged);
        TEST_ASSERT_EQ(merged.recent_files.size(), 2u);
        TEST_ASSERT_EQ(merged.recent_files[0], L"C:\\c.nfo");

        // No file on disk (empty text): the window's own settings are written.
        pmnfo::settings_from_text(pmnfo::merge_settings_text("",
                                                             pmnfo::settings_to_text(base),
                                                             pmnfo::settings_to_text(mine)),
                                  merged);
        TEST_ASSERT(merged.online_music_consent == OnlineMusicConsent::allow_once);
        TEST_ASSERT_EQ(merged.zoom_percent, 150);

        // Text round trip equals the file round trip.
        Settings back;
        pmnfo::settings_from_text(pmnfo::settings_to_text(other), back);
        TEST_ASSERT(pmnfo::settings_to_text(back) == pmnfo::settings_to_text(other));
    }

    // Damaged recent-file keys: a non-numeric or huge index is ignored without throwing.
    {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "recent.ini";
        TEST_ASSERT(pmnfo::write_text_file(path.wstring(),
                                           "recent_x=C:\\x.nfo\nrecent_0=C:\\a.nfo\n"
                                           "recent_4000000000=C:\\h.nfo\nrecent_=C:\\e.nfo\n"
                                           "recent_-1=C:\\m.nfo\nrecent_1=C:\\b.nfo\n"
                                           "recent_99999999999999999999=C:\\o.nfo\n"
                                           "zoom=150\n"));
        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT_EQ(loaded.recent_files.size(), 2u);
        TEST_ASSERT_EQ(loaded.recent_files[0], L"C:\\a.nfo");
        TEST_ASSERT_EQ(loaded.recent_files[1], L"C:\\b.nfo");
        TEST_ASSERT_EQ(loaded.zoom_percent, 150);
        fs::remove_all(tmp);
    }

    // Animated effects: default off, round trip, and a file with two colouring effects keeps the
    // first one in menu order.
    {
        const Settings defaults;
        TEST_ASSERT(!defaults.fx_gradient_words && !defaults.fx_bad_dreams &&
                    !defaults.fx_arcade_nights && !defaults.fx_matrix_flow);
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "settings.ini";
        Settings original;
        original.fx_matrix_flow = true;
        original.fx_bad_dreams = true;
        TEST_ASSERT(save_settings(original, path.wstring()));
        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT(loaded.fx_matrix_flow && loaded.fx_bad_dreams && !loaded.fx_rainbow_hearts);
        TEST_ASSERT(pmnfo::write_text_file(
            path.wstring(), "fx_rainbow_hearts=true\nfx_summer_flames=true\nfx_bad_dreams=true\n"));
        Settings two;
        TEST_ASSERT(load_settings(two, path.wstring()));
        TEST_ASSERT(two.fx_summer_flames && !two.fx_rainbow_hearts && two.fx_bad_dreams);
        // The removed comparison entries load as their effects.
        TEST_ASSERT(pmnfo::write_text_file(path.wstring(), "fx_blooming_spring_test=true\n"));
        Settings migrated;
        TEST_ASSERT(load_settings(migrated, path.wstring()));
        TEST_ASSERT(migrated.fx_blooming_spring);
        TEST_ASSERT(pmnfo::write_text_file(path.wstring(), "fx_arcade_nights_test=true\n"));
        Settings migrated_arcade;
        TEST_ASSERT(load_settings(migrated_arcade, path.wstring()));
        TEST_ASSERT(migrated_arcade.fx_arcade_nights);
        // The removed Matrix Flow test variants load as Matrix Flow (only when they were on).
        for (const char* text : {"fx_matrix_flow=false\nfx_matrix_fixed=true\n",
                                 "fx_matrix_flow=false\nfx_matrix_smooth=true\n"}) {
            TEST_ASSERT(pmnfo::write_text_file(path.wstring(), text));
            Settings matrix;
            TEST_ASSERT(load_settings(matrix, path.wstring()));
            TEST_ASSERT(matrix.fx_matrix_flow);
        }
        TEST_ASSERT(pmnfo::write_text_file(path.wstring(), "fx_matrix_fixed=false\n"));
        Settings matrix_off;
        TEST_ASSERT(load_settings(matrix_off, path.wstring()));
        TEST_ASSERT(!matrix_off.fx_matrix_flow);
        fs::remove_all(tmp);
    }
    // Toggling a colouring effect switches off the previous one; Bad Dreams combines freely.
    {
        Settings s;
        pmnfo::toggle_effect(s, &Settings::fx_rainbow_hearts);
        pmnfo::toggle_effect(s, &Settings::fx_bad_dreams);
        pmnfo::toggle_effect(s, &Settings::fx_summer_flames);
        TEST_ASSERT(s.fx_summer_flames && !s.fx_rainbow_hearts && s.fx_bad_dreams);
        pmnfo::toggle_effect(s, &Settings::fx_scanlines);
        TEST_ASSERT(s.fx_scanlines && s.fx_summer_flames);
        pmnfo::toggle_effect(s, &Settings::fx_summer_flames);
        TEST_ASSERT(!s.fx_summer_flames && s.fx_bad_dreams);
        TEST_ASSERT_EQ(pmnfo::color_effect_flags().size(), 11U);
        pmnfo::toggle_effect(s, &Settings::fx_matrix_flow);
        pmnfo::disable_animated_effects(s);
        TEST_ASSERT(!s.fx_matrix_flow && !s.fx_bad_dreams && s.fx_scanlines);
    }

    // ANSI shade patterns: round trip of every value; missing or unknown is "always smooth".
    for (const pmnfo::AnsiShadeMode mode : {pmnfo::AnsiShadeMode::exact,
                                            pmnfo::AnsiShadeMode::smooth_while_scrolling,
                                            pmnfo::AnsiShadeMode::always_smooth}) {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "settings.ini";
        Settings original;
        original.ansi_shade_mode = mode;
        TEST_ASSERT(save_settings(original, path.wstring()));
        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT(loaded.ansi_shade_mode == mode);
        fs::remove_all(tmp);
    }
    {
        Settings fresh;
        TEST_ASSERT(fresh.ansi_shade_mode == pmnfo::AnsiShadeMode::always_smooth);
        fresh.ansi_shade_mode = static_cast<pmnfo::AnsiShadeMode>(7);
        pmnfo::sanitize_settings(fresh);
        TEST_ASSERT(fresh.ansi_shade_mode == pmnfo::AnsiShadeMode::always_smooth);
        // A settings.ini without the key or with an unknown value also reads as always smooth.
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "settings.ini";
        {
            std::ofstream f(path);
            f << "[pmNFO]\nansi_shade_patterns=sparkly\n";
        }
        Settings loaded;
        loaded.ansi_shade_mode = pmnfo::AnsiShadeMode::exact;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT(loaded.ansi_shade_mode == pmnfo::AnsiShadeMode::always_smooth);
        fs::remove_all(tmp);
    }

    // Online playback mode: round trip of every value.
    for (const OnlineMusicConsent mode : {OnlineMusicConsent::always_allow,
                                          OnlineMusicConsent::allow_once,
                                          OnlineMusicConsent::disabled_skip}) {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "settings.ini";
        Settings original;
        original.online_music_consent = mode;
        TEST_ASSERT(save_settings(original, path.wstring()));
        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT(loaded.online_music_consent == mode);
        fs::remove_all(tmp);
    }

    // Online playback mode: legacy values are migrated.
    struct LegacyCase {
        const char* text = nullptr;
        OnlineMusicConsent expected = OnlineMusicConsent::allow_once;
    };
    const LegacyCase legacy_cases[] = {
        {"online_music_consent=ask_once\n", OnlineMusicConsent::allow_once},
        {"online_music_consent=always_ask\n", OnlineMusicConsent::allow_once},
        {"online_music_consent=disabled\n", OnlineMusicConsent::always_allow},
        {"online_music_consent=something_else\n", OnlineMusicConsent::allow_once},
        {"ask_before_online_music=false\n", OnlineMusicConsent::always_allow},
    };
    for (const LegacyCase& c : legacy_cases) {
        fs::path tmp = make_temp_dir();
        pmnfo::create_directory(tmp.wstring());
        fs::path path = tmp / "legacy.ini";
        TEST_ASSERT(pmnfo::write_text_file(path.wstring(), c.text));
        Settings loaded;
        TEST_ASSERT(load_settings(loaded, path.wstring()));
        TEST_ASSERT(loaded.online_music_consent == c.expected);
        fs::remove_all(tmp);
    }
}
