#include "pmnfo/settings.h"
#include "test_support.h"

using pmnfo::FontPreset;
using pmnfo::make_default_settings;
using pmnfo::sanitize_settings;
using pmnfo::Settings;
using pmnfo::UiTheme;

void run_settings_tests() {
    {
        Settings settings = make_default_settings();
        TEST_ASSERT_EQ(settings.theme, UiTheme::dark);
        TEST_ASSERT_EQ(settings.font, FontPreset::modern);
        TEST_ASSERT_EQ(settings.palette_name, "Default");
        TEST_ASSERT_EQ(settings.inverted, false);
        TEST_ASSERT_EQ(settings.zoom_percent, 100);
        TEST_ASSERT_EQ(settings.window_width, 1000);
        TEST_ASSERT_EQ(settings.window_height, 700);
        TEST_ASSERT_EQ(settings.recent_files.size(), 0u);
        TEST_ASSERT(settings.online_music_consent == pmnfo::OnlineMusicConsent::allow_once);
    }

    {
        Settings settings;
        settings.online_music_consent = static_cast<pmnfo::OnlineMusicConsent>(7);
        sanitize_settings(settings);
        TEST_ASSERT(settings.online_music_consent == pmnfo::OnlineMusicConsent::allow_once);
    }

    {
        Settings settings;
        settings.zoom_percent = 10;
        settings.window_width = 200;
        settings.window_height = 100;
        sanitize_settings(settings);
        TEST_ASSERT_EQ(settings.zoom_percent, 25);
        TEST_ASSERT_EQ(settings.window_width, 640);
        TEST_ASSERT_EQ(settings.window_height, 480);
    }

    {
        Settings settings;
        settings.zoom_percent = 500;
        settings.window_width = 10000;
        settings.window_height = 9000;
        sanitize_settings(settings);
        TEST_ASSERT_EQ(settings.zoom_percent, 400);
        TEST_ASSERT_EQ(settings.window_width, 7680);
        TEST_ASSERT_EQ(settings.window_height, 4320);
    }

    {
        Settings settings;
        settings.recent_files = {L"a", L"b", L"c", L"d", L"e", L"f", L"g", L"h", L"i", L"j", L"k"};
        sanitize_settings(settings);
        TEST_ASSERT_EQ(settings.recent_files.size(), 10u);
        TEST_ASSERT_EQ(settings.recent_files.front(), L"a");
        TEST_ASSERT_EQ(settings.recent_files.back(), L"j");
    }

    {
        Settings settings;
        settings.palette_name = "Nonexistent";
        sanitize_settings(settings);
        TEST_ASSERT_EQ(settings.palette_name, "Default");
    }
}
