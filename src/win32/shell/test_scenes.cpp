#include "pmnfo/shell/test_scenes.h"

#include "pmnfo/shell/song_length_store.h"
#include "pmnfo/shell/window_internal.h"

#include "pmnfo/effect_catalog.h"
#include "pmnfo/file_io.h"
#include "pmnfo/marquee.h"
#include "pmnfo/palette.h"
#include "pmnfo/pixel_diff.h"
#include "pmnfo/playback_policy.h"
#include "pmnfo/rate_lerp.h"
#include "pmnfo/settings_store.h"
#include "pmnfo/shell/font_loader.h"
#include "pmnfo/shell/offscreen_target.h"
#include "pmnfo/shell/png_export.h"
#include "pmnfo/shell/theme.h"
#include "resource_ids.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <wincodec.h>
#include <windows.h>
#include <windowsx.h>

#include <psapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace pmnfo {

namespace {

PlaylistEntryInfo make_test_entry(const wchar_t* title,
                                  const wchar_t* artist,
                                  int duration_sec,
                                  bool is_remote,
                                  EntryBlockReason reason) {
    PlaylistEntryInfo entry;
    entry.display_title = title;
    entry.source_title = title;
    entry.artist = artist;
    entry.duration_sec = duration_sec;
    entry.is_remote = is_remote;
    entry.metadata_loaded = !is_remote;
    entry.block_reason = reason;
    return entry;
}

// Palette and effect scenes for --test-render; returns false when `name` is not one of them.
// "fx-<name>-scrolled" renders the same effect scene scrolled down by five lines and
// "fx-<name>-nudged" scrolled down by one pixel.
constexpr std::wstring_view scrolled_suffix = L"-scrolled";
constexpr std::wstring_view nudged_suffix = L"-nudged";

bool has_fx_suffix(std::wstring_view name, std::wstring_view suffix) noexcept {
    return name.size() > suffix.size() && name.substr(0, 3) == L"fx-" &&
           name.substr(name.size() - suffix.size()) == suffix;
}

// Length of a trailing "-scroll<N>" suffix (N = 1..999 pixels) of an fx scene name, or 0.
std::size_t scroll_px_suffix_length(std::wstring_view name, int& px) noexcept {
    constexpr std::wstring_view tag = L"-scroll";
    std::size_t digits = 0;
    while (digits < 3 && digits < name.size() && name[name.size() - 1 - digits] >= L'0' &&
           name[name.size() - 1 - digits] <= L'9') {
        ++digits;
    }
    const std::size_t len = tag.size() + digits;
    if (digits == 0 || name.size() <= len + 3 || name.substr(0, 3) != L"fx-" ||
        name.substr(name.size() - len, tag.size()) != tag) {
        return 0;
    }
    px = 0;
    for (std::size_t i = name.size() - digits; i < name.size(); ++i) {
        px = px * 10 + static_cast<int>(name[i] - L'0');
    }
    return px > 0 ? len : 0;
}

// "-rects": the reference rectangle glyph path and full-area glow blends instead of the fast
// path (glyph atlas, bounded blends), for A/B checks; it comes before "-water" in a name.
constexpr std::wstring_view rects_suffix = L"-rects";

} // namespace

bool fx_scene_uses_rects(std::wstring_view scene) noexcept {
    return scene.find(L"-rects") != std::wstring_view::npos;
}

