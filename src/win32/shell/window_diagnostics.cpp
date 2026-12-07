#include "pmnfo/shell/window.h"

#include "pmnfo/shell/test_scenes.h"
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
#include <shlobj.h>
#include <wincodec.h>
#include <windows.h>
#include <windowsx.h>

#include <psapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace pmnfo {

bool WindowShell::run_idle_probe(DWORD settle_ms,
                                 DWORD measure_ms,
                                 IdleProbeResult& out,
                                 bool with_water,
                                 bool with_tooltip,
                                 const wchar_t* document,
                                 AnsiShadeMode shade_mode) {
    WindowShell shell;
    shell.probe_mode_ = true;
    // Static content, no effects, nothing playing: the window should go quiet.
    // Independent of settings.ini: every animated, colouring and combinable effect is off.
    Settings& s = shell.settings_;
    disable_animated_effects(s);
    s.fx_auto_scroll = s.fx_drop_shadow = s.fx_scanlines = s.fx_sparkle = s.fx_bloom = false;
    s.fx_copper_bars = s.fx_matrix_reveal = s.fx_vhs_glitch = s.fx_audio_pulse = false;
    s.pin_menu_bar = s.pin_status_bar = false;
    s.playlist_panel_open = false;
    s.fx_playing_with_water = with_water;
    s.ansi_shade_mode = shade_mode;
    shell.document_view_.set_settings(s);
    if (!shell.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, document)) {
        return false;
    }
    if (with_water) {
        shell.document_view_.water_resize(
            shell.content_view_width(), shell.content_bottom_limit() - shell.content_top_offset());
        shell.document_view_.water_push(80.0f, 120.0f, 420.0f, 160.0f);
        shell.wake_frame_timer();
    }
    if (with_tooltip) {
        shell.rest_pointer_on_long_playlist_row();
    }
    shell.pump_for(settle_ms);
    shell.pump_until_quiet(500, 10000);
    const std::uint64_t paints0 = shell.paint_count_;
    const std::uint64_t ticks0 = shell.timer_tick_count_;
    shell.pump_for(measure_ms);
    out.settle_paints = paints0;
    out.idle_paints = shell.paint_count_ - paints0;
    out.idle_timer_ticks = shell.timer_tick_count_ - ticks0;
    out.tooltip_shown = shell.overlay_ui_.tooltip_visible;
    DestroyWindow(shell.hwnd_);
    shell.pump_for(50);
    return true;
}

// Idle probe helper: opens the playlist with the long-title test entries (nothing playing) and
// moves the pointer onto the truncated row 3.
void WindowShell::rest_pointer_on_long_playlist_row() {
    std::wstring query;
    apply_test_scene(L"playlist-long", settings_, overlay_ui_, query);
    overlay_ui_.playback_playing = false;
    overlay_ui_.hovered_playlist_row = -1;
    overlay_ui_.tooltip_row = -1;
    overlay_ui_.tooltip_visible = false;
    const int x = width_ - 120;
    for (int y = 0; y < height_; ++y) {
        if (hit_test_playlist_row(static_cast<float>(width_),
                                  content_top_offset(),
                                  content_bottom_limit(),
                                  overlay_ui_.playlist_scroll_px,
                                  overlay_ui_.playlist_items.size(),
                                  static_cast<float>(x),
                                  static_cast<float>(y)) == 3) {
            on_mouse_move(x, y + 10);
            return;
        }
    }
}

std::wstring WindowShell::drop_decision(const wchar_t* path) {
    if (path == nullptr || path[0] == L'\0') {
        return L"unreadable";
    }
    if (is_playlist_file_name(path)) {
        return L"playlist";
    }
    if (drop_plays_music(path)) {
        return L"music";
    }
    Document doc;
    switch (load_document_file_checked(path, doc)) {
    case DocumentLoad::ok:
        return L"text";
    case DocumentLoad::binary:
        return L"binary";
    default:
        return L"unreadable";
    }
}

bool WindowShell::export_scene_png(const wchar_t* input_path,
                                   const wchar_t* output_path,
                                   const wchar_t* scene,
                                   std::wstring& error) {
    Settings s = make_default_settings();
    OverlayUiState ui{};
    std::wstring query;
    if (scene == nullptr || !apply_test_scene(scene, s, ui, query)) {
        error = L"Unknown scene";
        return false;
    }
    Document doc;
    if (input_path == nullptr || !load_document_file(input_path, doc)) {
        error = L"Could not read the input document.";
        return false;
    }
    const ExportEffects effects{fx_scene_time(scene, s), true};
    return export_document_png(
        doc, s, resolve_theme(s.theme == UiTheme::dark), effects, output_path, error);
}

namespace {

struct HitProbe {
    const wchar_t* what;
    float x;
    float y;
    int expected;
};

// Hit-test probes at the centres of the controls of `layout`.
std::vector<HitProbe> track_info_probes(const TrackInfoLayout& layout) {
    const D2D1_RECT_F& c = layout.card;
    const D2D1_RECT_F& u = layout.url_box;
    const D2D1_RECT_F& b = layout.copy_button;
    return {{L"close", c.right - 23.0f, c.top + 23.0f, 0},
            {L"copy", (b.left + b.right) * 0.5f, (b.top + b.bottom) * 0.5f, 1},
            {L"url", (u.left + u.right) * 0.5f, (u.top + u.bottom) * 0.5f, 2},
            {L"label", layout.labels[0].left + 4.0f, layout.labels[0].top + 4.0f, -1},
            {L"outside", c.left - 5.0f, c.top - 5.0f, -2}};
}

} // namespace

namespace {

std::wstring guard_state(const Settings& s, const ShellDocumentView& view) {
    return L"flames=" + std::to_wstring(s.fx_summer_flames ? 1 : 0) + L" invert=" +
           std::to_wstring(s.inverted ? 1 : 0) + L" palette=" +
           std::wstring(s.palette_name.begin(), s.palette_name.end()) + L" font=" +
           std::to_wstring(static_cast<int>(s.font)) + L" pixel_perfect=" +
           std::to_wstring(s.pixel_perfect ? 1 : 0) + L" drawn_font=" +
           std::to_wstring(static_cast<int>(view.settings().font)) + L" drawn_flames=" +
           std::to_wstring(view.settings().fx_summer_flames ? 1 : 0);
}

} // namespace

bool WindowShell::check_ansi_guards(const wchar_t* ansi_path,
                                    const wchar_t* plain_path,
                                    std::wstring& report) {
    WindowShell shell;
    shell.probe_mode_ = true;
    shell.settings_ = make_default_settings();
    shell.settings_.font = FontPreset::cascadia_mono;
    shell.document_view_.set_settings(shell.settings_);
    if (!shell.open_file(ansi_path) || !shell.document_view_.is_ansi()) {
        report = L"The ANSI file did not open as ANSI art";
        return false;
    }
    const std::wstring before = guard_state(shell.settings_, shell.document_view_);
    shell.on_key_down('F', false, true); // Summer Flames (a colouring effect)
    shell.on_key_down('I', false, false);
    shell.on_key_down(VK_OEM_6, false, false);
    shell.execute_action(ShellActionId::view_font_amiga);
    const std::wstring after = guard_state(shell.settings_, shell.document_view_);
    report = L"ANSI before: " + before + L"\nANSI after:  " + after + L"\n";
    bool ok = (before == after);
    if (!shell.open_file(plain_path) || shell.document_view_.is_ansi()) {
        report += L"The plain file did not open as text";
        return false;
    }
    shell.on_key_down('F', false, true);
    const std::wstring plain = guard_state(shell.settings_, shell.document_view_);
    report += L"Plain after Shift+F: " + plain;
    ok = ok && shell.settings_.fx_summer_flames &&
         shell.document_view_.settings().font == FontPreset::cascadia_mono;
    return ok;
}

bool WindowShell::check_track_info_hits(std::wstring& report) {
    ComPtr<IDWriteFactory> dw;
    if (!create_dwrite_factory(dw)) {
        report = L"DirectWrite unavailable";
        return false;
    }
    bool ok = true;
    for (const wchar_t* scene : {L"track-info",
                                 L"track-info-plain",
                                 L"track-info-album",
                                 L"track-info-long-wide",
                                 L"track-info-long-narrow",
                                 L"track-info-huge"}) {
        Settings s;
        OverlayUiState ui;
        std::wstring query;
        apply_test_scene(scene, s, ui, query);
        const std::wstring_view name = scene;
        const float w = name == L"track-info-long-narrow"
                            ? 640.0f
                            : (name == L"track-info-long-wide" ? 1200.0f : 1000.0f);
        const TrackInfoLayout& layout = track_info_layout(dw.get(), ui, w, 700.0f);
        report += std::wstring(scene) + L": card " +
                  std::to_wstring(std::lround(layout.card.right - layout.card.left)) + L"x" +
                  std::to_wstring(std::lround(layout.card.bottom - layout.card.top));
        for (const HitProbe& p : track_info_probes(layout)) {
            const int got = hit_test_track_info_modal(layout, p.x, p.y);
            ok = ok && got == p.expected;
            report +=
                std::wstring(L", ") + p.what + L"=" + std::to_wstring(got) +
                (got == p.expected ? L"" : L" (expected " + std::to_wstring(p.expected) + L")");
        }
        report += L"\n";
    }
    report += ok ? L"All hit tests match." : L"Hit test mismatch.";
    return ok;
}

