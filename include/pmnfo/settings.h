#pragma once

#include <array>
#include <string>
#include <vector>

namespace pmnfo {

enum class UiTheme { dark, light };

enum class FontPreset {
    modern,
    cascadia_mono,
    jetbrains_mono,
    monaspace_neon,
    ibm_plex_mono,
    anonymous_pro,
    comic_mono,
    fantasma,
    fira_code,
    meslo_lgs_nf,
    classic_pc,
    amiga
};

enum class ScrollSpeed { slow = 0, normal = 1, fast = 2, turbo = 3 };

enum class PlaylistSource { local_file = 0, online_url = 1 };

// Online (http/https) playback policy:
//  always_allow  - "Enabled (Always Allow)": fetch web tracks without asking.
//  allow_once    - "Enabled (Allow Once)": ask before every web track (default).
//  disabled_skip - "Disabled (Skip Track)": never fetch; mark web tracks unplayable and skip.
enum class OnlineMusicConsent { always_allow = 0, allow_once = 1, disabled_skip = 2 };

// How ANSI art shows the shade glyphs ░ ▒ ▓: their exact 1-pixel patterns (which flicker while
// scrolling), a matching flat colour only while the art moves, or always the flat colour.
enum class AnsiShadeMode { exact = 0, smooth_while_scrolling = 1, always_smooth = 2 };

struct Settings {
    UiTheme theme = UiTheme::dark;
    FontPreset font = FontPreset::modern;
    std::string palette_name = "Default";
    bool inverted = false;
    bool pixel_perfect = false;
    bool pin_menu_bar = false;
    bool pin_status_bar = false;
    bool playlist_panel_open = false;
    bool shuffle_mode = true;
    bool minimize_to_tray = false;
    bool floating_dropzone = true;
    bool show_quick_help = true;
    AnsiShadeMode ansi_shade_mode = AnsiShadeMode::always_smooth;
    OnlineMusicConsent online_music_consent = OnlineMusicConsent::allow_once;
    PlaylistSource playlist_source = PlaylistSource::local_file;
    std::wstring local_playlist_path;
    std::wstring online_playlist_url;
    ScrollSpeed scroll_speed = ScrollSpeed::normal;
    bool fx_auto_scroll = false;
    bool fx_drop_shadow = false;
    bool fx_scanlines = false;
    bool fx_sparkle = false;
    bool fx_bloom = false;
    bool fx_copper_bars = false;
    bool fx_matrix_reveal = false;
    bool fx_vhs_glitch = false;
    bool fx_audio_pulse = false;
    // Animated text effects (text-to-ascii looks); all but fx_bad_dreams colour the glyphs and are
    // mutually exclusive.
    bool fx_gradient_words = false;
    bool fx_liquid_dream = false;
    bool fx_summer_flames = false;
    bool fx_bad_dreams = false;
    bool fx_hologram_panda = false;
    bool fx_matrix_flow = false;
    bool fx_blooming_spring = false;
    bool fx_rainbow_hearts = false;
    bool fx_rolling_chrome = false;
    bool fx_smooth_ripple = false;
    bool fx_arcade_nights = false;
    bool fx_ocean_waves = false;        // colouring
    bool fx_playing_with_water = false; // combinable distortion
    int volume_percent = 25;
    int zoom_percent = 100;
    int window_x = -1;
    int window_y = -1;
    int window_width = 1000;
    int window_height = 700;
    int dropzone_x = -1;
    int dropzone_y = -1;
    std::vector<std::wstring> recent_files;
};

Settings make_default_settings();
void sanitize_settings(Settings& settings) noexcept;

// Glyph-colouring animated effects in Effects menu order (mutually exclusive).
const std::array<bool Settings::*, 11>& color_effect_flags() noexcept;
// Keeps only the first enabled colouring effect in menu order.
void apply_color_effect_exclusivity(Settings& settings) noexcept;
// Turns off all eleven animated text effects (used for static output such as PNG export).
void disable_animated_effects(Settings& settings) noexcept;
// Toggles `flag`; when it becomes enabled and is a colouring effect, the others are disabled.
void toggle_effect(Settings& settings, bool Settings::* flag) noexcept;

} // namespace pmnfo