namespace {

// "-modern" (Consolas) and "-dwrite" (embedded IBM Plex Mono: no ligatures, identical under
// Wine) switch an fx scene to a DirectWrite font; they come right after the effect name.
constexpr std::wstring_view modern_suffix = L"-modern";
constexpr std::wstring_view dwrite_suffix = L"-dwrite";

// "-font-<key>" (any settings.ini font key, e.g. "-font-cascadia_mono") right after the effect
// name selects that font. Returns the suffix position (npos when absent), its length and the
// font (none for an unknown key).
constexpr std::wstring_view font_suffix = L"-font-";

std::size_t
font_key_suffix(std::wstring_view name, std::size_t& length, std::optional<FontPreset>& font) {
    length = 0;
    font.reset();
    const std::size_t pos = name.find(font_suffix);
    if (pos == std::wstring_view::npos) {
        return pos;
    }
    const std::size_t start = pos + font_suffix.size();
    std::size_t end = name.find(L'-', start);
    end = end == std::wstring_view::npos ? name.size() : end;
    std::string key;
    for (std::size_t i = start; i < end; ++i) {
        key.push_back(name[i] < 0x80 ? static_cast<char>(name[i]) : '?');
    }
    font = parse_font_key(key);
    length = end - pos;
    return pos;
}

std::optional<FontPreset> fx_scene_font(std::wstring_view scene) {
    std::size_t length = 0;
    std::optional<FontPreset> font;
    if (font_key_suffix(scene, length, font) != std::wstring_view::npos) {
        return font;
    }
    if (scene.find(modern_suffix) != std::wstring_view::npos) {
        return FontPreset::modern;
    }
    if (scene.find(dwrite_suffix) != std::wstring_view::npos) {
        return FontPreset::ibm_plex_mono;
    }
    return std::nullopt;
}

// "-ph<N>" right after the font suffix selects the DirectWrite atlas phase count (N = 1, 4, 8
// or 16). Returns the suffix's position in `name` (npos when absent) and its length; `phases`
// gets N, or 0 when N is not a supported count.
std::size_t phase_suffix(std::wstring_view name, std::size_t& length, int& phases) noexcept {
    length = 0;
    phases = 0;
    for (std::size_t pos = name.find(L"-ph"); pos != std::wstring_view::npos;
         pos = name.find(L"-ph", pos + 1)) {
        std::size_t end = pos + 3;
        int n = 0;
        while (end < name.size() && end < pos + 5 && name[end] >= L'0' && name[end] <= L'9') {
            n = n * 10 + static_cast<int>(name[end] - L'0');
            ++end;
        }
        if (end == pos + 3 || (end < name.size() && name[end] != L'-')) {
            continue;
        }
        length = end - pos;
        phases = (n == 1 || n == 4 || n == 8 || n == 16) ? n : 0;
        return pos;
    }
    return std::wstring_view::npos;
}

// Phase count of an fx test scene's DirectWrite glyph atlas, or 0 (per-mode default) without
// "-ph<N>".
int fx_scene_phases(std::wstring_view scene) noexcept {
    std::size_t length = 0;
    int phases = 0;
    return phase_suffix(scene, length, phases) != std::wstring_view::npos ? phases : 0;
}

// "-clip" (after the font and "-ph<N>" suffixes) clips DirectWrite atlas glyphs to their cells in
// smooth mode too (pixel-perfect mode always clips), to measure seams there.
constexpr std::wstring_view clip_suffix = L"-clip";

bool fx_scene_clips(std::wstring_view scene) noexcept {
    for (std::size_t pos = scene.find(clip_suffix); pos != std::wstring_view::npos;
         pos = scene.find(clip_suffix, pos + 1)) {
        const std::size_t end = pos + clip_suffix.size();
        if (end == scene.size() || scene[end] == L'-') {
            return true;
        }
    }
    return false;
}

// "-glyphs" (after the font, "-ph<N>" and "-clip" suffixes, before "-rects") draws every text
// pass glyph by glyph instead of from the per-frame text layer (A/B measurements).
constexpr std::wstring_view glyphs_suffix = L"-glyphs";

bool fx_scene_glyphs(std::wstring_view scene) noexcept {
    for (std::size_t pos = scene.find(glyphs_suffix); pos != std::wstring_view::npos;
         pos = scene.find(glyphs_suffix, pos + 1)) {
        const std::size_t end = pos + glyphs_suffix.size();
        if (end == scene.size() || scene[end] == L'-') {
            return true;
        }
    }
    return false;
}

} // namespace

// Test hooks of a scene's view: "-rects" reference drawing, the "-ph<N>" atlas phases, "-clip"
// and "-glyphs".
void apply_scene_view_hooks(ShellDocumentView& view, std::wstring_view scene) noexcept {
    view.set_fast_path_enabled(!fx_scene_uses_rects(scene));
    view.set_text_atlas_phases(fx_scene_phases(scene));
    view.set_text_clip_always(fx_scene_clips(scene));
    view.set_text_layer_enabled(!fx_scene_glyphs(scene));
}

