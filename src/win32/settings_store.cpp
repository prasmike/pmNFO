#include "pmnfo/settings_store.h"

#include "pmnfo/file_io.h"
#include "pmnfo/settings.h"
#include "pmnfo/text_convert.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace pmnfo {
namespace {

std::string_view trim(std::string_view text) {
    const std::size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos) {
        return {};
    }
    const std::size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(start, end - start + 1);
}

std::optional<int> parse_int(std::string_view text) {
    int value = 0;
    std::string trimmed(trim(text));
    std::size_t pos = 0;
    try {
        value = std::stoi(trimmed, &pos);
    } catch (...) {
        return std::nullopt;
    }
    if (pos != trimmed.size()) {
        return std::nullopt;
    }
    return value;
}

bool parse_bool(std::string_view text) {
    const std::string lowered = [](std::string_view t) {
        std::string out;
        for (char c : t) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        return out;
    }(text);
    return lowered == "true" || lowered == "1" || lowered == "yes";
}

struct AnimatedEffectKey {
    const char* key;
    bool Settings::* flag;
};

constexpr std::array<AnimatedEffectKey, 13> animated_effect_keys = {{
    {"fx_gradient_words", &Settings::fx_gradient_words},
    {"fx_liquid_dream", &Settings::fx_liquid_dream},
    {"fx_summer_flames", &Settings::fx_summer_flames},
    {"fx_bad_dreams", &Settings::fx_bad_dreams},
    {"fx_hologram_panda", &Settings::fx_hologram_panda},
    {"fx_matrix_flow", &Settings::fx_matrix_flow},
    {"fx_blooming_spring", &Settings::fx_blooming_spring},
    {"fx_rainbow_hearts", &Settings::fx_rainbow_hearts},
    {"fx_rolling_chrome", &Settings::fx_rolling_chrome},
    {"fx_smooth_ripple", &Settings::fx_smooth_ripple},
    {"fx_arcade_nights", &Settings::fx_arcade_nights},
    {"fx_ocean_waves", &Settings::fx_ocean_waves},
    {"fx_playing_with_water", &Settings::fx_playing_with_water},
}};

bool parse_animated_effect(std::string_view key, std::string_view value, Settings& out) {
    // The temporary comparison entries became the effects' own rendering path.
    if (key == "fx_blooming_spring_test") {
        out.fx_blooming_spring = out.fx_blooming_spring || parse_bool(value);
        return true;
    }
    if (key == "fx_arcade_nights_test") {
        out.fx_arcade_nights = out.fx_arcade_nights || parse_bool(value);
        return true;
    }
    // The Matrix Flow test variants: the window-anchored one became Matrix Flow itself.
    if (key == "fx_matrix_fixed" || key == "fx_matrix_smooth") {
        out.fx_matrix_flow = out.fx_matrix_flow || parse_bool(value);
        return true;
    }
    for (const AnimatedEffectKey& k : animated_effect_keys) {
        if (key == k.key) {
            out.*k.flag = parse_bool(value);
            return true;
        }
    }
    return false;
}

UiTheme parse_theme(std::string_view text) {
    const std::string lowered = [](std::string_view t) {
        std::string out;
        for (char c : t) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        return out;
    }(text);
    return (lowered == "light") ? UiTheme::light : UiTheme::dark;
}

FontPreset parse_font(std::string_view text) {
    const std::string lowered = [](std::string_view t) {
        std::string out;
        for (char c : t) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        return out;
    }(text);
    if (lowered == "classic_pc") {
        return FontPreset::classic_pc;
    }
    if (lowered == "terminus") {
        return FontPreset::modern; // retired preset: it always rendered as Modern
    }
    if (lowered == "amiga") {
        return FontPreset::amiga;
    }
    if (lowered == "cascadia_mono") {
        return FontPreset::cascadia_mono;
    }
    if (lowered == "jetbrains_mono") {
        return FontPreset::jetbrains_mono;
    }
    if (lowered == "monaspace_neon") {
        return FontPreset::monaspace_neon;
    }
    if (lowered == "ibm_plex_mono") {
        return FontPreset::ibm_plex_mono;
    }
    if (lowered == "anonymous_pro") {
        return FontPreset::anonymous_pro;
    }
    if (lowered == "comic_mono") {
        return FontPreset::comic_mono;
    }
    if (lowered == "fantasma") {
        return FontPreset::fantasma;
    }
    if (lowered == "fira_code") {
        return FontPreset::fira_code;
    }
    if (lowered == "meslo_lgs_nf") {
        return FontPreset::meslo_lgs_nf;
    }
    return FontPreset::modern;
}