// Lays out `document` (the Welcome Screen when null) with the font `font_key` and reports lines
// whose columns would shift (see ShellDocumentView::count_drifting_lines).
bool WindowShell::check_glyph_columns(const wchar_t* document,
                                      const char* font_key,
                                      std::wstring& report) {
    const std::optional<FontPreset> font = parse_font_key(font_key != nullptr ? font_key : "");
    if (!font) {
        report = L"Unknown font key";
        return false;
    }
    Document doc = create_default_document();
    if (document != nullptr && !load_document_file(document, doc)) {
        report = L"The document could not be loaded";
        return false;
    }
    ComPtr<IDWriteFactory> dw;
    if (!create_dwrite_factory(dw)) {
        report = L"DirectWrite unavailable";
        return false;
    }
    ShellDocumentView view;
    Settings s = make_default_settings();
    s.font = *font;
    view.set_settings(s);
    view.set_document(std::move(doc));
    const int drifting = view.count_drifting_lines(dw.get(), report);
    return drifting == 0;
}

// Turns Auto Scroll on in a real window showing a long document, turns the wheel ten notches,
// turns Auto Scroll off and reports how far the text still moves afterwards (must stay put).
bool WindowShell::check_autoscroll_wheel(const wchar_t* document, std::wstring& report) {
    WindowShell shell;
    shell.probe_mode_ = true;
    disable_animated_effects(shell.settings_);
    shell.settings_.playlist_panel_open = false;
    if (!shell.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, document)) {
        report = L"Window creation failed";
        return false;
    }
    shell.pump_for(200);
    shell.settings_.fx_auto_scroll = true;
    shell.wake_frame_timer();
    shell.pump_for(300);
    for (int i = 0; i < 10; ++i) {
        shell.on_mouse_wheel(-WHEEL_DELTA, false, false); // down
    }
    shell.pump_for(300);
    shell.settings_.fx_auto_scroll = false;
    const float stopped_at = shell.scroll_model_.offset_px;
    shell.pump_for(600);
    const float drift = std::fabs(shell.scroll_model_.offset_px - stopped_at);
    report = L"Auto Scroll stopped at " + std::to_wstring(std::lround(stopped_at)) +
             L" px; drift after stop " + std::to_wstring(drift) + L" px; content " +
             std::to_wstring(std::lround(shell.document_view_.content_height())) + L" px";
    const bool moved = stopped_at > 0.0f;
    DestroyWindow(shell.hwnd_);
    shell.pump_for(50);
    return moved && drift < 1.0f;
}

// Enters tray mode in a real window, sends the shell's TaskbarCreated broadcast to it and checks
// that the tray icon was added again (Explorer itself cannot be restarted in a test).
bool WindowShell::check_tray_restart(std::wstring& report) {
    WindowShell shell;
    shell.probe_mode_ = true;
    shell.settings_.floating_dropzone = false;
    shell.settings_.minimize_to_tray = true;
    if (!shell.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, nullptr)) {
        report = L"Window creation failed";
        return false;
    }
    TrayDropzoneController& tray = shell.tray_controller_;
    const UINT msg = tray.taskbar_created_message();
    SendMessageW(shell.hwnd_, msg, 0, 0); // outside tray mode: nothing to restore
    const int outside = tray.tray_icon_adds();
    tray.enter_tray_mode(shell.settings_);
    const int entered = tray.tray_icon_adds();
    SendMessageW(shell.hwnd_, msg, 0, 0);
    const int restored = tray.tray_icon_adds();
    tray.leave_tray_mode(shell.settings_);
    report = L"TaskbarCreated message " + std::to_wstring(msg) + L"; icon adds: outside tray " +
             std::to_wstring(outside) + L", after entering " + std::to_wstring(entered) +
             L", after the broadcast " + std::to_wstring(restored);
    DestroyWindow(shell.hwnd_);
    shell.pump_for(50);
    // SendMessageW re-adds the icon through handle_message, which static analysis cannot follow.
    // cppcheck-suppress knownConditionTrueFalse
    return msg != 0 && outside == 0 && entered == 1 && restored == 2;
}

// Enters tray mode with the floating drop zone and repaints it 2000 times through its hover and
// leave messages; the process's GDI object count must not grow (every repaint frees its DCs and
// DIB section).
bool WindowShell::check_dropzone_gdi(std::wstring& report) {
    WindowShell shell;
    shell.probe_mode_ = true;
    shell.settings_.floating_dropzone = true;
    shell.settings_.minimize_to_tray = true;
    if (!shell.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, nullptr)) {
        report = L"Window creation failed";
        return false;
    }
    TrayDropzoneController& tray = shell.tray_controller_;
    tray.enter_tray_mode(shell.settings_);
    const HWND zone = tray.dropzone_window();
    constexpr int repaints = 1000;
    const DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int k = 0; k < repaints && zone != nullptr; ++k) {
        SendMessageW(zone, WM_MOUSEMOVE, 0, MAKELPARAM(32, 32)); // hover repaint
        SendMessageW(zone, WM_MOUSELEAVE, 0, 0);                 // leave repaint
    }
    const DWORD after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    tray.leave_tray_mode(shell.settings_);
    report = L"Drop zone " + std::wstring(zone != nullptr ? L"shown" : L"missing") + L"; " +
             std::to_wstring(2 * repaints) + L" repaints; GDI objects before " +
             std::to_wstring(before) + L", after " + std::to_wstring(after);
    if (before == 0) {
        report += L" (GDI object count unavailable on this system)";
    }
    DestroyWindow(shell.hwnd_);
    shell.pump_for(50);
    return zone != nullptr && before > 0 && after <= before + 2U;
}

namespace {

// A real HDROP holding one path (DROPFILES header and a double-NUL-terminated wide list), as
// the shell would send it; the receiver's DragFinish frees it.
HDROP make_single_file_drop(const std::wstring& path) {
    const SIZE_T bytes = sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GHND, bytes);
    if (mem == nullptr) {
        return nullptr;
    }
    auto* df = static_cast<DROPFILES*>(GlobalLock(mem));
    if (df == nullptr) {
        GlobalFree(mem);
        return nullptr;
    }
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    auto* names =
        reinterpret_cast<wchar_t*>(reinterpret_cast<std::uint8_t*>(df) + sizeof(DROPFILES));
    std::copy(path.begin(), path.end(), names); // GHND zero-fills the two terminating NULs
    GlobalUnlock(mem);
    return static_cast<HDROP>(mem);
}

} // namespace

bool WindowShell::check_dropzone_drop(const wchar_t* path, std::wstring& report) {
    std::array<wchar_t, MAX_PATH> full = {};
    if (path == nullptr ||
        GetFullPathNameW(path, static_cast<DWORD>(full.size()), full.data(), nullptr) == 0) {
        report = L"Invalid path";
        return false;
    }
    WindowShell shell;
    shell.probe_mode_ = true;
    shell.settings_.floating_dropzone = true;
    shell.settings_.minimize_to_tray = true;
    if (!shell.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, nullptr)) {
        report = L"Window creation failed";
        return false;
    }
    TrayDropzoneController& tray = shell.tray_controller_;
    tray.enter_tray_mode(shell.settings_);
    const HWND zone = tray.dropzone_window();
    const bool hidden_before = IsWindowVisible(shell.hwnd_) == FALSE;
    const std::wstring doc_before = shell.document_path_;
    if (HDROP drop = zone != nullptr ? make_single_file_drop(full.data()) : nullptr) {
        SendMessageW(zone, WM_DROPFILES, reinterpret_cast<WPARAM>(drop), 0);
    }
    const bool visible = IsWindowVisible(shell.hwnd_) != FALSE;
    const bool zone_hidden = zone != nullptr && IsWindowVisible(zone) == FALSE;
    const bool card = shell.overlay_ui_.playlist_drop_modal_open;
    const bool opened = shell.document_path_ == full.data() && shell.document_path_ != doc_before;
    const bool playlist = is_playlist_file_name(full.data());
    report = L"Drop zone " + std::wstring(zone != nullptr ? L"shown" : L"missing") +
             L", main window hidden before the drop: " + (hidden_before ? L"yes" : L"no") +
             L"; after the drop: main window " + (visible ? L"visible" : L"hidden") +
             L", drop zone " + (zone_hidden ? L"hidden" : L"visible") + L", Open Playlist card " +
             (card ? L"shown for \"" + shell.overlay_ui_.playlist_drop_label + L"\""
                   : std::wstring(L"not shown")) +
             L", document " + (opened ? L"opened" : L"unchanged");
    DestroyWindow(shell.hwnd_);
    shell.pump_for(50);
    return zone != nullptr && hidden_before && visible && zone_hidden &&
           (playlist ? (card && !opened) : (opened && !card));
}