namespace {

// Scroll offset of an fx test scene: five lines, N pixels, one pixel or none.
// "ansi-scroll<N>[-z<Z>]": an ANSI input without effects, scrolled by N DIPs at zoom Z %.
bool parse_ansi_scroll_scene(const wchar_t* scene, int& scroll, int& zoom) noexcept {
    scroll = 0;
    zoom = 100;
    if (scene == nullptr || std::wcsncmp(scene, L"ansi-scroll", 11) != 0) {
        return false;
    }
    wchar_t* end = nullptr;
    const long n = std::wcstol(scene + 11, &end, 10);
    if (end == scene + 11 || n < 0 || n > 100000) {
        return false;
    }
    scroll = static_cast<int>(n);
    if (*end == L'\0') {
        return true;
    }
    if (std::wcsncmp(end, L"-z", 2) != 0) {
        return false;
    }
    wchar_t* zend = nullptr;
    const long z = std::wcstol(end + 2, &zend, 10);
    zoom = static_cast<int>(z);
    return zend != end + 2 && *zend == L'\0' && z >= 25 && z <= 400;
}

} // namespace

float fx_scene_scroll(const wchar_t* scene, float line_h) noexcept {
    if (scene == nullptr) {
        return 0.0f;
    }
    int ansi_scroll = 0;
    int ansi_zoom = 100;
    if (parse_ansi_scroll_scene(scene, ansi_scroll, ansi_zoom)) {
        return static_cast<float>(ansi_scroll);
    }
    if (has_fx_suffix(scene, scrolled_suffix)) {
        return line_h * 5.0f;
    }
    int px = 0;
    if (scroll_px_suffix_length(scene, px) > 0) {
        return static_cast<float>(px);
    }
    return has_fx_suffix(scene, nudged_suffix) ? 1.0f : 0.0f;
}