std::string theme_string(UiTheme theme) {
    return (theme == UiTheme::light) ? "light" : "dark";
}

std::string font_string(FontPreset font) {
    switch (font) {
    case FontPreset::classic_pc:
        return "classic_pc";
    case FontPreset::amiga:
        return "amiga";
    case FontPreset::cascadia_mono:
        return "cascadia_mono";
    case FontPreset::jetbrains_mono:
        return "jetbrains_mono";
    case FontPreset::monaspace_neon:
        return "monaspace_neon";
    case FontPreset::ibm_plex_mono:
        return "ibm_plex_mono";
    case FontPreset::anonymous_pro:
        return "anonymous_pro";
    case FontPreset::comic_mono:
        return "comic_mono";
    case FontPreset::fantasma:
        return "fantasma";
    case FontPreset::fira_code:
        return "fira_code";
    case FontPreset::meslo_lgs_nf:
        return "meslo_lgs_nf";
    default:
        return "modern";
    }
}

// Accepts current values and migrates legacy ones: "ask_once"/"always_ask" become allow_once,
// and the legacy "disabled" (which meant "never ask, always stream") becomes always_allow.
OnlineMusicConsent parse_online_consent(std::string_view text) {
    std::string lowered;
    for (char c : text) {
        lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (lowered == "always_allow" || lowered == "disabled" || lowered == "false" ||
        lowered == "no") {
        return OnlineMusicConsent::always_allow;
    }
    if (lowered == "disabled_skip") {
        return OnlineMusicConsent::disabled_skip;
    }
    return OnlineMusicConsent::allow_once;
}

AnsiShadeMode parse_ansi_shade_mode(std::string_view text) {
    if (text == "exact") {
        return AnsiShadeMode::exact;
    }
    if (text == "smooth_while_scrolling") {
        return AnsiShadeMode::smooth_while_scrolling;
    }
    return AnsiShadeMode::always_smooth; // the default, also for unknown values
}

const char* ansi_shade_mode_string(AnsiShadeMode mode) noexcept {
    switch (mode) {
    case AnsiShadeMode::smooth_while_scrolling:
        return "smooth_while_scrolling";
    case AnsiShadeMode::always_smooth:
        return "always_smooth";
    default:
        return "exact";
    }
}

std::string online_consent_string(OnlineMusicConsent mode) {
    switch (mode) {
    case OnlineMusicConsent::always_allow:
        return "always_allow";
    case OnlineMusicConsent::disabled_skip:
        return "disabled_skip";
    default:
        return "allow_once";
    }
}

} // namespace