bool WindowShell::check_settings_merge(std::wstring& report) {
    std::array<wchar_t, MAX_PATH> tmp_dir = {};
    if (GetTempPathW(static_cast<DWORD>(tmp_dir.size()), tmp_dir.data()) == 0) {
        report = L"No temporary folder";
        return false;
    }
    const std::wstring path = std::wstring(tmp_dir.data()) + L"pmnfo-settings-merge-" +
                              std::to_wstring(GetCurrentProcessId()) + L".ini";
    if (!write_text_file(path, "[settings]\nonline_music_consent=allow_once\nzoom=100\n")) {
        report = L"Could not write the temporary settings file";
        return false;
    }
    set_settings_path_override(path);
    bool ok = false;
    {
        WindowShell a; // opened first: its snapshot still says Allow Once
        WindowShell b;
        for (WindowShell* w : {&a, &b}) {
            w->probe_mode_ = true;
            w->probe_persists_ = true;
        }
        if (a.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, nullptr) &&
            b.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, nullptr)) {
            // B: the consent card, answered with a click on Always Allow.
            b.open_consent_modal(PendingOnlineAction::none, 0, L"https://example.org/tune.xm");
            const D2D1_RECT_F card = network_consent_modal_rect(static_cast<float>(b.width_),
                                                                static_cast<float>(b.height_));
            b.mouse_press(static_cast<int>(card.left + 225.0f),
                          static_cast<int>(card.bottom - 32.0f),
                          false,
                          false);
            Settings after_b;
            const bool b_saved = load_settings(after_b, path) &&
                                 after_b.online_music_consent == OnlineMusicConsent::always_allow;
            // A: changes the zoom and closes (both save its settings).
            a.execute_action(ShellActionId::view_zoom_in);
            const int a_zoom = a.settings_.zoom_percent;
            const bool a_adopted =
                a.settings_.online_music_consent == OnlineMusicConsent::always_allow;
            DestroyWindow(a.hwnd_);
            a.pump_for(50);
            // A restart reads the file: web tracks must play without asking.
            Settings reloaded;
            const bool loaded = load_settings(reloaded, path);
            const bool plays =
                loaded && decide_remote(reloaded.online_music_consent) == RemoteDecision::play;
            report = L"After Always Allow in window B: file " +
                     std::wstring(b_saved ? L"always_allow" : L"NOT always_allow") +
                     L"; window A adopted it: " + (a_adopted ? L"yes" : L"no") +
                     L"; after A changed the zoom to " + std::to_wstring(a_zoom) +
                     L" % and closed: online_music_consent=" +
                     (loaded ? std::to_wstring(static_cast<int>(reloaded.online_music_consent))
                             : std::wstring(L"unreadable")) +
                     L" (0 always_allow), zoom " +
                     (loaded ? std::to_wstring(reloaded.zoom_percent) : std::wstring(L"?")) +
                     L" %, next start " + (plays ? L"plays without asking" : L"asks again");
            ok = b_saved && a_adopted && plays && reloaded.zoom_percent == a_zoom && a_zoom != 100;
            DestroyWindow(b.hwnd_);
            b.pump_for(50);
        } else {
            report = L"Window creation failed";
        }
    }
    set_settings_path_override(L"");
    DeleteFileW(path.c_str());
    return ok;
}

bool WindowShell::check_playlist_drop(const wchar_t* path,
                                      const wchar_t* choice,
                                      std::wstring& report) {
    const std::wstring how = choice != nullptr ? choice : L"";
    if (how != L"load" && how != L"text" && how != L"cancel" && how != L"tab-text" &&
        how != L"outside") {
        report = L"Unknown choice (load, text, cancel, tab-text or outside)";
        return false;
    }
    WindowShell shell;
    shell.probe_mode_ = true;
    shell.settings_.local_playlist_path = L"(previous playlist)";
    if (!shell.create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE, nullptr)) {
        report = L"Window creation failed";
        return false;
    }
    const std::wstring doc_before = shell.document_path_;
    const std::wstring list_before = shell.settings_.local_playlist_path;
    shell.on_drop_path(path);
    const bool card_shown = shell.overlay_ui_.playlist_drop_modal_open;
    const std::wstring label = shell.overlay_ui_.playlist_drop_label;
    const D2D1_RECT_F card = playlist_drop_modal_rect(static_cast<float>(shell.width_),
                                                      static_cast<float>(shell.height_));
    if (how == L"load") {
        shell.on_key_down(VK_RETURN, false, false);
    } else if (how == L"cancel") {
        shell.on_key_down(VK_ESCAPE, false, false);
    } else if (how == L"tab-text") {
        shell.on_key_down(VK_TAB, false, false);
        shell.on_key_down(VK_RETURN, false, false);
    } else if (how == L"outside") {
        shell.mouse_press(
            static_cast<int>(card.left) - 20, static_cast<int>(card.top) + 20, false, false);
    } else {
        const D2D1_RECT_F b = playlist_drop_button_rect(card, 2);
        shell.mouse_press(static_cast<int>((b.left + b.right) * 0.5f),
                          static_cast<int>((b.top + b.bottom) * 0.5f),
                          false,
                          false);
    }
    const bool card_after = shell.overlay_ui_.playlist_drop_modal_open;
    const bool loaded = shell.settings_.local_playlist_path == path &&
                        shell.settings_.playlist_source == PlaylistSource::local_file &&
                        shell.autoplay_after_playlist_load_;
    const bool opened = shell.document_path_ == path;
    const bool list_kept = shell.settings_.local_playlist_path == list_before;
    const bool doc_kept = shell.document_path_ == doc_before;
    report = L"Card " + std::wstring(card_shown ? L"shown" : L"not shown") + L" for \"" + label +
             L"\"; after " + how + L": card " + (card_after ? L"open" : L"closed") +
             L", playlist " + (loaded ? L"loaded" : (list_kept ? L"unchanged" : L"changed")) +
             L", document " + (opened ? L"opened" : (doc_kept ? L"unchanged" : L"changed"));
    DestroyWindow(shell.hwnd_);
    shell.pump_for(50);
    if (!card_shown || card_after) {
        return false;
    }
    if (how == L"load") {
        return loaded && doc_kept;
    }
    if (how == L"text" || how == L"tab-text") {
        return opened && list_kept;
    }
    return list_kept && doc_kept;
}

// Lays out Settings at the default (700 px) and the minimum (480 px) window height, at the top
// and fully scrolled, and checks that the centre of every visible row hits that row and that
// every row is visible at one of the scroll positions.
bool WindowShell::check_settings_hits(std::wstring& report) {
    bool ok = true;
    for (const float h : {700.0f, 480.0f}) {
        std::array<bool, settings_row_total> seen{};
        const float max_scroll = settings_layout(1000.0f, h, 0.0f).max_scroll;
        for (const float scroll : {0.0f, max_scroll}) {
            const SettingsLayout lay = settings_layout(1000.0f, h, scroll);
            int visible = 0;
            for (std::size_t id = 0; id < lay.rows.size(); ++id) {
                const D2D1_RECT_F& r = lay.rows[id];
                const float cy = (r.top + r.bottom) * 0.5f;
                if (cy < lay.viewport.top || cy > lay.viewport.bottom) {
                    continue;
                }
                const int got = hit_test_settings_modal(1000.0f, h, scroll, 520.0f, cy);
                ok = ok && got == static_cast<int>(id) + 1;
                seen[id] = true;
                ++visible;
            }
            report += L"h=" + std::to_wstring(std::lround(h)) + L" scroll=" +
                      std::to_wstring(std::lround(lay.scroll)) + L"/" +
                      std::to_wstring(std::lround(lay.max_scroll)) + L": card " +
                      std::to_wstring(std::lround(lay.card.bottom - lay.card.top)) + L" px, " +
                      std::to_wstring(visible) + L" rows hit\n";
        }
        for (bool v : seen) {
            ok = ok && v;
        }
    }
    const SettingsLayout top = settings_layout(1000.0f, 700.0f, 0.0f);
    const D2D1_RECT_F pal = settings_palette_list_rect(1000.0f, 700.0f, 0.0f);
    ok = ok && std::fabs(pal.top -
                         (top.rows[static_cast<std::size_t>(SettingsRow::palette)].bottom + 2.0f)) <
                   0.01f;
    for (const float h : {700.0f, 480.0f}) { // both lists stay inside the window
        for (const D2D1_RECT_F& list : {settings_palette_list_rect(1000.0f, h, 0.0f),
                                        settings_font_list_rect(1000.0f, h, 0.0f)}) {
            ok = ok && list.top >= titlebar_height && list.bottom <= h;
            report += L"h=" + std::to_wstring(std::lround(h)) + L" list " +
                      std::to_wstring(std::lround(list.top)) + L"-" +
                      std::to_wstring(std::lround(list.bottom)) + L"\n";
        }
    }
    report += ok ? L"All Settings hit tests match." : L"Settings hit test mismatch.";
    return ok;
}

namespace {

constexpr UINT scroll_probe_w = 800U;
constexpr UINT scroll_probe_h = 600U;

// Offscreen WIC target for frame checks; frame() renders `view` at `scroll_y` and returns the
// grey levels of the pixels.
struct ProbeTarget {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<ID2D1RenderTarget> rt;
    double last_light = 0.0; // mean relative luminance (linear) of the last frame
    float dpi = 96.0f;       // display scaling to emulate (120 = 125 %, 144 = 150 %)

    bool create() {
        return create_wic_factory(wic) && create_d2d_factory(d2d) && create_dwrite_factory(dw) &&
               create_wic_target(wic.get(),
                                 d2d.get(),
                                 scroll_probe_w,
                                 scroll_probe_h,
                                 offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_DEFAULT, dpi),
                                 bmp,
                                 rt);
    }

    std::vector<std::uint8_t> frame(ShellDocumentView& view, float scroll_y) {
        const ThemeColors theme = resolve_theme(true);
        rt->BeginDraw();
        rt->Clear(to_d2d_color(0x000000, 1.0f));
        view.render(rt.get(),
                    dw.get(),
                    theme,
                    static_cast<float>(scroll_probe_w) * 96.0f / dpi,
                    0.0f,
                    static_cast<float>(scroll_probe_h) * 96.0f / dpi,
                    0.0f,
                    scroll_y,
                    false);
        rt->EndDraw();
        std::vector<std::uint8_t> grey(static_cast<std::size_t>(scroll_probe_w) * scroll_probe_h);
        ComPtr<IWICBitmapLock> lock;
        WICRect rect{0, 0, static_cast<INT>(scroll_probe_w), static_cast<INT>(scroll_probe_h)};
        UINT size = 0;
        UINT stride = 0;
        BYTE* data = nullptr;
        if (FAILED(bmp->Lock(&rect, WICBitmapLockRead, lock.put())) ||
            FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &data))) {
            return grey;
        }
        std::array<double, 256> lin{};
        for (std::size_t v = 0; v < lin.size(); ++v) {
            const double c = static_cast<double>(v) / 255.0;
            lin[v] = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        }
        double light = 0.0;
        for (UINT y = 0; y < scroll_probe_h; ++y) {
            for (UINT x = 0; x < scroll_probe_w; ++x) {
                const BYTE* px = data + static_cast<std::size_t>(y) * stride + x * 4U;
                grey[static_cast<std::size_t>(y) * scroll_probe_w + x] =
                    static_cast<std::uint8_t>((px[0] + px[1] * 2 + px[2]) / 4);
                // Relative luminance from linear R, G, B (BGRA memory order).
                light += 0.2126 * lin[px[2]] + 0.7152 * lin[px[1]] + 0.0722 * lin[px[0]];
            }
        }
        last_light = light / (static_cast<double>(scroll_probe_w) * scroll_probe_h);
        return grey;
    }
};