namespace {

// Removes a trailing font suffix ("-modern", "-dwrite" or "-font-<key>" with a known key) from
// `name`; an unknown key stays, so the scene is unknown.
void strip_font_suffix(std::wstring& name) {
    // "-font-<key>" first: "-font-modern" also ends with "-modern".
    std::size_t length = 0;
    std::optional<FontPreset> font;
    const std::size_t pos = font_key_suffix(name, length, font);
    if (pos != std::wstring::npos) {
        if (font && pos + length == name.size()) {
            name.resize(pos);
        }
        return;
    }
    for (const std::wstring_view suffix : {modern_suffix, dwrite_suffix}) {
        if (has_fx_suffix(name, suffix)) {
            name.resize(name.size() - suffix.size());
            return;
        }
    }
}

// Base fx scene name without its suffixes and aliases; `add_water` is set by "-water".
std::wstring fx_scene_base_name(const std::wstring& full_name, bool& add_water) {
    std::wstring name = full_name;
    for (const std::wstring_view suffix : {scrolled_suffix, nudged_suffix}) {
        if (has_fx_suffix(name, suffix)) {
            name.resize(name.size() - suffix.size());
        }
    }
    int scroll_px = 0;
    name.resize(name.size() - scroll_px_suffix_length(name, scroll_px));
    // "-scrolling" is only read by the frame benchmark (it scrolls a little every frame).
    constexpr std::wstring_view scrolling_suffix = L"-scrolling";
    if (has_fx_suffix(name, scrolling_suffix)) {
        name.resize(name.size() - scrolling_suffix.size());
    }
    // "fx-<effect>-water" adds Playing With Water (with its scripted stroke) to an effect scene.
    constexpr std::wstring_view water_suffix = L"-water";
    add_water = name != L"fx-water" && has_fx_suffix(name, water_suffix);
    if (add_water) {
        name.resize(name.size() - water_suffix.size());
    }
    for (const std::wstring_view suffix : {rects_suffix, glyphs_suffix, clip_suffix}) {
        if (has_fx_suffix(name, suffix)) {
            name.resize(name.size() - suffix.size());
        }
    }
    // A "-ph<N>" with an unsupported N stays in the name, so the scene is unknown.
    std::size_t ph_length = 0;
    int ph = 0;
    const std::size_t ph_pos = phase_suffix(name, ph_length, ph);
    if (ph_pos != std::wstring::npos && ph > 0 && ph_pos + ph_length == name.size()) {
        name.resize(ph_pos);
    }
    strip_font_suffix(name);
    if (name == L"fx-bad-dreams-burst") {
        name = L"fx-bad-dreams"; // same settings; the renderer picks a time inside a burst
    }
    if (name == L"fx-chrome-palette") {
        name = L"fx-chrome"; // same settings; the background override is off
    }
    if (name == L"fx-ocean-late" || name == L"fx-ocean-calm") {
        name = L"fx-ocean"; // same settings at a later moment of the wave (fx_scene_time)
    }
    return name;
}

// Scenes that are not a single colouring effect: Phosphor Bloom, the Neon palette and the
// combined effects scene.
bool apply_special_test_scene(const std::wstring& name, Settings& s) {
    if (name == L"fx-bloom") {
        s.font = FontPreset::classic_pc;
        s.palette_name = "Default";
        s.fx_drop_shadow = false;
        s.fx_scanlines = false;
        s.fx_bloom = true;
        return true;
    }
    if (name == L"neon" || name == L"neon-inverted") {
        s.palette_name = "Neon City";
        s.inverted = (name == L"neon-inverted");
        return true;
    }
    if (name == L"fx-combined") {
        s.font = FontPreset::classic_pc;
        s.palette_name = "Default";
        s.fx_drop_shadow = false;
        s.fx_summer_flames = true;
        s.fx_bad_dreams = true;
        s.fx_scanlines = true;
        return true;
    }
    return false;
}

bool apply_fx_effect_scene(const std::wstring& name, bool add_water, Settings& s) {
    if (apply_special_test_scene(name, s)) {
        return true;
    }
    struct FxScene {
        const wchar_t* name;
        bool Settings::* flag;
        FontPreset font;
    };
    static constexpr std::array<FxScene, 15> fx_scenes = {{
        {L"fx-gradient", &Settings::fx_gradient_words, FontPreset::jetbrains_mono},
        {L"fx-liquid", &Settings::fx_liquid_dream, FontPreset::classic_pc},
        {L"fx-flames", &Settings::fx_summer_flames, FontPreset::classic_pc},
        {L"fx-bad-dreams", &Settings::fx_bad_dreams, FontPreset::classic_pc},
        {L"fx-hologram", &Settings::fx_hologram_panda, FontPreset::classic_pc},
        {L"fx-matrix", &Settings::fx_matrix_flow, FontPreset::classic_pc},
        {L"fx-blooming", &Settings::fx_blooming_spring, FontPreset::classic_pc},
        {L"fx-rainbow", &Settings::fx_rainbow_hearts, FontPreset::jetbrains_mono},
        {L"fx-chrome", &Settings::fx_rolling_chrome, FontPreset::classic_pc},
        {L"fx-ripple", &Settings::fx_smooth_ripple, FontPreset::classic_pc},
        {L"fx-arcade", &Settings::fx_arcade_nights, FontPreset::classic_pc},
        {L"fx-crt", &Settings::fx_scanlines, FontPreset::classic_pc},
        {L"fx-copper", &Settings::fx_copper_bars, FontPreset::classic_pc},
        {L"fx-ocean", &Settings::fx_ocean_waves, FontPreset::classic_pc},
        {L"fx-water", &Settings::fx_playing_with_water, FontPreset::classic_pc},
    }};
    for (const FxScene& sc : fx_scenes) {
        if (name == sc.name) {
            s.fx_drop_shadow = false;
            s.fx_scanlines = false;
            s.font = sc.font;
            s.palette_name = "Default";
            s.*sc.flag = true;
            s.fx_playing_with_water = s.fx_playing_with_water || add_water;
            return true;
        }
    }
    return false;
}

bool apply_fx_test_scene(const std::wstring& full_name, Settings& s) {
    bool add_water = false;
    const std::wstring name = fx_scene_base_name(full_name, add_water);
    if (!apply_fx_effect_scene(name, add_water, s)) {
        return false;
    }
    if (const std::optional<FontPreset> font = fx_scene_font(full_name)) {
        s.font = *font;
    }
    return true;
}

} // namespace

// Fixed animation time of a --test-render scene, so screenshots are reproducible: the middle of
// the first Bad Dreams burst, the Phosphor Bloom peak, or a later Ocean wave moment.
float fx_scene_time(std::wstring_view scene_name, const Settings& s) {
    if (s.fx_bad_dreams && scene_name.find(L"burst") != std::wstring_view::npos) {
        float t = 1.3f;
        for (int guard = 0; guard < 2000 && !glitch_state(t).burst; ++guard) {
            t += 0.01f;
        }
        return t + 0.15f;
    }
    const auto starts = [&](std::wstring_view prefix) {
        return scene_name.substr(0, prefix.size()) == prefix;
    };
    if (starts(L"fx-bloom")) {
        return 1.5707963f / 1.15f; // bloom_wave = 1
    }
    if (starts(L"fx-ocean-late")) {
        return 3.9f; // the front is about three quarters down the window
    }
    if (starts(L"fx-ocean-calm")) {
        return 8.95f; // every line has settled before the next wave
    }
    if (starts(L"fx-ocean")) {
        return 1.9f; // the front is about a third down the window, lines colliding
    }
    return 1.3f;
}