namespace {

// Display settings: theme, font, palette, colours, bars, ANSI shades, Welcome Screen, scroll speed
// and zoom.
bool apply_display_key(const std::string& key, const std::string& value, Settings& out) {
    if (key == "theme") {
        out.theme = parse_theme(value);
        return true;
    }
    if (key == "font") {
        out.font = parse_font(value);
        return true;
    }
    if (key == "palette") {
        out.palette_name = value;
        return true;
    }
    if (key == "inverted") {
        out.inverted = parse_bool(value);
        return true;
    }
    if (key == "pixel_perfect") {
        out.pixel_perfect = parse_bool(value);
        return true;
    }
    if (key == "pin_menu_bar") {
        out.pin_menu_bar = parse_bool(value);
        return true;
    }
    if (key == "pin_status_bar") {
        out.pin_status_bar = parse_bool(value);
        return true;
    }
    if (key == "ansi_shade_patterns") {
        out.ansi_shade_mode = parse_ansi_shade_mode(value);
        return true;
    }
    if (key == "show_quick_help") {
        out.show_quick_help = parse_bool(value);
        return true;
    }
    if (key == "scroll_speed") {
        if (auto v = parse_int(value)) {
            out.scroll_speed = static_cast<ScrollSpeed>(std::clamp(*v, 0, 3));
        }
        return true;
    }
    if (key == "zoom") {
        if (auto v = parse_int(value)) {
            out.zoom_percent = *v;
        }
        return true;
    }
    return false;
}

// Music settings: playlist panel, shuffle, online playback, playlist source and volume.
bool apply_music_key(const std::string& key, const std::string& value, Settings& out) {
    if (key == "playlist_panel_open") {
        out.playlist_panel_open = parse_bool(value);
        return true;
    }
    if (key == "shuffle_mode") {
        out.shuffle_mode = parse_bool(value);
        return true;
    }
    if (key == "online_music_consent" || key == "ask_before_online_music") {
        out.online_music_consent = parse_online_consent(value);
        return true;
    }
    if (key == "playlist_source") {
        if (auto v = parse_int(value)) {
            out.playlist_source =
                (*v == 1) ? PlaylistSource::online_url : PlaylistSource::local_file;
        }
        return true;
    }
    if (key == "local_playlist_path") {
        out.local_playlist_path = utf8_to_wide(value);
        return true;
    }
    if (key == "online_playlist_url") {
        out.online_playlist_url = utf8_to_wide(value);
        return true;
    }
    if (key == "volume") {
        if (auto v = parse_int(value)) {
            out.volume_percent = *v;
        }
        return true;
    }
    return false;
}

// Effect toggles, including the renamed keys of earlier test versions.
bool apply_effects_key(const std::string& key, const std::string& value, Settings& out) {
    if (key == "fx_auto_scroll") {
        out.fx_auto_scroll = parse_bool(value);
        return true;
    }
    if (key == "fx_drop_shadow") {
        out.fx_drop_shadow = parse_bool(value);
        return true;
    }
    if (key == "fx_scanlines") {
        out.fx_scanlines = parse_bool(value);
        return true;
    }
    if (key == "fx_sparkle") {
        out.fx_sparkle = parse_bool(value);
        return true;
    }
    if (key == "fx_bloom") {
        out.fx_bloom = parse_bool(value);
        return true;
    }
    if (key == "fx_copper_bars") {
        out.fx_copper_bars = parse_bool(value);
        return true;
    }
    if (key == "fx_matrix_reveal") {
        out.fx_matrix_reveal = parse_bool(value);
        return true;
    }
    if (key == "fx_vhs_glitch") {
        out.fx_vhs_glitch = parse_bool(value);
        return true;
    }
    if (key == "fx_audio_pulse") {
        out.fx_audio_pulse = parse_bool(value);
        return true;
    }
    if (parse_animated_effect(key, value, out)) {
        return true;
    }
    return false;
}

// Window and tray settings: tray, drop zone, window position and size, recent files.
bool apply_window_key(const std::string& key, const std::string& value, Settings& out) {
    if (key == "minimize_to_tray") {
        out.minimize_to_tray = parse_bool(value);
        return true;
    }
    if (key == "floating_dropzone") {
        out.floating_dropzone = parse_bool(value);
        return true;
    }
    if (key == "dropzone_x") {
        if (auto v = parse_int(value)) {
            out.dropzone_x = *v;
        }
        return true;
    }
    if (key == "dropzone_y") {
        if (auto v = parse_int(value)) {
            out.dropzone_y = *v;
        }
        return true;
    }
    if (key == "window_x") {
        if (auto v = parse_int(value)) {
            out.window_x = *v;
        }
        return true;
    }
    if (key == "window_y") {
        if (auto v = parse_int(value)) {
            out.window_y = *v;
        }
        return true;
    }
    if (key == "window_width") {
        if (auto v = parse_int(value)) {
            out.window_width = *v;
        }
        return true;
    }
    if (key == "window_height") {
        if (auto v = parse_int(value)) {
            out.window_height = *v;
        }
        return true;
    }
    if (key.rfind("recent_", 0) == 0) {
        // Only recent_0 .. recent_9 are valid (the list holds at most 10 files); any other
        // suffix is ignored so a damaged file can neither throw nor allocate a huge list.
        const std::string_view suffix = std::string_view(key).substr(7);
        if (suffix.size() != 1 || suffix[0] < '0' || suffix[0] > '9') {
            return true;
        }
        const auto index = static_cast<std::size_t>(suffix[0] - '0');
        if (out.recent_files.size() <= index) {
            out.recent_files.resize(index + 1);
        }
        out.recent_files[index] = utf8_to_wide(value);
        return true;
    }
    return false;
}

} // namespace