// Share of pixels whose grey level differs by more than 24 between `a` shifted up by `shift`
// rows and `b`.
double
changed_share(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, int shift) {
    std::size_t changed = 0;
    std::size_t total = 0;
    for (UINT y = 0; y + static_cast<UINT>(shift) < scroll_probe_h; ++y) {
        for (UINT x = 0; x < scroll_probe_w; ++x) {
            const int va =
                a[static_cast<std::size_t>(y + static_cast<UINT>(shift)) * scroll_probe_w + x];
            const int vb = b[static_cast<std::size_t>(y) * scroll_probe_w + x];
            changed += std::abs(va - vb) > 24 ? 1U : 0U;
            ++total;
        }
    }
    return total == 0 ? 0.0 : static_cast<double>(changed) / static_cast<double>(total);
}

int drawn_shift(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    int best = 0;
    double best_share = 2.0;
    for (int d = 0; d <= 10; ++d) {
        const double sh = changed_share(a, b, d);
        if (sh < best_share) {
            best_share = sh;
            best = d;
        }
    }
    return best;
}

std::wstring percent(double v) {
    std::wostringstream out;
    out << std::fixed << std::setprecision(1) << v * 100.0 << L"%";
    return out.str();
}

} // namespace

bool WindowShell::check_ansi_scroll(
    const wchar_t* path, int zoom_percent, float dpi, int pixel_perfect, std::wstring& report) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ProbeTarget target;
    target.dpi = dpi;
    Document doc;
    if (!target.create() || !load_document_file(path, doc) || !doc.ansi) {
        report = L"Setup failed or the file is not ANSI art";
        return false;
    }
    Settings s = make_default_settings();
    s.zoom_percent = zoom_percent;
    s.ansi_shade_mode = AnsiShadeMode::smooth_while_scrolling;
    if (pixel_perfect >= 0) {
        s.pixel_perfect = pixel_perfect != 0;
    }
    ShellDocumentView moving;
    moving.set_settings(s);
    moving.set_document(doc);
    const std::vector<float> steps = {8, 6, 4, 3, 2, 1.5f, 1, 1, 0.5f, 0.5f, 0.25f, 0, 0, 0};
    float scroll = 400.0f;
    std::vector<std::uint8_t> prev = target.frame(moving, scroll);
    std::vector<std::uint8_t> prev_exact = prev;
    report = L"step  smoothing  drawn shift  in-place change (smoothed / exact)  light "
             L"(smoothed / exact)\n";
    for (const float step : steps) {
        scroll += step;
        std::vector<std::uint8_t> cur = target.frame(moving, scroll);
        const double cur_light = target.last_light;
        ShellDocumentView still; // a fresh view: no motion, exact patterns
        still.set_settings(s);
        still.set_document(doc);
        std::vector<std::uint8_t> exact = target.frame(still, scroll);
        const double exact_light = target.last_light;
        report += std::to_wstring(step).substr(0, 4) + L"  " +
                  std::to_wstring(moving.ansi_shade_opacity_drawn()).substr(0, 4) + L"  " +
                  std::to_wstring(drawn_shift(prev, cur)) + L" px  " +
                  percent(changed_share(prev, cur, 0)) + L" / " +
                  percent(changed_share(prev_exact, exact, 0)) + L"  " + percent(cur_light) +
                  L" / " + percent(exact_light) + L"\n";
        prev = std::move(cur);
        prev_exact = std::move(exact);
    }
    int settle = 0;
    double lightest = 0.0;
    double darkest = 1.0;
    while (moving.ansi_shade_opacity_drawn() > 0.0f && settle < 120) {
        target.frame(moving, scroll); // fading out at rest
        const double light = target.last_light;
        lightest = std::max(lightest, light);
        darkest = std::min(darkest, light);
        ++settle;
    }
    report += L"Light while fading out: " + percent(darkest) + L" .. " + percent(lightest) + L"\n";
    ShellDocumentView still;
    still.set_settings(s);
    still.set_document(doc);
    const bool exact_at_rest = target.frame(still, scroll) == target.frame(moving, scroll);
    report +=
        L"Rest after " + std::to_wstring(settle) + L" more frames: " +
        (exact_at_rest ? L"identical to the exact patterns" : L"DIFFERS from the exact patterns");
    return exact_at_rest;
}

namespace {

// A --test-render scene: its window size, settings, overlay state and document view.
struct OffscreenScene {
    UINT w = 1000U;
    UINT h = 700U;
    Settings s;
    OverlayUiState ui{};
    std::wstring query;
    ShellDocumentView view;
    std::wstring title;
    ScrollbarState sb{};
    float top_off = 0.0f;
    float bot_lim = 0.0f;
    float vp_h = 0.0f;
    float scroll_y = 0.0f;
};

// Window size of a scene. The scrolled Effects menu scene uses the minimum window height,
// status-min and the narrow Track Information scene the minimum window width, the wide one
// 1200 px.
D2D1_SIZE_U offscreen_scene_size(std::wstring_view scene_name) {
    const bool small_about = scene_name == L"about-small" || scene_name == L"about-small-scrolled";
    const UINT w =
        (scene_name == L"status-min" || scene_name == L"track-info-long-narrow" || small_about)
            ? 640U
            : (scene_name == L"track-info-long-wide" ? 1200U : 1000U);
    const UINT h = (scene_name == L"effects-menu-scrolled" || scene_name == L"settings-small" ||
                    scene_name == L"settings-small-palette" ||
                    scene_name == L"settings-small-scrolled" || small_about)
                       ? 480U
                       : 700U;
    return D2D1::SizeU(w, h);
}

// Settings, overlay state, document and scroll position of `scene`, plus the scripted pointer
// stroke of the water scenes. False for an unknown scene or an unreadable input file.
bool setup_offscreen_scene(OffscreenScene& sc, const wchar_t* scene, const wchar_t* input_path) {
    const std::wstring_view scene_name = scene != nullptr ? scene : L"";
    const UINT w = sc.w;
    const UINT h = sc.h;
    Settings& s = sc.s;
    s = make_default_settings();
    s.palette_name = "1-Bit Monitor Glow";
    s.pixel_perfect = true;
    s.fx_drop_shadow = true;
    s.fx_scanlines = true;
    s.pin_menu_bar = true;
    s.pin_status_bar = true;

    OverlayUiState& ui = sc.ui;
    ui.menu_reveal = 1.0f;
    ui.status_reveal = 1.0f;
    std::wstring& scene_query = sc.query;
    if (!apply_test_scene(scene, s, ui, scene_query)) {
        return false;
    }

    ShellDocumentView& view = sc.view;
    view.set_settings(s);
    apply_scene_view_hooks(view, scene_name);
    // "-palette" scenes show the state after the user picked a palette.
    view.set_effect_background(scene_name.find(L"-palette") == std::wstring_view::npos);
    if (any_animated_effect(s) || s.fx_bloom) {
        view.step_effects(fx_scene_time(scene_name, s), false, 0.0f, 0.0f);
    }
    Document doc = make_start_document(s);
    const bool has_input = (input_path != nullptr && input_path[0] != L'\0');
    if (has_input && !load_document_file(input_path, doc)) {
        return false;
    }
    view.set_document(std::move(doc));
    set_ansi_ui(ui, view.document());
    view.set_search_query(scene_query);
    const std::wstring title = extract_filename(has_input ? input_path : nullptr);

    ScrollbarState& sb = sc.sb;
    const float top_off = titlebar_height + 1.0f + menubar_height;
    const float bot_lim = static_cast<float>(h) - statusbar_height;
    const float vp_h = bot_lim - top_off;
    const float scene_scroll_y = fx_scene_scroll(scene, view.line_height());
    update_scrollbar_geometry(
        sb, view.content_height(), vp_h, scene_scroll_y, top_off + 6.0f, vp_h - 12.0f);
    if (s.fx_playing_with_water) {
        // Scripted pointer moving across the text at 960 px/s (faster than the waves),
        // one 8 px segment per 120 Hz step, so the boat-like V wake forms behind it.
        view.water_resize(static_cast<float>(w), vp_h);
        for (int k = 0; k < 50; ++k) {
            const float x0 = 60.0f + static_cast<float>(k) * 8.0f;
            view.water_push(x0, 150.0f, x0 + 8.0f, 150.0f);
            view.step_effects(1.0f / 120.0f, false, 0.0f, 0.0f);
        }
    }
    sc.title = title;
    sc.top_off = top_off;
    sc.bot_lim = bot_lim;
    sc.vp_h = vp_h;
    sc.scroll_y = scene_scroll_y;
    return true;
}

// Draws the scene: document, scrollbar, bars and dialogs, and the title bar.
bool draw_offscreen_scene(OffscreenScene& sc,
                          const ComPtr<ID2D1RenderTarget>& rt,
                          const ComPtr<ID2D1Factory>& d2d,
                          const ComPtr<IDWriteFactory>& dw) {
    const Settings& s = sc.s;
    const OverlayUiState& ui = sc.ui;
    const std::wstring& scene_query = sc.query;
    ShellDocumentView& view = sc.view;
    const std::wstring& title = sc.title;
    const ScrollbarState& sb = sc.sb;
    const UINT w = sc.w;
    const UINT h = sc.h;
    const float top_off = sc.top_off;
    const float bot_lim = sc.bot_lim;
    const float vp_h = sc.vp_h;
    const float scene_scroll_y = sc.scroll_y;
    const ThemeColors colors = resolve_theme(s.theme == UiTheme::dark);
    rt->BeginDraw();
    rt->Clear(to_d2d_color(colors.bg, 1.0f));
    view.render(rt.get(),
                dw.get(),
                colors,
                static_cast<float>(w),
                top_off,
                bot_lim,
                0.0f,
                scene_scroll_y,
                false);
    draw_scrollbar(rt.get(),
                   resolve_content_colors(s, colors).bg,
                   sb,
                   static_cast<float>(w),
                   top_off + 6.0f,
                   vp_h - 12.0f);
    draw_overlay_bars_and_modals(rt.get(),
                                 dw.get(),
                                 colors,
                                 s,
                                 ui,
                                 scene_query,
                                 view.search_matches().empty() ? 0 : 1,
                                 view.search_matches().size(),
                                 static_cast<float>(w),
                                 static_cast<float>(h));
    draw_titlebar(rt.get(), d2d.get(), dw.get(), colors, title.c_str(), false, true, -1, -1);
    return SUCCEEDED(rt->EndDraw());
}

} // namespace