namespace {

// Playback-bar variants of the "playlist" scene: "-drag" (the bar dragged to half of the
// 3:05 track), "-unknown" (an item whose length is not known yet) and "-light" (light theme).
bool apply_playback_bar_scene(const std::wstring& name,
                              Settings& s,
                              OverlayUiState& ui,
                              std::wstring& search_query) {
    if (name != L"playlist-drag" && name != L"playlist-unknown" && name != L"playlist-light") {
        return false;
    }
    apply_test_scene(L"playlist", s, ui, search_query);
    ui.hovered_block_marker = -1;
    if (name == L"playlist-light") {
        s.theme = UiTheme::light;
    } else if (name == L"playlist-drag") {
        ui.seek_bar_dragging = true;
        ui.seek_bar_hovered = true;
        ui.seek_preview_ratio = 0.5f;
    } else {
        ui.track_duration_sec = 0;
        ui.track_elapsed_sec = 12;
        ui.track_progress_ratio = 0.0f;
    }
    return true;
}

// Long-title scenes: "playlist-long" (rows cut with an ellipsis), "playlist-tooltip" and
// "playlist-tooltip-edge" (the full-text tooltip, flipped at the window edges).
bool apply_long_title_scene(const std::wstring& name,
                            Settings& s,
                            OverlayUiState& ui,
                            std::wstring& search_query) {
    if (name == L"playlist-tags") { // rows of tagged MP3/OGG/FLAC/WAV files and an untagged one
        apply_test_scene(L"playlist", s, ui, search_query);
        ui.hovered_block_marker = -1;
        ui.playlist_items = {
            make_test_entry(L"\u00C1rv\u00EDzt\u0171r\u0151 t\u00FCk\u00F6rf\u00FAr\u00F3g\u00E9p",
                            L"\u00DCnnep Egy\u00FCttes",
                            3,
                            false,
                            EntryBlockReason::none),
            make_test_entry(L"Memento Mori", L"Leviathan", 3, false, EntryBlockReason::none),
            make_test_entry(L"Second Reality", L"Skaven", 3, false, EntryBlockReason::none),
            make_test_entry(
                L"Wav C\u00EDm", L"Wav El\u0151ad\u00F3", 3, false, EntryBlockReason::none),
            make_test_entry(L"mono.wav", L"", 3, false, EntryBlockReason::none)};
        return true;
    }
    if (name != L"playlist-long" && name != L"playlist-tooltip" &&
        name != L"playlist-tooltip-edge") {
        return false;
    }
    apply_test_scene(L"playlist", s, ui, search_query);
    ui.playlist_items[0] =
        make_test_entry(L"Batman (1989)(Nobuyuki Kun & Sodaka San - Sunsoft)(11 Songs).zip",
                        L"Naoki Kodaka, Nobuyuki Hara, Shinichi Seya",
                        94,
                        false,
                        EntryBlockReason::none);
    ui.playlist_items[3] = make_test_entry(
        L"An Extremely Long Tune Title That Will Never Fit Into The Playlist Row.sid",
        L"Some Composer With A Rather Long Name And A Group Name",
        180,
        false,
        EntryBlockReason::none);
    ui.hovered_block_marker = -1;
    if (name != L"playlist-long") {
        ui.hovered_playlist_row = 3;
        ui.tooltip_row = 3;
        ui.tooltip_visible = true;
        ui.tooltip_x = name == L"playlist-tooltip" ? 820.0f : 990.0f;
        ui.tooltip_y = name == L"playlist-tooltip" ? 250.0f : 690.0f;
    }
    return true;
}

// Scrollbar scenes of an overflowing 40-entry playlist: "playlist-scroll" (thin, at rest) and
// "playlist-scroll-hover" (widened while the pointer is over it).
bool apply_playlist_scrollbar_scene(const std::wstring& name,
                                    Settings& s,
                                    OverlayUiState& ui,
                                    std::wstring& search_query) {
    if (name != L"playlist-scroll" && name != L"playlist-scroll-hover") {
        return false;
    }
    apply_test_scene(L"playlist", s, ui, search_query);
    ui.hovered_block_marker = -1;
    ui.playlist_items.clear();
    for (int k = 1; k <= 40; ++k) {
        const std::wstring title = L"Track " + std::to_wstring(k) + L".mod";
        ui.playlist_items.push_back(
            make_test_entry(title.c_str(), L"ProTracker", 120 + k, false, EntryBlockReason::none));
    }
    ui.playlist_scroll_px = 6.0f * playlist_row_height;
    if (name == L"playlist-scroll-hover") {
        ui.playlist_scrollbar_hovered = true;
        ui.playlist_scrollbar_active = 1.0f;
    }
    return true;
}

// Track Information scenes: "track-info" (short values), "track-info-long-wide" and
// "track-info-long-narrow" (a long title in a 1200 / 640 px window) and "track-info-huge" (a
// value cut after three lines, an unbreakable word).
bool apply_track_info_scene(const std::wstring& name, OverlayUiState& ui) {
    if (name == L"track-info-album") {
        ui.track_info_modal_open = true;
        ui.track_title = L"\u00C1rv\u00EDzt\u0171r\u0151 t\u00FCk\u00F6rf\u00FAr\u00F3g\u00E9p";
        ui.track_artist = L"\u00DCnnep";
        ui.track_album = L"Second Reality (Remastered Soundtrack Collection)";
        ui.track_format = L"MP3 \u00B7 320 kbps \u00B7 44.1 kHz \u00B7 Stereo";
        ui.track_url = L"C:\\Music\\unnep - arvizturo.mp3";
        return true;
    }
    if (name != L"track-info" && name != L"track-info-plain" && name != L"track-info-long-wide" &&
        name != L"track-info-long-narrow" && name != L"track-info-huge") {
        return false;
    }
    ui.track_info_modal_open = true;
    ui.track_title = L"Commando #3";
    ui.track_artist = L"Rob Hubbard";
    ui.track_format = L"Commodore 64 SID (.SID)";
    ui.track_url = L"C:\\Music\\two_sids.zip";
    ui.track_member = name == L"track-info-plain" ? std::wstring() : L"tunes/Commando.sid";
    if (name == L"track-info-plain") {
        ui.track_url = L"C:\\Music\\space_debris.mod";
    }
    if (name == L"track-info-long-wide" || name == L"track-info-long-narrow") {
        ui.track_title = L"Batman (1989)(Nobuyuki Kun & Sodaka San - Sunsoft)(11 Songs) - "
                         L"Stage 1 Theme (Gotham City Streets, Extended Version)";
        ui.track_artist = L"Naoki Kodaka, Nobuyuki Hara, Shinichi Seya";
    } else if (name == L"track-info-huge") {
        ui.track_title = L"An Absurdly Long Title Made Of Many Words That Goes On And On "
                         L"Without End So That Even The Widest Track Information Window "
                         L"Has To Wrap It Over More Than Three Lines Before It Finally "
                         L"Stops Somewhere Far Beyond The Third Line Of The Value Column "
                         L"Where An Ellipsis Must Appear Instead Of The Rest Of The Text, "
                         L"Which Keeps Going With Even More Words Nobody Will Ever Read, "
                         L"Because A Fourth And Even A Fifth Line Would Be Needed To Show "
                         L"All Of It In The Track Information Window";
        ui.track_artist = L"A_Single_Unbreakable_Artist_Name_That_Is_Much_Longer_Than_One_"
                          L"Line_Of_The_Value_Column_And_Must_Break_Inside_The_Word_Itself_"
                          L"To_Fit_Into_The_Card";
        ui.track_format = L"Commodore 64 SID (.SID)";
    }
    return true;
}

} // namespace

