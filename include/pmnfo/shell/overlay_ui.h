#pragma once

#include "pmnfo/settings.h"
#include "pmnfo/settings_layout.h"
#include "pmnfo/shell/audio_engine.h"
#include "pmnfo/shell/com_ptr.h"
#include "pmnfo/shell/theme.h"
#include "pmnfo/status_layout.h"

#include <array>
#include <cstddef>
#include <d2d1.h>
#include <dwrite.h>
#include <string>
#include <utility>
#include <vector>

namespace pmnfo {

constexpr float menubar_height = 28.0f;
constexpr float statusbar_height = 26.0f;
constexpr float searchbar_height = 34.0f;
constexpr float playlist_panel_width = 276.0f;
constexpr float playlist_row_height = 40.0f;
constexpr float palette_dropdown_visible_rows = 8.0f;
constexpr float palette_dropdown_row_h = 26.0f;

enum class ShellActionId {
    none = 0,
    file_open,
    file_close,
    file_export_png,
    file_recent_0,
    file_recent_1,
    file_recent_2,
    file_recent_3,
    file_recent_4,
    file_recent_5,
    file_recent_6,
    file_recent_7,
    file_recent_8,
    file_recent_9,
    file_clear_recent,
    file_minimize_tray,
    file_exit,
    view_font_modern,
    view_font_cascadia,
    view_font_jetbrains,
    view_font_monaspace,
    view_font_ibm_plex,
    view_font_anonymous,
    view_font_comic,
    view_font_fantasma,
    view_font_fira_code,
    view_font_meslo,
    view_font_classic_pc,
    view_font_amiga,
    view_pixel_perfect,
    view_invert,
    view_palette_prev,
    view_palette_next,
    view_zoom_in,
    view_zoom_out,
    view_zoom_reset,
    view_find,
    // One id per Effects menu toggle, in effect_toggles() order.
    effects_toggle_0,
    effects_toggle_last = effects_toggle_0 + 21,
    effects_screensaver,
    playback_toggle,
    playback_play,
    playback_pause,
    playback_stop,
    playback_prev,
    playback_next,
    playback_shuffle_toggle,
    playback_playlist_toggle,
    playback_vol_up,
    playback_vol_down,
    playback_track_info,
    settings_open,
    about_open,
    settings_pin_menu,
    settings_pin_status,
    settings_theme_toggle
};

struct DropdownEntry {
    std::wstring label;
    std::wstring shortcut;
    ShellActionId action = ShellActionId::none;
    bool checked = false;
    bool separator = false;
    bool enabled = true;
};

struct OverlayUiState {
    float menu_reveal = 0.0f;
    float status_reveal = 0.0f;
    bool menu_forced_by_alt = false;
    int hovered_top_menu = -1;
    int open_top_menu = -1;
    int hovered_dropdown_item = -1;
    bool search_visible = false;
    bool settings_modal_open = false;
    bool about_modal_open = false;
    float about_scroll_px = 0.0f; // About body scroll offset (reset when it opens)
    bool track_info_modal_open = false;
    bool network_consent_modal_open = false;
    bool message_modal_open = false;
    // Open Playlist card shown when a playlist file is dropped: its file name and the default
    // button that Enter triggers (1 Load Playlist, 2 Open as Text, 3 Cancel).
    bool playlist_drop_modal_open = false;
    std::wstring playlist_drop_label;
    int playlist_drop_default = 1;
    bool playlist_loading = false;
    std::size_t subtune_index = 0; // 0-based item of the current entry
    std::size_t subtune_count = 0;
    int hovered_subtune_btn = -1;
    std::wstring song_lengths_text = L"Not installed  \u2022 Download";
    std::wstring message_title;
    std::wstring message_heading;
    std::wstring message_body;
    bool palette_dropdown_open = false;
    float palette_dropdown_scroll = 0.0f;
    int hovered_palette_item = -1;
    // Top-menu dropdown scrolling (only when the menu is taller than the window). The offset
    // belongs to `dropdown_scroll_menu`; any other open menu starts unscrolled.
    float dropdown_scroll = 0.0f;
    int dropdown_scroll_menu = -1;
    bool dropdown_scrollbar_dragging = false;
    int dropdown_drag_start_y = 0;
    float dropdown_drag_start_scroll = 0.0f;
    bool palette_scrollbar_dragging = false;
    int palette_drag_start_y = 0;
    float palette_drag_start_scroll = 0.0f;
    bool font_dropdown_open = false;
    float font_dropdown_scroll = 0.0f;
    float settings_scroll_px = 0.0f; // Settings rows scroll offset (reset when it opens)
    int hovered_font_item = -1;
    bool font_scrollbar_dragging = false;
    int font_drag_start_y = 0;
    float font_drag_start_scroll = 0.0f;
    bool screensaver_active = false;
    bool playback_playing = false;
    bool playback_loading = false;
    int volume_percent = 25;
    bool volume_slider_hovered = false;
    bool volume_slider_dragging = false;
    bool menu_pin_hovered = false;
    bool status_pin_hovered = false;
    bool playlist_btn_hovered = false;
    bool playlist_info_hovered = false;
    int hovered_block_marker = -1; // playlist row whose red X marker is under the pointer
    bool seek_bar_hovered = false;
    bool seek_bar_dragging = false;
    float seek_preview_ratio = 0.0f;
    float track_progress_ratio = 0.0f;
    int hovered_audio_btn = -1;
    int hovered_playlist_row = -1;
    // The shown document is ANSI art: colouring effects, palette, invert and fonts are disabled.
    bool ansi_document = false;
    std::wstring ansi_size_text; // e.g. "ANSI 80\u00D725", shown instead of the palette name
    // Full-text tooltip of a truncated playlist row: the row it belongs to (-1: none), whether it
    // is shown, and the pointer position it is placed next to.
    int tooltip_row = -1;
    bool tooltip_visible = false;
    float tooltip_x = 0.0f;
    float tooltip_y = 0.0f;
    float playlist_scroll_px = 0.0f;
    bool playlist_scrollbar_dragging = false;
    bool playlist_scrollbar_hovered = false;
    float playlist_scrollbar_active = 0.0f; // 0 thin .. 1 wide; animated toward hover / drag
    int playlist_drag_start_y = 0;
    float playlist_drag_start_scroll = 0.0f;
    std::vector<PlaylistEntryInfo> playlist_items;
    std::size_t active_playlist_index = 0;
    int hovered_modal_control = -1;
    std::wstring track_title;
    std::wstring track_artist;
    std::wstring track_format;
    std::wstring track_url;    // plain path or URL of the playlist entry
    std::wstring track_member; // file inside the archive, empty for a plain file
    std::wstring track_album;  // album tag, empty when there is none
    std::wstring pending_consent_label;
    std::wstring status_notice; // transient status-bar message (e.g. export result)
    // Track-info marquee: horizontal offset of the text (0 when it fits).
    float title_scroll_px = 0.0f;
    int track_elapsed_sec = 0;
    int track_duration_sec = 0;
    float url_scroll_px = 0.0f;
    std::size_t url_sel_start = 0;
    std::size_t url_sel_end = 0;
    bool url_selecting = false;
};

std::vector<DropdownEntry>
build_top_menu_entries(int menu_index, const Settings& settings, const OverlayUiState& ui);

D2D1_RECT_F top_menu_pill_rect(int menu_index, float menu_top) noexcept;
// Layout of an open top-menu dropdown, limited to the window height and scrolled by `scroll`.
struct DropdownGeometry {
    D2D1_RECT_F panel{};
    float scroll = 0.0f;     // clamped to [0, max_scroll]
    float max_scroll = 0.0f; // 0 when every entry fits
    D2D1_RECT_F track{};     // scrollbar track (valid when max_scroll > 0)
    D2D1_RECT_F thumb{};
};
DropdownGeometry dropdown_geometry(int menu_index,
                                   float menu_bottom,
                                   std::size_t entry_count,
                                   float window_h,
                                   float scroll) noexcept;
// Scroll offset of the open dropdown (0 when the stored offset belongs to another menu).
float dropdown_scroll_for(const OverlayUiState& ui) noexcept;
int hit_test_top_menu(float x, float y, float menu_top, float menu_reveal) noexcept;
int hit_test_dropdown_entry(const DropdownGeometry& geo,
                            const std::vector<DropdownEntry>& entries,
                            float x,
                            float y) noexcept;
bool hit_test_dropdown_scrollbar(const DropdownGeometry& geo, float x, float y) noexcept;

// Geometry of the Settings card: rows grouped under section labels, scrolled by `scroll_px`
// (clamped) when the card is clamped to the window height.
struct SettingsLayout {
    D2D1_RECT_F card{};
    D2D1_RECT_F viewport{}; // the area the rows scroll in (below the title)
    float scroll = 0.0f;
    float max_scroll = 0.0f;
    std::array<D2D1_RECT_F, settings_row_total> rows{}; // indexed by SettingsRow id
    std::vector<std::pair<const wchar_t*, D2D1_RECT_F>> section_labels;
};
SettingsLayout settings_layout(float window_w, float window_h, float scroll_px);
// The palette and font lists open below their rows at the current content scroll.
D2D1_RECT_F settings_palette_list_rect(float window_w, float window_h, float content_scroll);
D2D1_RECT_F settings_font_list_rect(float window_w, float window_h, float content_scroll);
// -2 outside the card, -1 inside, 0 close button, SettingsRow id + 1 for a row.
int hit_test_settings_modal(float window_w, float window_h, float content_scroll, float x, float y);
// Settings rows (0-based) that do nothing while ANSI art is shown: Palette, Font Preset and
// Invert Palette.
bool settings_row_disabled_for_ansi(int row) noexcept;
int hit_test_palette_dropdown(
    float window_w, float window_h, float content_scroll, float scroll_px, float x, float y);
bool hit_test_palette_scrollbar(
    float window_w, float window_h, float content_scroll, float x, float y);
float max_palette_dropdown_scroll() noexcept;
int hit_test_font_dropdown(
    float window_w, float window_h, float content_scroll, float scroll_px, float x, float y);
bool hit_test_font_scrollbar(
    float window_w, float window_h, float content_scroll, float x, float y);
float max_font_dropdown_scroll() noexcept;
FontPreset font_preset_from_dropdown_index(int index) noexcept;

// Drops cached overlay brushes and text formats; call when the render target or the
// DirectWrite factory is released (device loss, offscreen rendering, shutdown).
void overlay_resources_reset() noexcept;

// About window, sized to its text: the card is at most 560 px wide (window width - 48) and as
// tall as the text, clamped to the window; when clamped, the body scrolls (`max_scroll` > 0).
struct AboutLayout {
    struct Block {
        ComPtr<IDWriteTextLayout> layout;
        float y = 0.0f; // top, relative to the start of the body (before scrolling)
        bool heading = false;
    };
    D2D1_RECT_F card{};
    D2D1_RECT_F viewport{}; // the area the body scrolls in, below the title
    float max_scroll = 0.0f;
    std::vector<Block> blocks;
};
const AboutLayout& about_layout(IDWriteFactory* wf, float window_w, float window_h);
// -2 outside the card, -1 inside, 0 close button.
int hit_test_about_modal(const AboutLayout& layout, float x, float y) noexcept;

// Message box modal: -2 outside the card, -1 inside, 0 close button, 1 OK button.
D2D1_RECT_F message_modal_rect(float window_w, float window_h) noexcept;
int hit_test_message_modal(float window_w, float window_h, float x, float y) noexcept;

// Geometry of the Track Information window, sized to its content: the width follows the widest
// value (460 px up to the window width minus 48 px), values wrap under their column at word
// boundaries (at most 3 lines, then an ellipsis), and the height follows. The source URL stays
// one horizontally scrolling line and does not widen the window.
struct TrackInfoLayout {
    D2D1_RECT_F card{};
    float value_x = 0.0f; // left edge of the value column
    // Value rows: 0 Title, 1 Artist, 2 Album (only with an album tag), 3 Format, and below
    // Source 4 File (only for an archive member).
    static constexpr int row_count = 5;
    D2D1_RECT_F labels[row_count]{};
    D2D1_POINT_2F value_origin[row_count]{};     // where each value layout is drawn
    ComPtr<IDWriteTextLayout> values[row_count]; // wrapped, trimmed value layouts
    bool present[row_count]{};                   // the row is shown
    bool has_member = false;                     // the File row is present
    D2D1_RECT_F source_label{};
    D2D1_RECT_F url_box{};
    D2D1_RECT_F copy_button{};
};
// Layout for the current track strings and window size (cached until either changes).
const TrackInfoLayout&
track_info_layout(IDWriteFactory* wf, const OverlayUiState& ui, float window_w, float window_h);
// -2 outside the card, -1 inside, 0 close button, 1 copy button, 2 URL box.
int hit_test_track_info_modal(const TrackInfoLayout& layout, float x, float y) noexcept;
std::size_t track_info_url_char_index(IDWriteFactory* wf,
                                      const D2D1_RECT_F& url_box,
                                      float scroll_px,
                                      const std::wstring& url,
                                      float x) noexcept;
float track_info_url_text_width(IDWriteFactory* wf, const std::wstring& url) noexcept;

D2D1_RECT_F network_consent_modal_rect(float window_w, float window_h) noexcept;
int hit_test_network_consent_modal(float window_w, float window_h, float x, float y) noexcept;

// Open Playlist card: centred 440 x 190 card; button `index` 1 Load Playlist, 2 Open as Text,
// 3 Cancel. The hit test returns -2 outside the card, 0 for the close button, 1..3 for a
// button and -1 elsewhere on the card.
D2D1_RECT_F playlist_drop_modal_rect(float window_w, float window_h) noexcept;
D2D1_RECT_F playlist_drop_button_rect(const D2D1_RECT_F& card, int index) noexcept;
int hit_test_playlist_drop_modal(float window_w, float window_h, float x, float y) noexcept;

// Track information shown at the left of the status bar.
std::wstring status_left_info(const OverlayUiState& ui);
// "mm:ss / mm:ss" for the playback bar: elapsed (the drag position while the bar is dragged) and
// the current item's length, "--:--" when unknown.
std::wstring playback_bar_time(const OverlayUiState& ui);

D2D1_RECT_F status_volume_slider_rect(float window_w, float window_h, float status_reveal) noexcept;
bool hit_test_status_volume_slider(
    float window_w, float window_h, float status_reveal, float x, float y) noexcept;
int map_status_volume_slider(float window_w, float x) noexcept;

bool hit_test_menu_pin_button(float window_w, float menu_reveal, float x, float y) noexcept;
bool hit_test_menu_playlist_button(float window_w, float menu_reveal, float x, float y) noexcept;
int hit_test_status_audio_button(
    float window_w, float window_h, const OverlayUiState& ui, float x, float y) noexcept;
// Subtune selector arrows: 0 previous, 1 next, -1 none (hidden for single-item entries).
int hit_test_status_subtune_button(
    float window_w, float window_h, const OverlayUiState& ui, float x, float y) noexcept;
bool hit_test_status_pin_button(
    float window_w, float window_h, float status_reveal, float x, float y) noexcept;

D2D1_RECT_F playlist_panel_rect(float window_w, float top_offset, float bottom_limit) noexcept;
D2D1_RECT_F playlist_seek_bar_rect(float window_w, float top_offset, float bottom_limit) noexcept;
bool hit_test_playlist_seek_bar(
    float window_w, float top_offset, float bottom_limit, float x, float y) noexcept;
float map_playlist_seek_ratio(float window_w,
                              float top_offset,
                              float bottom_limit,
                              float x) noexcept;
float max_playlist_scroll(std::size_t item_count, float top_offset, float bottom_limit) noexcept;
int hit_test_playlist_row(float window_w,
                          float top_offset,
                          float bottom_limit,
                          float scroll_px,
                          std::size_t item_count,
                          float x,
                          float y) noexcept;
// Row index whose red X (unplayable) marker contains the point, or -1.
int hit_test_playlist_block_marker(float window_w,
                                   float top_offset,
                                   float bottom_limit,
                                   float scroll_px,
                                   const std::vector<PlaylistEntryInfo>& items,
                                   float x,
                                   float y) noexcept;
bool hit_test_playlist_info_button(float window_w,
                                   float top_offset,
                                   float bottom_limit,
                                   float scroll_px,
                                   std::size_t active_index,
                                   const std::vector<PlaylistEntryInfo>& items,
                                   float x,
                                   float y) noexcept;
// Moves the playlist scrollbar's width / opacity toward its hover or drag state at the document
// scrollbar's speed; true while it still changes.
bool step_playlist_scrollbar(OverlayUiState& ui, float dt) noexcept;
bool hit_test_playlist_scrollbar(
    float window_w, float top_offset, float bottom_limit, float x, float y) noexcept;

// True when the title or the artist of playlist row `row` does not fit its space (it is drawn
// with an ellipsis and gets the full-text tooltip).
bool playlist_row_truncated(IDWriteFactory* write_factory,
                            const OverlayUiState& ui,
                            std::size_t row,
                            float window_w,
                            float top_offset,
                            float bottom_limit);
// True while a modal window is open (no tooltip then).
bool any_modal_open(const OverlayUiState& ui) noexcept;

void draw_overlay_bars_and_modals(ID2D1RenderTarget* target,
                                  IDWriteFactory* write_factory,
                                  const ThemeColors& theme,
                                  const Settings& settings,
                                  const OverlayUiState& ui,
                                  const std::wstring& search_query,
                                  std::size_t match_index,
                                  std::size_t match_total,
                                  float window_w,
                                  float window_h);

} // namespace pmnfo