bool WindowShell::render_offscreen_png(const wchar_t* output_path,
                                       const wchar_t* input_path,
                                       const wchar_t* scene) {
    if (output_path == nullptr || output_path[0] == L'\0') {
        return false;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    ComPtr<IWICImagingFactory> wic;
    if (!create_wic_factory(wic)) {
        return false;
    }

    const D2D1_SIZE_U size = offscreen_scene_size(scene != nullptr ? scene : L"");
    ComPtr<IWICBitmap> wic_bmp;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<ID2D1RenderTarget> rt;
    const bool ready =
        create_d2d_factory(d2d) && create_dwrite_factory(dw) &&
        create_wic_target(wic.get(),
                          d2d.get(),
                          size.width,
                          size.height,
                          offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_DEFAULT, 0.0f),
                          wic_bmp,
                          rt);
    bool ok = false;
    if (ready) {
        // The scene (and its view's device resources) ends before the render target is released.
        OffscreenScene sc;
        sc.w = size.width;
        sc.h = size.height;
        if (!setup_offscreen_scene(sc, scene, input_path)) {
            return false;
        }
        ok = draw_offscreen_scene(sc, rt, d2d, dw);
    }

    // Release the render target first so the bitmap is no longer bound for drawing.
    rt.reset();
    if (ok) {
        std::wstring error;
        ok = write_wic_bitmap_png(wic.get(), wic_bmp.get(), output_path, error);
    }

    overlay_resources_reset();
    return ok;
}

namespace {

std::size_t private_bytes() noexcept {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                                sizeof(pmc)) == FALSE) {
        return 0;
    }
    // PrivateUsage is not filled in everywhere (Wine); PagefileUsage is the commit charge.
    return pmc.PrivateUsage != 0 ? pmc.PrivateUsage : pmc.PagefileUsage;
}

double qpc_ms(const LARGE_INTEGER& a, const LARGE_INTEGER& b, const LARGE_INTEGER& freq) noexcept {
    return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 /
           static_cast<double>(freq.QuadPart);
}

// Pointer stroke of frame `i` for the frame benchmark: left to right across the text, then
// back, on a slowly changing row (8 px per frame, about 480 px/s at 60 fps).
void bench_water_stroke(ShellDocumentView& view, int i) {
    const int pos = i % 360;
    const float x = 40.0f + static_cast<float>(pos < 180 ? pos : 360 - pos) * 8.0f;
    const float dir = pos < 180 ? 8.0f : -8.0f;
    const float y = 120.0f + static_cast<float>((i / 360) % 5) * 120.0f;
    view.water_push(x, y, x + dir, y);
}

// Scroll offset of frame `i`: "-scrolling" scenes start at a dense part of the document and
// scroll down by 1.37 px per frame (smooth scrolling); other scenes stay at the top.
float bench_scroll(const ShellDocumentView& view, std::wstring_view scene, int i) {
    if (scene.find(L"-scrolling") == std::wstring_view::npos) {
        return 0.0f;
    }
    return view.line_height() * 20.0f + static_cast<float>(i % 300) * 1.37f;
}

struct BenchBlock {
    double sum_ms = 0.0;
    double max_ms = 0.0;
    double record_ms = 0.0; // CPU time recording draw calls (up to EndDraw)
    int count = 0;
    std::size_t mem_end = 0; // private bytes after the block's last frame
};

std::wstring format_bench_report(const std::vector<BenchBlock>& blocks,
                                 std::size_t mem_before,
                                 std::size_t mem_after) {
    std::wstring out;
    for (std::size_t b = 0; b < blocks.size(); ++b) {
        const BenchBlock& k = blocks[b];
        const double avg = k.count > 0 ? k.sum_ms / static_cast<double>(k.count) : 0.0;
        const double rec = k.count > 0 ? k.record_ms / static_cast<double>(k.count) : 0.0;
        out += L"  frames " + std::to_wstring(b * 100) + L"-" + std::to_wstring(b * 100 + 99) +
               L": avg " + std::to_wstring(avg) + L" ms, max " + std::to_wstring(k.max_ms) +
               L" ms, record " + std::to_wstring(rec) + L" ms, private " +
               std::to_wstring(k.mem_end / 1024) + L" KiB\n";
    }
    out += L"  private bytes: " + std::to_wstring(mem_before / 1024) + L" KiB before, " +
           std::to_wstring(mem_after / 1024) + L" KiB after\n";
    return out;
}

std::wstring fixed_ms(double ms) {
    std::wstring text = std::to_wstring(std::lround(ms * 100.0));
    while (text.size() < 3) {
        text.insert(0, 1, L'0');
    }
    text.insert(text.size() - 2, 1, L'.');
    return text;
}

// One row of the GPU benchmark table; the first 100-frame block is warm-up and left out when
// there is more than one block.
std::wstring
format_bench_row(std::wstring_view scene, const std::vector<BenchBlock>& blocks, long creations) {
    BenchBlock total;
    for (std::size_t b = blocks.size() > 1 ? 1 : 0; b < blocks.size(); ++b) {
        total.sum_ms += blocks[b].sum_ms;
        total.record_ms += blocks[b].record_ms;
        total.max_ms = std::max(total.max_ms, blocks[b].max_ms);
        total.count += blocks[b].count;
    }
    const double n = std::max(1, total.count);
    std::wstring name(scene);
    name.resize(std::max<std::size_t>(name.size() + 1, 40), L' ');
    return L"  " + name + fixed_ms(total.sum_ms / n) + L" ms avg, " + fixed_ms(total.max_ms) +
           L" ms max, " + fixed_ms(total.record_ms / n) + L" ms CPU record, " +
           std::to_wstring(creations) + L" targets\n";
}

// Frame times after the warm-up: 95th / 99th percentile and the frames over one and two 60 Hz
// frame budgets (averages hide the spikes that drop frames).
std::wstring format_spikes(std::vector<double> times) {
    if (times.empty()) {
        return L"no frames";
    }
    std::sort(times.begin(), times.end());
    const auto pct = [&times](double p) {
        const auto i = static_cast<std::size_t>(p * static_cast<double>(times.size() - 1) + 0.5);
        return times[std::min(i, times.size() - 1)];
    };
    const auto over = [&times](double limit) {
        return std::count_if(times.begin(), times.end(), [limit](double t) { return t > limit; });
    };
    return L"p95 " + fixed_ms(pct(0.95)) + L" ms, p99 " + fixed_ms(pct(0.99)) +
           L" ms, frames >16.7 ms: " + std::to_wstring(over(1000.0 / 60.0)) + L", >33.3 ms: " +
           std::to_wstring(over(2000.0 / 60.0));
}

// Average draw statistics per frame between two snapshots.
std::wstring format_draw_stats(const ShellDocumentView::DrawStats& a,
                               const ShellDocumentView::DrawStats& b,
                               int frames) {
    const auto per = [frames](long before, long after) {
        return std::to_wstring((after - before) / std::max(1, frames));
    };
    return L"per frame: atlas " + per(a.atlas_draws, b.atlas_draws) + L", phase " +
           per(a.phase_draws, b.phase_draws) + L", rect glyphs " +
           per(a.rect_glyphs, b.rect_glyphs) + L", rects " + per(a.rect_calls, b.rect_calls) +
           L", new masks " + per(a.masks_created, b.masks_created) + L", layer fills " +
           per(a.layer_fills, b.layer_fills) + L", layer builds " +
           std::to_wstring(b.layer_builds - a.layer_builds) + L" in " + std::to_wstring(frames) +
           L" frames";
}

void pump_bench_messages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

struct BenchRun {
    std::vector<BenchBlock> blocks;
    std::vector<double> times; // frame times after the warm-up (first 100 frames)
    ShellDocumentView::DrawStats stats_before;
    ShellDocumentView::DrawStats stats_after;
    std::size_t mem_before = 0;
};