void settings_from_text(std::string_view text, Settings& out) {
    out = make_default_settings();
    std::istringstream stream{std::string(text)};
    std::string line;
    while (std::getline(stream, line)) {
        const std::string_view view = trim(line);
        if (view.empty() || view.front() == '[') {
            continue;
        }
        const std::size_t eq = view.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string key = std::string(trim(view.substr(0, eq)));
        const std::string value = std::string(trim(view.substr(eq + 1)));
        if (!apply_display_key(key, value, out) && !apply_music_key(key, value, out) &&
            !apply_effects_key(key, value, out)) {
            apply_window_key(key, value, out); // unknown keys are ignored
        }
    }
    sanitize_settings(out);
}

bool load_settings(Settings& out, const std::wstring& path) {
    auto text = read_text_file(path);
    if (!text) {
        return false;
    }
    settings_from_text(*text, out);
    return true;
}

std::string settings_to_text(const Settings& settings) {
    std::ostringstream out;
    out << "[settings]\n";
    out << "theme=" << theme_string(settings.theme) << "\n";
    out << "font=" << font_string(settings.font) << "\n";
    out << "palette=" << settings.palette_name << "\n";
    out << "inverted=" << (settings.inverted ? "true" : "false") << "\n";
    out << "pixel_perfect=" << (settings.pixel_perfect ? "true" : "false") << "\n";
    out << "pin_menu_bar=" << (settings.pin_menu_bar ? "true" : "false") << "\n";
    out << "pin_status_bar=" << (settings.pin_status_bar ? "true" : "false") << "\n";
    out << "playlist_panel_open=" << (settings.playlist_panel_open ? "true" : "false") << "\n";
    out << "shuffle_mode=" << (settings.shuffle_mode ? "true" : "false") << "\n";
    out << "minimize_to_tray=" << (settings.minimize_to_tray ? "true" : "false") << "\n";
    out << "floating_dropzone=" << (settings.floating_dropzone ? "true" : "false") << "\n";
    out << "show_quick_help=" << (settings.show_quick_help ? "true" : "false") << "\n";
    out << "ansi_shade_patterns=" << ansi_shade_mode_string(settings.ansi_shade_mode) << "\n";
    out << "online_music_consent=" << online_consent_string(settings.online_music_consent) << "\n";
    out << "playlist_source=" << static_cast<int>(settings.playlist_source) << "\n";
    out << "local_playlist_path=" << wide_to_utf8(settings.local_playlist_path) << "\n";
    out << "online_playlist_url=" << wide_to_utf8(settings.online_playlist_url) << "\n";
    out << "scroll_speed=" << static_cast<int>(settings.scroll_speed) << "\n";
    out << "fx_auto_scroll=" << (settings.fx_auto_scroll ? "true" : "false") << "\n";
    out << "fx_drop_shadow=" << (settings.fx_drop_shadow ? "true" : "false") << "\n";
    out << "fx_scanlines=" << (settings.fx_scanlines ? "true" : "false") << "\n";
    out << "fx_sparkle=" << (settings.fx_sparkle ? "true" : "false") << "\n";
    out << "fx_bloom=" << (settings.fx_bloom ? "true" : "false") << "\n";
    out << "fx_copper_bars=" << (settings.fx_copper_bars ? "true" : "false") << "\n";
    out << "fx_matrix_reveal=" << (settings.fx_matrix_reveal ? "true" : "false") << "\n";
    out << "fx_vhs_glitch=" << (settings.fx_vhs_glitch ? "true" : "false") << "\n";
    out << "fx_audio_pulse=" << (settings.fx_audio_pulse ? "true" : "false") << "\n";
    for (const AnimatedEffectKey& k : animated_effect_keys) {
        out << k.key << "=" << ((settings.*k.flag) ? "true" : "false") << "\n";
    }
    out << "dropzone_x=" << settings.dropzone_x << "\n";
    out << "dropzone_y=" << settings.dropzone_y << "\n";
    out << "volume=" << settings.volume_percent << "\n";
    out << "zoom=" << settings.zoom_percent << "\n";
    out << "window_x=" << settings.window_x << "\n";
    out << "window_y=" << settings.window_y << "\n";
    out << "window_width=" << settings.window_width << "\n";
    out << "window_height=" << settings.window_height << "\n";
    for (std::size_t i = 0; i < settings.recent_files.size(); ++i) {
        out << "recent_" << i << "=" << wide_to_utf8(settings.recent_files[i]) << "\n";
    }
    return out.str();
}