namespace {

// Menu scenes: the search bar, the File, Effects (also scrolled) and Fonts menus.
bool apply_menu_scene(const std::wstring& name,
                      Settings& s,
                      OverlayUiState& ui,
                      std::wstring& search_query) {
    if (name == L"search" || name == L"search-bitmap") {
        // DirectWrite font for "search" (advance differs from 8 px), VGA bitmap font otherwise.
        s.font = (name == L"search") ? FontPreset::jetbrains_mono : FontPreset::classic_pc;
        s.pixel_perfect = false;
        ui.search_visible = true;
        search_query = L"drag";
        return true;
    }
    if (name == L"file-menu" || name == L"effects-menu") {
        ui.open_top_menu = (name == L"file-menu") ? 0 : 3;
        return true;
    }
    if (name == L"effects-menu-scrolled") {
        ui.open_top_menu = 3;
        ui.dropdown_scroll_menu = 3;
        ui.dropdown_scroll = 100000.0f; // clamped to the bottom when drawn
        s.fx_matrix_flow = true;
        ui.hovered_dropdown_item = 24; // Screensaver Mode
        return true;
    }
    if (name == L"fonts-menu") {
        ui.open_top_menu = 2;
        s.font = FontPreset::fira_code;
        return true;
    }
    return false;
}

// Status-bar scenes: subtune selector, single track, minimum width and marquee.
bool apply_status_scene(const std::wstring& name,
                        Settings& s,
                        OverlayUiState& ui,
                        std::wstring& search_query) {
    if (name == L"subtunes") {
        s.pin_status_bar = true;
        ui.playback_playing = true;
        ui.track_title = L"Commando #3";
        ui.track_elapsed_sec = 2;
        ui.track_duration_sec = 6;
        ui.subtune_index = 2;
        ui.subtune_count = 38;
        ui.hovered_subtune_btn = 1;
        return true;
    }
    if (name == L"status-single" || name == L"status-min" || name == L"status-marquee") {
        apply_test_scene(L"subtunes", s, ui, search_query);
        if (name == L"status-single") {
            ui.track_title = L"Commando";
            ui.subtune_index = 0;
            ui.subtune_count = 1;
        } else if (name == L"status-marquee") {
            ui.track_title = L"The Very Long Title Of A Subtune That Does Not Fit Beside "
                             L"The Transport Controls #12";
            ui.title_scroll_px = 120.0f;
        }
        return true;
    }
    return false;
}

// Playlist scenes: loading, and a list with playable and unplayable entries.
bool apply_playlist_scene(const std::wstring& name, Settings& s, OverlayUiState& ui) {
    if (name == L"playlist-drop") { // the Open Playlist card after dropping a playlist file
        ui.playlist_drop_modal_open = true;
        ui.playlist_drop_label = L"Chiptune Favourites (2026 edition).m3u8";
        ui.playlist_drop_default = 1;
        ui.hovered_modal_control = 2;
        return true;
    }
    if (name == L"playlist-loading") {
        s.playlist_panel_open = true;
        ui.playlist_loading = true;
        return true;
    }
    if (name == L"playlist") {
        s.playlist_panel_open = true;
        s.online_music_consent = OnlineMusicConsent::disabled_skip;
        ui.playback_playing = true;
        ui.active_playlist_index = 0;
        ui.track_title = L"Local Module";
        ui.track_elapsed_sec = 72;
        ui.track_duration_sec = 185;
        ui.track_progress_ratio = 72.0f / 185.0f;
        ui.playlist_items = {
            make_test_entry(L"Local Module", L"ProTracker", 185, false, EntryBlockReason::none),
            make_test_entry(L"web_tune.xm", L"", 0, true, EntryBlockReason::remote_disabled),
            make_test_entry(L"broken.zip", L"", 0, false, EntryBlockReason::load_failed),
            make_test_entry(L"chip.sid", L"C64 Artist", 180, false, EntryBlockReason::none),
            make_test_entry(L"stream.mod", L"", 0, true, EntryBlockReason::remote_disabled)};
        ui.playlist_items[1].block_detail = L"Online playback disabled in Settings";
        ui.playlist_items[2].block_detail = L"HTTP 503 Service Unavailable (after 3 attempts)";
        ui.hovered_block_marker = 2;
        return true;
    }
    return false;
}

// Dialog scenes: About, Settings (lists, scrolled), consent and the message boxes.
bool apply_dialog_scene(const std::wstring& name,
                        Settings& s,
                        OverlayUiState& ui,
                        std::wstring& search_query) {
    if (name == L"about" || name == L"about-small" || name == L"about-small-scrolled") {
        ui.about_modal_open = true;
        ui.about_scroll_px = (name == L"about-small-scrolled") ? 100000.0f : 0.0f; // clamped
        return true;
    }
    if (name == L"settings" || name.rfind(L"settings-", 0) == 0) {
        s.online_music_consent = OnlineMusicConsent::disabled_skip;
        ui.settings_modal_open = true;
        ui.palette_dropdown_open =
            (name == L"settings-palette" || name == L"settings-small-palette");
        ui.font_dropdown_open = (name == L"settings-font");
        // clamped to the last row when drawn (480 px window)
        ui.settings_scroll_px = (name == L"settings-small-scrolled") ? 100000.0f : 0.0f;
        SongLengthStatus st;
        st.state = SongLengthState::ready;
        st.tunes = 61157;
        st.updated = L"2026-11-30";
        ui.song_lengths_text = describe_song_length_status(st);
        return true;
    }
    if (name == L"consent") {
        ui.network_consent_modal_open = true;
        ui.pending_consent_label = L"https://example.org/music/tune.xm";
        return true;
    }
    if (name == L"unsupported-file") {
        ui.message_modal_open = true;
        ui.message_title = L"Unsupported File";
        ui.message_heading = L"setup.exe";
        ui.message_body = unsupported_file_text;
        ui.hovered_modal_control = 1;
        return true;
    }
    if (name == L"message") {
        apply_test_scene(L"playlist", s, ui, search_query);
        ui.message_modal_open = true;
        ui.message_title = L"Track Unavailable";
        ui.message_heading = ui.playlist_items[2].display_title;
        ui.message_body = ui.playlist_items[2].block_detail;
        ui.hovered_modal_control = 1;
        return true;
    }
    return false;
}

// Document scenes: no Welcome Screen, ANSI scroll positions and the ANSI shade, menu and CRT views.
bool apply_document_scene(const std::wstring& name,
                          Settings& s,
                          OverlayUiState& ui,
                          std::wstring& search_query) {
    if (name == L"no-quick-help") {
        s.show_quick_help = false;
        return true;
    }
    int ansi_scroll = 0;
    int ansi_zoom = 100;
    if (parse_ansi_scroll_scene(name.c_str(), ansi_scroll, ansi_zoom)) {
        s.fx_drop_shadow = false; // only the scroll position differs between two frames
        s.fx_scanlines = false;
        s.zoom_percent = ansi_zoom;
        return true;
    }
    if (name == L"ansi-always-smooth") { // with an ANSI input: shade glyphs as flat colours
        s.fx_drop_shadow = false;
        s.fx_scanlines = false;
        s.ansi_shade_mode = AnsiShadeMode::always_smooth;
        return true;
    }
    if (name == L"ansi-effects-menu") { // with an ANSI input: colouring entries disabled
        apply_test_scene(L"effects-menu", s, ui, search_query);
        s.fx_summer_flames = true;
        return true;
    }
    if (name == L"ansi-copper") { // with an ANSI input: Copper Bars over the solid blocks
        s.fx_drop_shadow = false;
        s.fx_scanlines = false;
        s.fx_copper_bars = true;
        return true;
    }
    if (name == L"ansi-crt") { // with an ANSI input: combinable effects over the colours
        s.fx_scanlines = true;
        s.fx_drop_shadow = true;
        s.fx_bloom = true;
        s.font = FontPreset::cascadia_mono; // overridden by the VGA font for ANSI art
        return true;
    }
    return false;
}

} // namespace

bool apply_test_scene(const wchar_t* scene,
                      Settings& s,
                      OverlayUiState& ui,
                      std::wstring& search_query) {
    const std::wstring name = (scene != nullptr) ? scene : L"default";
    if (name == L"default" || apply_fx_test_scene(name, s) ||
        apply_playback_bar_scene(name, s, ui, search_query) ||
        apply_long_title_scene(name, s, ui, search_query) ||
        apply_playlist_scrollbar_scene(name, s, ui, search_query) ||
        apply_track_info_scene(name, ui)) {
        return true;
    }
    return apply_menu_scene(name, s, ui, search_query) ||
           apply_status_scene(name, s, ui, search_query) || apply_playlist_scene(name, s, ui) ||
           apply_dialog_scene(name, s, ui, search_query) ||
           apply_document_scene(name, s, ui, search_query);
}

namespace {

// Quick Help screen, or an empty canvas when the user disabled it in Settings.

} // namespace

} // namespace pmnfo