// Adds one frame's wall and recording time to its 100-frame block and, after the warm-up, to
// the spike statistics.
void add_bench_frame(BenchRun& run, int i, int frames, double ms, double record_ms) {
    BenchBlock& b = run.blocks[static_cast<std::size_t>(i / 100)];
    b.sum_ms += ms;
    b.record_ms += record_ms;
    b.max_ms = std::max(b.max_ms, ms);
    ++b.count;
    if (i % 100 == 99 || i + 1 == frames) {
        b.mem_end = private_bytes();
    }
    if (frames <= 100 || i >= 100) {
        run.times.push_back(ms);
    }
}

// Renders `frames` frames of a prepared view (water stroke and scroll as in the scene name) and
// collects frame times, CPU recording times, memory and draw statistics.
bool run_bench_frames(ID2D1RenderTarget* rt,
                      IDWriteFactory* dw,
                      ShellDocumentView& view,
                      std::wstring_view scene,
                      bool water,
                      int frames,
                      BenchRun& run) {
    const D2D1_SIZE_F size = rt->GetSize();
    view.water_resize(size.width, size.height);
    const ThemeColors colors = resolve_theme(true);
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    run.blocks.assign(static_cast<std::size_t>((frames + 99) / 100), BenchBlock{});
    run.mem_before = private_bytes();
    run.stats_before = view.draw_stats();
    for (int i = 0; i < frames; ++i) {
        LARGE_INTEGER t0{};
        LARGE_INTEGER t_rec{};
        LARGE_INTEGER t1{};
        pump_bench_messages();
        QueryPerformanceCounter(&t0);
        if (water) {
            bench_water_stroke(view, i);
        }
        view.step_effects(1.0f / 60.0f, false, 0.0f, 0.0f);
        rt->BeginDraw();
        rt->Clear(to_d2d_color(colors.bg, 1.0f));
        view.render(rt,
                    dw,
                    colors,
                    size.width,
                    0.0f,
                    size.height,
                    0.0f,
                    bench_scroll(view, scene, i),
                    false);
        QueryPerformanceCounter(&t_rec);
        const bool ok = SUCCEEDED(rt->EndDraw());
        QueryPerformanceCounter(&t1);
        if (!ok) {
            return false;
        }
        add_bench_frame(run, i, frames, qpc_ms(t0, t1, freq), qpc_ms(t0, t_rec, freq));
    }
    run.stats_after = view.draw_stats();
    return true;
}

} // namespace

bool WindowShell::run_frame_bench(const wchar_t* scene,
                                  const wchar_t* input_path,
                                  int frames,
                                  std::wstring& report) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    constexpr UINT w = 1600U;
    constexpr UINT h = 900U;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<ID2D1RenderTarget> rt;
    if (!create_wic_factory(wic) || !create_d2d_factory(d2d) || !create_dwrite_factory(dw) ||
        !create_wic_target(wic.get(),
                           d2d.get(),
                           w,
                           h,
                           offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_DEFAULT, 0.0f),
                           bmp,
                           rt)) {
        report = L"Frame bench: Direct2D/WIC setup failed";
        return false;
    }
    return bench_scene_frames(rt.get(), dw.get(), scene, input_path, frames, report);
}

namespace {

// Visible popup window for the GPU benchmark: a hidden or occluded window may let DXGI skip
// presenting, which would hide the GPU cost.
struct BenchWindow {
    HWND hwnd = nullptr;
    ~BenchWindow() {
        if (hwnd != nullptr) {
            DestroyWindow(hwnd);
        }
    }
};

bool create_bench_window(BenchWindow& win, UINT w, UINT h) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.lpszClassName = L"pmNFOFrameBench";
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    win.hwnd = CreateWindowExW(WS_EX_TOPMOST,
                               wc.lpszClassName,
                               L"pmNFO frame bench",
                               WS_POPUP | WS_VISIBLE,
                               40,
                               40,
                               static_cast<int>(w),
                               static_cast<int>(h),
                               nullptr,
                               nullptr,
                               wc.hInstance,
                               nullptr);
    if (win.hwnd == nullptr) {
        return false;
    }
    UpdateWindow(win.hwnd);
    return true;
}

// Hardware window target at 96 DPI that presents immediately (no vsync).
bool create_gpu_bench_target(BenchWindow& win,
                             D2D1_SIZE_U size,
                             ComPtr<ID2D1Factory>& d2d,
                             ComPtr<IDWriteFactory>& dw,
                             ComPtr<ID2D1HwndRenderTarget>& rt) {
    const UINT w = size.width;
    const UINT h = size.height;
    const D2D1_RENDER_TARGET_PROPERTIES props =
        offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_HARDWARE, 96.0f);
    return create_bench_window(win, w, h) && create_d2d_factory(d2d) && create_dwrite_factory(dw) &&
           SUCCEEDED(d2d->CreateHwndRenderTarget(
               props,
               D2D1::HwndRenderTargetProperties(
                   win.hwnd, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_IMMEDIATELY),
               rt.put())) &&
           rt;
}

} // namespace

bool WindowShell::run_frame_bench_gpu(const wchar_t* scene,
                                      const wchar_t* input_path,
                                      int frames,
                                      D2D1_SIZE_U size,
                                      std::wstring& report) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    BenchWindow win;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<ID2D1HwndRenderTarget> rt;
    if (!create_gpu_bench_target(win, size, d2d, dw, rt)) {
        report = L"GPU frame bench: hardware window target could not be created";
        return false;
    }
    static constexpr std::array<const wchar_t*, 21> ab_set = {
        L"fx-arcade-water-scrolling",
        L"fx-arcade-rects-water-scrolling",
        L"fx-blooming-water-scrolling",
        L"fx-blooming-rects-water-scrolling",
        L"fx-liquid-water-scrolling",
        L"fx-liquid-rects-water-scrolling",
        L"fx-flames-water-scrolling",
        L"fx-flames-rects-water-scrolling",
        L"fx-ocean-water-scrolling",
        L"fx-ocean-rects-water-scrolling",
        L"fx-matrix-water-scrolling",
        L"fx-matrix-rects-water-scrolling",
        L"fx-arcade-modern-water-scrolling",
        L"fx-arcade-modern-glyphs-water-scrolling",
        L"fx-arcade-modern-rects-water-scrolling",
        L"fx-blooming-modern-water-scrolling",
        L"fx-blooming-modern-glyphs-water-scrolling",
        L"fx-blooming-modern-rects-water-scrolling",
        L"fx-ocean-modern-water-scrolling",
        L"fx-ocean-modern-glyphs-water-scrolling",
        L"fx-ocean-modern-rects-water-scrolling"};
    const bool all = scene == nullptr || std::wcscmp(scene, L"all") == 0;
    report = L"GPU frame bench (" + std::to_wstring(size.width) + L"x" +
             std::to_wstring(size.height) + L" window, hardware target, no vsync, " +
             std::to_wstring(frames) + L" frames per scene):\n";
    bool ok = true;
    for (const wchar_t* name : ab_set) {
        if (!all && std::wcscmp(scene, name) != 0) {
            continue;
        }
        std::wstring row;
        ok = bench_scene_frames(rt.get(), dw.get(), name, input_path, frames, row, true) && ok;
        report += row.empty() ? std::wstring(L"  ") + name + L": failed\n" : row;
    }
    if (!all && report.find(scene) == std::wstring::npos) {
        std::wstring row;
        ok = bench_scene_frames(rt.get(), dw.get(), scene, input_path, frames, row, true);
        report += row.empty() ? L"  unknown scene\n" : row;
    }
    return ok;
}

bool WindowShell::bench_scene_frames(ID2D1RenderTarget* rt,
                                     IDWriteFactory* dw,
                                     const wchar_t* scene,
                                     const wchar_t* input_path,
                                     int frames,
                                     std::wstring& report,
                                     bool table_row) {
    Settings s = make_default_settings();
    OverlayUiState ui{};
    std::wstring query;
    Document doc;
    if (scene == nullptr || !apply_test_scene(scene, s, ui, query)) {
        report = L"Frame bench: unknown scene";
        return false;
    }
    doc = make_start_document(s);
    if (input_path != nullptr && input_path[0] != L'\0' && !load_document_file(input_path, doc)) {
        report = L"Frame bench: cannot load the document";
        return false;
    }
    ShellDocumentView view;
    view.set_settings(s);
    apply_scene_view_hooks(view, scene);
    view.set_effect_background(true);
    view.set_document(std::move(doc));
    BenchRun run;
    if (!run_bench_frames(rt, dw, view, scene, s.fx_playing_with_water, frames, run)) {
        report = L"Frame bench: EndDraw failed";
        return false;
    }
    const long targets = view.offscreen_target_creations();
    const std::wstring details = L"    " + format_spikes(run.times) + L"\n    " +
                                 format_draw_stats(run.stats_before, run.stats_after, frames) +
                                 L"\n";
    if (table_row) {
        report = format_bench_row(scene, run.blocks, targets) + details;
    } else {
        const D2D1_SIZE_F size = rt->GetSize();
        report = std::wstring(L"Frame bench ") + scene + L" (" +
                 std::to_wstring(std::lround(size.width)) + L"x" +
                 std::to_wstring(std::lround(size.height)) + L", " + std::to_wstring(frames) +
                 L" frames):\n" + format_bench_report(run.blocks, run.mem_before, private_bytes()) +
                 details + L"  offscreen targets created: " + std::to_wstring(targets) + L"\n";
    }
    // Offscreen targets are made once per window size; scrolling must not recreate them.
    return targets <= 10;
}