bool save_settings(const Settings& settings, const std::wstring& path) {
    return write_text_file_atomic(path, settings_to_text(settings));
}

namespace {

struct SettingsLine {
    std::string key;
    std::string value;
};

// The key=value lines of a settings text in file order ([section] and blank lines skipped).
std::vector<SettingsLine> settings_lines(std::string_view text) {
    std::vector<SettingsLine> out;
    std::istringstream stream{std::string(text)};
    std::string line;
    while (std::getline(stream, line)) {
        const std::string_view view = trim(line);
        const std::size_t eq = view.find('=');
        if (view.empty() || view.front() == '[' || eq == std::string_view::npos) {
            continue;
        }
        out.push_back(
            {std::string(trim(view.substr(0, eq))), std::string(trim(view.substr(eq + 1)))});
    }
    return out;
}

bool is_recent_key(const std::string& key) {
    return key.rfind("recent_", 0) == 0;
}

const std::string* find_value(const std::vector<SettingsLine>& lines, const std::string& key) {
    for (const SettingsLine& l : lines) {
        if (l.key == key) {
            return &l.value;
        }
    }
    return nullptr;
}

std::vector<SettingsLine> recent_lines(const std::vector<SettingsLine>& lines) {
    std::vector<SettingsLine> out;
    for (const SettingsLine& l : lines) {
        if (is_recent_key(l.key)) {
            out.push_back(l);
        }
    }
    return out;
}

bool same_lines(const std::vector<SettingsLine>& a, const std::vector<SettingsLine>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].key != b[i].key || a[i].value != b[i].value) {
            return false;
        }
    }
    return true;
}

} // namespace

std::string
merge_settings_text(std::string_view disk, std::string_view baseline, std::string_view current) {
    const std::vector<SettingsLine> disk_lines = settings_lines(disk);
    const std::vector<SettingsLine> base_lines = settings_lines(baseline);
    const std::vector<SettingsLine> cur_lines = settings_lines(current);
    std::ostringstream out;
    out << "[settings]\n";
    for (const SettingsLine& l : cur_lines) {
        if (is_recent_key(l.key)) {
            continue;
        }
        const std::string* base = find_value(base_lines, l.key);
        const std::string* on_disk = find_value(disk_lines, l.key);
        const bool changed_here = base == nullptr || *base != l.value;
        out << l.key << "=" << ((changed_here || on_disk == nullptr) ? l.value : *on_disk) << "\n";
    }
    const std::vector<SettingsLine> cur_recent = recent_lines(cur_lines);
    const bool recent_changed = !same_lines(cur_recent, recent_lines(base_lines));
    for (const SettingsLine& l : recent_changed ? cur_recent : recent_lines(disk_lines)) {
        out << l.key << "=" << l.value << "\n";
    }
    return out.str();
}

namespace {
std::wstring& settings_path_override() {
    static std::wstring path;
    return path;
}
} // namespace

void set_settings_path_override(const std::wstring& path) {
    settings_path_override() = path;
}

std::wstring default_settings_path() {
    if (!settings_path_override().empty()) {
        return settings_path_override();
    }
    std::wstring dir = settings_directory();
    if (dir.empty()) {
        return L"";
    }
    if (dir.back() != L'\\' && dir.back() != L'/') {
        dir += L'\\';
    }
    return dir + L"settings.ini";
}

bool load_default_settings(Settings& out) {
    const std::wstring path = default_settings_path();
    if (path.empty()) {
        return false;
    }
    if (!load_settings(out, path)) {
        out = make_default_settings();
        return false;
    }
    return true;
}

bool save_default_settings(const Settings& settings) {
    const std::wstring path = default_settings_path();
    if (path.empty()) {
        return false;
    }
    const std::wstring dir = settings_path_override().empty() ? settings_directory() : L"";
    if (!dir.empty() && !file_exists(dir)) {
        create_directory(dir);
    }
    return save_settings(settings, path);
}

std::string font_key(FontPreset font) {
    return font_string(font);
}

std::optional<FontPreset> parse_font_key(std::string_view key) {
    for (int i = 0; i <= static_cast<int>(FontPreset::amiga); ++i) {
        const auto font = static_cast<FontPreset>(i);
        if (font_string(font) == key) {
            return font;
        }
    }
    return std::nullopt;
}

} // namespace pmnfo