namespace {

struct CheckFactories {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
};

struct CheckFrame {
    std::vector<std::uint32_t> pixels;
    std::string calibration; // DirectWrite atlas phase choice (empty: atlas not used)
    long atlas_draws = 0;
    long phase_draws = 0;
};

// Text tolerance against the "-rects" reference: bitmap-font text within 8 levels; DirectWrite
// text per variant: pixel-perfect within 32 levels with a mean of at most 4 over the differing
// pixels, smooth (sub-pixel glyph edges, coloured text blending) within 64 and 20.
constexpr int bitmap_text_max = 8;
constexpr int dwrite_pp_max = 32;
constexpr double dwrite_pp_mean = 4.0;
constexpr int dwrite_smooth_max = 64;
constexpr double dwrite_smooth_mean = 20.0;

// An fx- scene checked against its "-rects" reference (see the tolerances above).
struct CheckScene {
    std::wstring name;
    bool dwrite = false;
};

// Text-only differences of one variant (still or water, pixel-perfect or smooth).
struct VariantStats {
    std::wstring label;
    bool pixel_perfect = false;
    std::string calibration;
    PixelDiff diff;
    OffsetMatch offset;
};

// Differences of one scene over all its variants, split into text-only and with-glow renders.
struct CheckStats {
    std::vector<VariantStats> variants;
    long text_px = 0;
    int text_max = 0;
    long long text_sum = 0; // largest channel difference summed over differing text pixels
    long glow_px = 0;
    int glow_max = 0;
    long atlas_draws = 0;
    long phase_draws = 0;
};

constexpr UINT check_w = 1000U;
constexpr UINT check_h = 700U;

// Same scene set-up as --test-render (fixed effect time, scripted water stroke), without the
// window chrome.
void setup_check_view(ShellDocumentView& view,
                      const Settings& s,
                      const wchar_t* scene,
                      Document doc) {
    view.set_settings(s);
    view.set_effect_background(true);
    view.step_effects(fx_scene_time(scene, s), false, 0.0f, 0.0f);
    view.set_document(std::move(doc));
    if (s.fx_playing_with_water) {
        view.water_resize(static_cast<float>(check_w), static_cast<float>(check_h));
        for (int k = 0; k < 50; ++k) {
            const float x0 = 60.0f + static_cast<float>(k) * 8.0f;
            view.water_push(x0, 150.0f, x0 + 8.0f, 150.0f);
            view.step_effects(1.0f / 120.0f, false, 0.0f, 0.0f);
        }
    }
}

bool read_wic_pixels(IWICBitmap* bmp, std::vector<std::uint32_t>& out) {
    const WICRect rect = {0, 0, static_cast<INT>(check_w), static_cast<INT>(check_h)};
    ComPtr<IWICBitmapLock> lock;
    UINT stride = 0;
    UINT size = 0;
    BYTE* data = nullptr;
    if (FAILED(bmp->Lock(&rect, WICBitmapLockRead, lock.put())) || !lock ||
        FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &data)) ||
        data == nullptr || stride < check_w * 4U || size < stride * check_h) {
        return false;
    }
    out.assign(static_cast<std::size_t>(check_w) * check_h, 0U);
    for (UINT y = 0; y < check_h; ++y) {
        std::memcpy(&out[static_cast<std::size_t>(y) * check_w], data + y * stride, check_w * 4U);
    }
    return true;
}

bool render_check_frame(const CheckFactories& f,
                        const wchar_t* scene,
                        const Document& doc,
                        bool pixel_perfect,
                        bool glow,
                        CheckFrame& out) {
    Settings s = make_default_settings();
    OverlayUiState ui{};
    std::wstring query;
    if (!apply_test_scene(scene, s, ui, query)) {
        return false;
    }
    s.pixel_perfect = pixel_perfect;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1RenderTarget> rt;
    if (!create_wic_target(f.wic.get(),
                           f.d2d.get(),
                           check_w,
                           check_h,
                           offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_DEFAULT, 0.0f),
                           bmp,
                           rt)) {
        return false;
    }
    ShellDocumentView view;
    view.set_soft_glow_enabled(glow);
    apply_scene_view_hooks(view, scene);
    setup_check_view(view, s, scene, doc);
    const ThemeColors colors = resolve_theme(true);
    rt->BeginDraw();
    rt->Clear(to_d2d_color(colors.bg, 1.0f));
    view.render(rt.get(),
                f.dw.get(),
                colors,
                static_cast<float>(check_w),
                0.0f,
                static_cast<float>(check_h),
                0.0f,
                0.0f,
                false);
    if (FAILED(rt->EndDraw())) {
        return false;
    }
    out.atlas_draws = view.atlas_glyph_draws();
    out.calibration = view.text_atlas_calibration();
    out.phase_draws = view.atlas_phase_draws();
    return read_wic_pixels(bmp.get(), out.pixels);
}

PixelImage check_image(const CheckFrame& frame) noexcept {
    return {&frame.pixels, static_cast<int>(check_w), static_cast<int>(check_h)};
}

// The variants of a scene: still and with water (fx-water scenes already have the water
// stroke), each pixel-perfect and smooth.
struct CheckVariant {
    bool water = false;
    bool pixel_perfect = false;
};

std::vector<CheckVariant> check_variants(const std::wstring& scene) {
    const bool water_scene = scene.rfind(L"fx-water", 0) == 0;
    std::vector<CheckVariant> out;
    for (const bool water : {false, true}) {
        for (const bool pixel_perfect : {true, false}) {
            if (!(water && water_scene)) {
                out.push_back({water, pixel_perfect});
            }
        }
    }
    return out;
}

std::wstring variant_label(const CheckVariant& v) {
    return std::wstring(v.water ? L"water-" : L"still-") + (v.pixel_perfect ? L"pp" : L"smooth");
}

// Renders one variant of `scene` with "-rects" (reference) and with the fast path.
bool render_check_pair(const CheckFactories& f,
                       const Document& doc,
                       const std::wstring& scene,
                       const CheckVariant& v,
                       bool glow,
                       CheckFrame& ref,
                       CheckFrame& fast) {
    const std::wstring suffix = v.water ? L"-water" : L"";
    return render_check_frame(
               f, (scene + L"-rects" + suffix).c_str(), doc, v.pixel_perfect, glow, ref) &&
           render_check_frame(f, (scene + suffix).c_str(), doc, v.pixel_perfect, glow, fast);
}

VariantStats variant_stats(const CheckVariant& v, const CheckFrame& ref, const CheckFrame& fast) {
    VariantStats st;
    st.label = variant_label(v);
    st.pixel_perfect = v.pixel_perfect;
    st.calibration = fast.calibration;
    st.diff = pixel_difference(check_image(ref), check_image(fast));
    st.offset = best_offset(check_image(fast), check_image(ref), 1);
    return st;
}

std::wstring mean_text(const PixelDiff& d) {
    const double mean =
        d.count > 0 ? static_cast<double>(d.sum) / static_cast<double>(d.count) : 0.0;
    return fixed_ms(mean);
}

// "      still-pp      text 120 px / max 64 / mean 12.50, box 10,20-300,40, best offset
// (1, 0) 30 px"
std::wstring variant_line(const VariantStats& st) {
    std::wstring label = st.label;
    label.resize(std::max<std::size_t>(label.size() + 1, 14), L' ');
    const PixelDiff& d = st.diff;
    const std::wstring box =
        d.count == 0 ? std::wstring(L"none")
                     : std::to_wstring(d.min_x) + L"," + std::to_wstring(d.min_y) + L"-" +
                           std::to_wstring(d.max_x) + L"," + std::to_wstring(d.max_y);
    return L"      " + label + L"text " + std::to_wstring(d.count) + L" px / max " +
           std::to_wstring(d.largest) + L" / mean " + mean_text(d) + L", box " + box +
           L", best offset (" + std::to_wstring(st.offset.dx) + L", " +
           std::to_wstring(st.offset.dy) + L") " + std::to_wstring(st.offset.count) + L" px\n";
}

bool create_check_factories(CheckFactories& f) {
    return create_wic_factory(f.wic) && create_d2d_factory(f.d2d) && create_dwrite_factory(f.dw);
}

// Renders one Blooming Spring / Blooming Spring Test pair and appends its report line; `ok`
// Renders one variant of `scene` with the fast path and with "-rects" and adds the difference.
bool compare_variant(const CheckFactories& f,
                     const Document& doc,
                     const std::wstring& scene,
                     const CheckVariant& v,
                     bool glow,
                     CheckStats& stats) {
    CheckFrame ref;
    CheckFrame fast;
    if (!render_check_pair(f, doc, scene, v, glow, ref, fast)) {
        return false;
    }
    const PixelDiff d = pixel_difference(check_image(ref), check_image(fast));
    (glow ? stats.glow_px : stats.text_px) += d.count;
    int& worst = glow ? stats.glow_max : stats.text_max;
    worst = std::max(worst, d.largest);
    if (!glow) {
        stats.text_sum += d.sum;
        stats.variants.push_back(variant_stats(v, ref, fast));
    }
    stats.atlas_draws += fast.atlas_draws;
    stats.phase_draws += fast.phase_draws;
    return true;
}

// An indented "calibration:" line below a variant line when the DirectWrite atlas was used.
std::wstring calibration_line(const VariantStats& st) {
    if (st.calibration.empty()) {
        return {};
    }
    return L"        calibration: " + std::wstring(st.calibration.begin(), st.calibration.end()) +
           L"\n";
}

// Whether every text variant of a DirectWrite scene is within the limit of its antialias mode.
bool dwrite_variants_ok(const CheckStats& st) {
    return std::all_of(st.variants.begin(), st.variants.end(), [](const VariantStats& v) {
        const PixelDiff& d = v.diff;
        const double mean =
            d.count > 0 ? static_cast<double>(d.sum) / static_cast<double>(d.count) : 0.0;
        return v.pixel_perfect ? (d.largest <= dwrite_pp_max && mean <= dwrite_pp_mean)
                               : (d.largest <= dwrite_smooth_max && mean <= dwrite_smooth_mean);
    });
}

// Checks every variant of one scene (still and with water, pixel-perfect and smooth, with and
// without glow) and appends one report line; `ok` turns false when the text alone differs by
// more than its tolerance (see CheckScene) or the atlas was not used.
bool check_scene(const CheckFactories& f,
                 const Document& doc,
                 const CheckScene& scene,
                 std::wstring& report,
                 bool& ok) {
    CheckStats st;
    for (const CheckVariant& v : check_variants(scene.name)) {
        for (const bool glow : {false, true}) {
            if (!compare_variant(f, doc, scene.name, v, glow, st)) {
                report += std::wstring(L"  ") + scene.name + L": render failed\n";
                ok = false;
                return false;
            }
        }
    }
    std::wstring name(scene.name);
    name.resize(std::max<std::size_t>(name.size() + 1, 22), L' ');
    const double mean =
        st.text_px > 0 ? static_cast<double>(st.text_sum) / static_cast<double>(st.text_px) : 0.0;
    report += L"  " + name + L"text " + std::to_wstring(st.text_px) + L" px / max " +
              std::to_wstring(st.text_max) + L" / mean " + fixed_ms(mean) + L", glow " +
              std::to_wstring(st.glow_px) + L" px / max " + std::to_wstring(st.glow_max) +
              L", atlas glyphs " + std::to_wstring(st.atlas_draws) + L", phase masks " +
              std::to_wstring(st.phase_draws) + L"\n";
    for (const VariantStats& v : st.variants) {
        report += variant_line(v) + calibration_line(v);
    }
    const bool text_ok = scene.dwrite ? dwrite_variants_ok(st) : st.text_max <= bitmap_text_max;
    ok = ok && text_ok && st.atlas_draws > 0;
    return true;
}

// Every effect scene in its own font, then with the "-dwrite" (IBM Plex Mono) and "-modern"
// (Consolas) DirectWrite fonts.
std::vector<CheckScene> atlas_check_scenes() {
    static constexpr std::array<std::pair<const wchar_t*, bool>, 16> base = {{
        {L"fx-gradient", true},
        {L"fx-liquid", false},
        {L"fx-flames", false},
        {L"fx-bad-dreams", false},
        {L"fx-hologram", false},
        {L"fx-matrix", false},
        {L"fx-blooming", false},
        {L"fx-rainbow", true},
        {L"fx-chrome", false},
        {L"fx-ripple", false},
        {L"fx-arcade", false},
        {L"fx-crt", false},
        {L"fx-ocean", false},
        {L"fx-water", false},
        {L"fx-bloom", false},
        {L"fx-combined", false},
    }};
    std::vector<CheckScene> scenes;
    for (const auto& [name, dwrite] : base) {
        scenes.push_back({name, dwrite});
    }
    for (const wchar_t* font : {L"-dwrite", L"-modern"}) {
        for (const auto& entry : base) {
            scenes.push_back({std::wstring(entry.first) + font, true});
        }
    }
    // Font coverage: the effect with the most passes and the one with glow layers in every
    // DirectWrite font (all presets except the bitmap fonts).
    for (int i = 0; i <= static_cast<int>(FontPreset::amiga); ++i) {
        const auto preset = static_cast<FontPreset>(i);
        if (preset == FontPreset::classic_pc || preset == FontPreset::amiga) {
            continue;
        }
        const std::string key = font_key(preset);
        const std::wstring suffix = L"-font-" + std::wstring(key.begin(), key.end());
        scenes.push_back({L"fx-arcade" + suffix, true});
        scenes.push_back({L"fx-blooming" + suffix, true});
    }
    return scenes;
}

} // namespace

bool WindowShell::run_atlas_check(const wchar_t* input_path, std::wstring& report) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CheckFactories f;
    if (!create_check_factories(f)) {
        report = L"Atlas check: Direct2D/WIC setup failed";
        return false;
    }
    Document doc = make_start_document(make_default_settings());
    if (input_path != nullptr && input_path[0] != L'\0' && !load_document_file(input_path, doc)) {
        report = L"Atlas check: cannot load the document";
        return false;
    }
    bool ok = glyph_atlas_supported();
    report = std::wstring(L"FillOpacityMask self-test: ") + (ok ? L"pass" : L"FAIL") +
             L"\nFast path vs \"-rects\" reference (1000x700; differing pixels and largest "
             L"channel difference summed over still/water, pixel-perfect/smooth):\n";
    for (const CheckScene& scene : atlas_check_scenes()) {
        if (!check_scene(f, doc, scene, report, ok)) {
            break;
        }
    }
    // Informational: how the DirectWrite atlas phase count changes the difference.
    report += L"Phase and clip sweep (informational, not part of the verdict):\n";
    bool sweep_ok = true;
    for (const wchar_t* font : {L"fx-arcade-modern", L"fx-arcade-dwrite"}) {
        for (const wchar_t* variant : {L"-ph1", L"-ph4", L"-ph8", L"-ph16", L"-clip"}) {
            const CheckScene scene{std::wstring(font) + variant, true};
            if (!check_scene(f, doc, scene, report, sweep_ok)) {
                break;
            }
        }
    }
    const std::wstring tolerance =
        L"bitmap max " + std::to_wstring(bitmap_text_max) + L"; DirectWrite pixel-perfect max " +
        std::to_wstring(dwrite_pp_max) + L", mean " + fixed_ms(dwrite_pp_mean) + L", smooth max " +
        std::to_wstring(dwrite_smooth_max) + L", mean " + fixed_ms(dwrite_smooth_mean);
    report += ok ? L"PASS: text within tolerance (" + tolerance + L"), atlas used\n"
                 : L"FAIL: text outside tolerance (" + tolerance + L") or the atlas was not used\n";
    return ok;
}

namespace {

bool write_pixels_png(IWICImagingFactory* wic,
                      std::vector<std::uint32_t>& pixels,
                      const std::wstring& path,
                      std::wstring& error) {
    const UINT stride = check_w * 4U;
    ComPtr<IWICBitmap> bmp;
    if (pixels.size() != static_cast<std::size_t>(check_w) * check_h ||
        FAILED(wic->CreateBitmapFromMemory(check_w,
                                           check_h,
                                           GUID_WICPixelFormat32bppPBGRA,
                                           stride,
                                           stride * check_h,
                                           reinterpret_cast<BYTE*>(pixels.data()),
                                           bmp.put())) ||
        !bmp) {
        error = L"cannot create the image for " + path;
        return false;
    }
    return write_wic_bitmap_png(wic, bmp.get(), path.c_str(), error);
}

// Checks the dump arguments before anything is rendered or written.
bool dump_args_valid(const wchar_t* scene, const wchar_t* out_dir, std::wstring& error) {
    if (scene == nullptr || scene[0] == L'\0' || out_dir == nullptr || out_dir[0] == L'\0') {
        error = L"Atlas dump: usage --test-atlas-dump <scene> <out_dir> [file.nfo]";
        return false;
    }
    Settings s = make_default_settings();
    OverlayUiState ui{};
    std::wstring query;
    const std::wstring ref = std::wstring(scene) + L"-rects";
    if (fx_scene_uses_rects(scene) || !apply_test_scene(scene, s, ui, query) ||
        !apply_test_scene(ref.c_str(), s, ui, query)) {
        error = std::wstring(L"Atlas dump: unknown scene ") + scene;
        return false;
    }
    const DWORD attr = GetFileAttributesW(out_dir);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0U) {
        error = std::wstring(L"Atlas dump: not a directory: ") + out_dir;
        return false;
    }
    return true;
}

// Writes the fast, reference and amplified difference images of one variant.
bool dump_variant(const CheckFactories& f,
                  const std::wstring& base,
                  CheckFrame& ref,
                  CheckFrame& fast,
                  std::wstring& error) {
    std::vector<std::uint32_t> diff = amplified_difference(check_image(fast), check_image(ref), 4);
    return write_pixels_png(f.wic.get(), fast.pixels, base + L"-fast.png", error) &&
           write_pixels_png(f.wic.get(), ref.pixels, base + L"-ref.png", error) &&
           write_pixels_png(f.wic.get(), diff, base + L"-diff.png", error);
}

} // namespace

bool WindowShell::run_atlas_dump(const wchar_t* scene,
                                 const wchar_t* out_dir,
                                 const wchar_t* input_path,
                                 std::wstring& report) {
    if (!dump_args_valid(scene, out_dir, report)) {
        return false;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    CheckFactories f;
    Document doc = make_start_document(make_default_settings());
    if (!create_check_factories(f)) {
        report = L"Atlas dump: Direct2D/WIC setup failed";
        return false;
    }
    if (input_path != nullptr && input_path[0] != L'\0' && !load_document_file(input_path, doc)) {
        report = L"Atlas dump: cannot load the document";
        return false;
    }
    report = std::wstring(L"Atlas dump of ") + scene + L" (text only, difference x4):\n";
    for (const CheckVariant& v : check_variants(scene)) {
        CheckFrame ref;
        CheckFrame fast;
        std::wstring error;
        const std::wstring base = std::wstring(out_dir) + L"\\" + variant_label(v);
        if (!render_check_pair(f, doc, scene, v, false, ref, fast)) {
            report += L"Atlas dump: render failed\n";
            return false;
        }
        const VariantStats stats = variant_stats(v, ref, fast);
        report += variant_line(stats) + calibration_line(stats);
        if (!dump_variant(f, base, ref, fast, error)) {
            report += L"Atlas dump: " + error + L"\n";
            return false;
        }
    }
    return true;
}

} // namespace pmnfo
