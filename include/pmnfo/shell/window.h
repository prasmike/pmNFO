#pragma once

#include "pmnfo/frame_log.h"
#include "pmnfo/scroll.h"
#include "pmnfo/settings.h"
#include "pmnfo/shell/audio_engine.h"
#include "pmnfo/shell/com_ptr.h"
#include "pmnfo/shell/document_view.h"
#include "pmnfo/shell/frame_pacer.h"
#include "pmnfo/shell/overlay_ui.h"
#include "pmnfo/shell/scrollbar.h"
#include "pmnfo/shell/song_length_store.h"
#include "pmnfo/shell/titlebar.h"
#include "pmnfo/shell/tray_dropzone.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <memory>
#include <string>

namespace pmnfo {

class WindowShell {
  public:
    WindowShell();
    ~WindowShell();

    WindowShell(const WindowShell&) = delete;
    WindowShell& operator=(const WindowShell&) = delete;

    bool create(HINSTANCE instance, int show_cmd, const wchar_t* initial_file = nullptr);
    // Runs until WM_QUIT: while the window animates, one frame per display refresh (messages,
    // frame step, render, wait for the next DWM composition); otherwise it blocks on messages.
    int run_message_loop();
    // One loop iteration, waiting at most `max_wait_ms` for a message when idle; false on
    // WM_QUIT (exit code in exit_code()).
    bool pump_once(DWORD max_wait_ms);
    // Runs loop iterations for `ms` milliseconds (tests), and until no paint happened for
    // `quiet_ms` (at most `max_ms`).
    static bool next_message(bool pacing, MSG& msg);
    void pump_for(DWORD ms);
    void pump_until_quiet(DWORD quiet_ms, DWORD max_ms);
    int exit_code() const noexcept {
        return exit_code_;
    }

    struct IdleProbeResult {
        std::uint64_t settle_paints = 0;
        std::uint64_t idle_paints = 0;
        std::uint64_t idle_timer_ticks = 0;
        bool tooltip_shown = false; // with_tooltip: the tooltip was visible while measuring
    };
    // Opens the real window with all effects off, lets it settle, then counts repaints and
    // frame-timer ticks while nothing happens (used by --test-idle).
    // With `with_water`, Playing With Water is enabled and one finger stroke is made before
    // settling: the surface must calm down and stop repainting.
    // With `with_tooltip`, the playlist is open with long titles and the pointer rests on a
    // truncated row: its tooltip appears while settling and must not keep repainting.
    // With `document`, that file is shown instead of the start screen (e.g. ANSI art).
    static bool run_idle_probe(DWORD settle_ms,
                               DWORD measure_ms,
                               IdleProbeResult& out,
                               bool with_water = false,
                               bool with_tooltip = false,
                               const wchar_t* document = nullptr,
                               AnsiShadeMode shade_mode = AnsiShadeMode::exact);
    // --test-export --scene: exports `input` with the settings and effect time of a --test-render
    // scene (e.g. fx-matrix) as a still PNG of the whole document.
    static bool export_scene_png(const wchar_t* input_path,
                                 const wchar_t* output_path,
                                 const wchar_t* scene,
                                 std::wstring& error);
    // --test-track-info-hits: lays out the Track Information window of each track-info scene and
    // checks its hit tests (close button 0, copy button 1, URL box 2, card -1, outside -2).
    static bool check_track_info_hits(std::wstring& report);
    static bool check_settings_hits(std::wstring& report);
    static bool check_tray_restart(std::wstring& report);
    static bool check_dropzone_gdi(std::wstring& report);
    // Two windows on a temporary settings file: B chooses Always Allow on the consent card, A
    // (older snapshot) changes the zoom and closes; the file must keep both.
    static bool check_settings_merge(std::wstring& report);
    // Enters tray mode with the floating drop zone, drops `path` on it with a real
    // WM_DROPFILES and reports the main window, tray state and what the drop did.
    static bool check_dropzone_drop(const wchar_t* path, std::wstring& report);
    // Drops `path` on a probe window, answers the Open Playlist card with `choice` ("load":
    // Enter, "text": a click on Open as Text, "cancel": Esc) and reports the card, playlist
    // and document state.
    static bool
    check_playlist_drop(const wchar_t* path, const wchar_t* choice, std::wstring& report);
    static bool
    check_glyph_columns(const wchar_t* document, const char* font_key, std::wstring& report);
    static bool check_autoscroll_wheel(const wchar_t* document, std::wstring& report);
    // --test-open: what dropping `path` on the window does: "music" (played), "text"
    // (displayed), "binary" (Unsupported File) or "unreadable".
    static std::wstring drop_decision(const wchar_t* path);
    static bool drop_plays_music(const wchar_t* path);
    // --test-ansi-guards: opens `ansi_path` and then `plain_path` in a window-less shell (probe
    // mode, settings.ini untouched) and reports whether the colouring-effect, palette, invert and
    // font inputs left the settings unchanged on the ANSI document and work again afterwards.
    static bool
    check_ansi_guards(const wchar_t* ansi_path, const wchar_t* plain_path, std::wstring& report);
    // --test-ansi-scroll: renders an ANSI file while scrolling decelerates (8 to 0 px per frame)
    // and then rests; reports per frame the drawn shift, the shade smoothing and the share of
    // pixels changing in place with and without smoothing, and whether the rest frame equals a
    // fresh render (exact patterns restored).
    // `dpi` emulates the display scaling (96 = 100 %); `pixel_perfect` -1 keeps the default.
    static bool check_ansi_scroll(
        const wchar_t* path, int zoom_percent, float dpi, int pixel_perfect, std::wstring& report);
    static bool render_offscreen_png(const wchar_t* output_path,
                                     const wchar_t* input_path = nullptr,
                                     const wchar_t* scene = nullptr);
    // Renders `frames` full frames of an fx test scene offscreen at 1600x900 (60 fps effect
    // time; "-water" scenes keep a pointer stroke moving) and reports the average and maximum
    // frame time per 100-frame block and the process private bytes before and after. Fails
    // when more than 10 offscreen render targets were created ("-scrolling" scenes scroll by
    // 1.37 px per frame, which must not recreate them).
    static bool run_frame_bench(const wchar_t* scene,
                                const wchar_t* input_path,
                                int frames,
                                std::wstring& report);
    static bool bench_scene_frames(ID2D1RenderTarget* rt,
                                   IDWriteFactory* dw,
                                   const wchar_t* scene,
                                   const wchar_t* input_path,
                                   int frames,
                                   std::wstring& report,
                                   bool table_row = false);
    // --test-frame-bench-gpu: the same frames in a visible window of `size` with a hardware
    // Direct2D target and no vsync. `scene` is one fx- scene or "all" (with water while
    // scrolling, fast path and "-rects" reference: Arcade Nights, Blooming Spring, Liquid Dream,
    // Summer Flames, Ocean Waves, Matrix Flow). Reports per scene the wall time per frame
    // (throughput: CPU or GPU, whichever is slower) and the CPU time recording draw calls; the
    // first 100 frames are warm-up.
    static bool run_frame_bench_gpu(const wchar_t* scene,
                                    const wchar_t* input_path,
                                    int frames,
                                    D2D1_SIZE_U size,
                                    std::wstring& report);
    // --test-atlas-check: reports the FillOpacityMask self-test and renders every fx- scene with
    // the fast path and with its "-rects" reference (still and with water, pixel-perfect and
    // smooth, with and without the soft glow) into software targets. Passes when the text alone
    // differs by at most 8 levels per channel (DirectWrite: at most 32, mean 4) and the atlas was
    // used. Each scene line is followed by its text-only variant lines (differences, bounding box
    // and the best whole-pixel offset of the reference).
    static bool run_atlas_check(const wchar_t* input_path, std::wstring& report);
    // --test-atlas-dump: renders each variant of one fx- scene (text only) with the fast path and
    // its "-rects" reference and writes <variant>-fast.png, -ref.png and -diff.png (difference
    // x4) into `out_dir`, an existing directory. The scene and directory are checked first.
    static bool run_atlas_dump(const wchar_t* scene,
                               const wchar_t* out_dir,
                               const wchar_t* input_path,
                               std::wstring& report);
    // --frame-log: records one row per painted frame of this session. With `auto_close_frames`
    // > 0 (tests) the window closes itself after that many paints and never saves settings.
    void enable_frame_log(int auto_close_frames);
    // Writes the recorded frames as CSV (with a summary) to `path`.
    bool write_frame_log(const std::wstring& path, std::wstring& error) const;
    bool open_file(const wchar_t* path);
    HWND hwnd() const noexcept {
        return hwnd_;
    }

  private:
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT handle_message(UINT msg, WPARAM wparam, LPARAM lparam);

    bool ensure_device_resources();
    void discard_device_resources();
    void on_size(int width, int height);
    void on_paint();
    void on_mouse_move(int x, int y);
    void drag_resize_window();
    void update_bar_hover(float fx, float fy);
    bool drag_playlist_controls(float fx, int y);
    void update_playlist_hover(int x, int y);
    bool drag_list_scrollbar(int y);
    bool drag_url_selection(float fx);
    bool drag_document(int x, int y);
    void hover_settings_modal(float fx, float fy);
    bool hover_open_modal(float fx, float fy);
    void update_menu_hover(float fx, float fy);
    void on_mouse_button(bool down, int x, int y, bool ctrl_down, bool shift_down);
    void mouse_press(int x, int y, bool ctrl_down, bool shift_down);
    void press_settings_modal(float fx, float fy, int y);
    bool press_settings_dropdown(float fx, float fy, int y);
    void activate_settings_row(int hit);
    void press_message_modal(float fx, float fy);
    void press_about_modal(float fx, float fy);
    void press_track_info_modal(float fx, float fy);
    void press_consent_modal(float fx, float fy);
    void press_playlist_drop_modal(float fx, float fy);
    bool handle_playlist_drop_key(WPARAM key, bool shift_down);
    void choose_playlist_drop(int choice);
    bool press_open_dropdown(float fx, float fy, int y);
    bool press_bar_button(float fx, float fy);
    bool press_top_menu(float fx, float fy);
    bool press_volume_slider(float fx, float fy);
    bool press_playlist_panel(float fx, float fy, int y);
    void press_document(int x, int y, bool ctrl_down, bool shift_down);
    bool release_mouse_drag();
    void release_titlebar_button(float fx, float fy);
    void on_right_button(bool down, int x, int y);
    void scroll_settings_rows(short delta);
    void on_mouse_wheel(short delta, bool ctrl_down, bool shift_down);
    void on_key_down(WPARAM key, bool ctrl_down, bool shift_down);
    enum class ActionOutcome { not_mine, refresh, done };
    ActionOutcome run_file_action(ShellActionId action);
    ActionOutcome run_view_action(ShellActionId action);
    ActionOutcome run_playback_action(ShellActionId action);
    ActionOutcome run_window_action(ShellActionId action);
    struct PointerZones {
        bool vscrollbar = false;
        bool hscrollbar = false;
        bool playlist_scrollbar = false;
        bool top = false;
        bool bottom = false;
    };
    float frame_dt();
    PointerZones pointer_zones();
    bool poll_audio_events();
    bool animate_bars(float dt, const PointerZones& zones);
    bool step_scrolling(float dt);
    bool set_resize_cursor(LPARAM lparam);
    bool handle_pointer_message(UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result);
    bool handle_key_message(UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result);
    void handle_escape_key();
    void handle_ctrl_key(WPARAM key);
    void handle_search_key(WPARAM key, bool shift_down);
    void handle_plain_key(WPARAM key);
    void on_char(wchar_t ch);
    // Per-frame work (input hover zones, events, effects, scrolling); marks the window dirty
    // when something changed.
    void frame_step();
    // Whether the message loop paces frames itself (busy, not in a modal loop or the tray).
    bool frame_pacing_active() const noexcept;
    // Whether WM_TIMER must step a frame: the loop is not pacing, or another (modal) message loop
    // such as a message box is dispatching instead of ours.
    bool timer_should_step() const noexcept;
    void on_drop_files(HDROP drop);
    void on_drop_path(const wchar_t* path);
    void execute_action(ShellActionId action);
    void toggle_effect_at(std::size_t index);
    static bool action_disabled_for_ansi(ShellActionId action) noexcept;
    void sync_ansi_state();
    bool update_title_marquee(float dt);
    // Playlist tooltip: follows the hovered row (starting the 0.5 s timer on a truncated row),
    // shows on the timer, and hides on a click, a wheel scroll or leaving the row.
    void update_playlist_tooltip(int row, int x, int y);
    void show_playlist_tooltip();
    void hide_playlist_tooltip();
    void rest_pointer_on_long_playlist_row();
    // Makes `path` (a music file or a ZIP with music) the local playlist and starts it.
    void play_local_music(const wchar_t* path);
    void show_unsupported_file(const wchar_t* path);
    void feed_water(int x, int y);
    DropdownGeometry open_dropdown_geometry(std::size_t entry_count) const noexcept;
    void toggle_screensaver(bool enable);
    bool screensaver_grace_elapsed() const noexcept;
    void open_file_dialog();
    void open_playlist_dialog();
    void export_png_dialog();
    void show_status_notice(const std::wstring& text);
    void on_playlist_ready();
    void step_subtune(int delta);
    void on_song_lengths_changed();
    void wake_frame_timer();
    void update_frame_timer_rate(bool redrew);
    void show_message_box(const std::wstring& title,
                          const std::wstring& heading,
                          const std::wstring& body);
    void close_message_box();
    Document start_document() const;
    void reset_to_start_document();
    void paste_online_playlist_url();
    void copy_text_to_clipboard(const std::wstring& text);
    void copy_selection_to_clipboard();
    void sync_audio_metadata();
    enum class PendingOnlineAction { none = 0, play_index, reload_online_playlist };
    enum class PlayRequestOrigin { user, automatic };
    void refresh_playlist_view();
    void apply_online_mode_change();
    void
    open_consent_modal(PendingOnlineAction action, std::size_t index, const std::wstring& label);
    void stop_no_playable_tracks();
    bool start_playlist_track(std::size_t index);
    bool request_play_index(std::size_t index, PlayRequestOrigin origin);
    bool advance_to_next_playable(std::size_t from, bool forward);
    void start_playlist_playback();
    void request_reload_online_playlist();
    void execute_pending_online_action();
    void skip_pending_online_action();
    void cycle_palette(int direction);
    void cycle_font_size();
    void cycle_scroll_speed();
    void add_recent_file(const std::wstring& path);
    void persist_settings();
    void apply_adopted_settings();
    void clamp_scroll() noexcept;
    float auto_scroll_speed_px() const noexcept;
    float content_top_offset() const noexcept;
    float content_bottom_limit() const noexcept;
    float content_view_width() const noexcept;
    float viewport_height() const noexcept;
    float track_top() const noexcept;
    float track_height() const noexcept;
    float htrack_left() const noexcept;
    float htrack_width() const noexcept;
    int hit_test_resize_edge(int x, int y) const noexcept;
    LRESULT on_hit_test(int screen_x, int screen_y);
    bool update_rounded_geometry();
    void draw_frame();

    HWND hwnd_ = nullptr;
    HINSTANCE instance_ = nullptr;
    ComPtr<ID2D1Factory> d2d_factory_;
    ComPtr<IDWriteFactory> write_factory_;
    std::wstring marquee_key_;
    std::wstring marquee_text_;
    int marquee_window_w_ = 0;
    float marquee_overflow_ = 0.0f;
    float marquee_elapsed_ = 0.0f;
    ComPtr<ID2D1HwndRenderTarget> render_target_;
    ComPtr<ID2D1RoundedRectangleGeometry> rounded_geometry_;
    ComPtr<ID2D1Layer> layer_;
    Settings settings_;
    Settings settings_baseline_; // settings as last loaded or saved (merge base for saving)
    ShellDocumentView document_view_;
    ScrollbarState scrollbar_;
    HScrollbarState hscrollbar_;
    ScrollModel scroll_model_{};
    float scroll_x_ = 0.0f;
    float scroll_vx_ = 0.0f;
    OverlayUiState overlay_ui_{};
    TrayDropzoneController tray_controller_;
    ShellAudioEngine audio_engine_;
    std::wstring window_title_ = L"pmNFO";
    std::wstring document_path_;
    SongLengthStore song_lengths_{SongLengthStore::default_appdata_path(),
                                  SongLengthStore::default_exe_side_path()};
    std::shared_ptr<const SidLengthDb> applied_song_lengths_;
    bool autoplay_after_playlist_load_ = false;
    bool probe_mode_ = false;
    bool probe_persists_ = false; // diagnostics that save to an overridden settings path
    bool frame_timer_fast_ = true;
    int idle_ticks_ = 0;
    FramePacer pacer_;
    bool in_modal_loop_ = false;
    LONGLONG last_pump_qpc_ = 0;                      // when our loop last dispatched a message
    PacingSource frame_pacing_ = PacingSource::timer; // what scheduled the frame being painted
    int exit_code_ = 0;
    double refresh_hz_for_log_ = 0.0;
    std::uint64_t paint_count_ = 0;
    std::unique_ptr<FrameLog> frame_log_;
    LARGE_INTEGER frame_log_last_{};
    ShellDocumentView::DrawStats frame_log_stats_{};
    int auto_close_frames_ = 0;
    void record_frame(const LARGE_INTEGER& begin, const LARGE_INTEGER& end);
    std::uint64_t timer_tick_count_ = 0;
    ULONGLONG status_notice_until_ms_ = 0;
    RECT pre_screensaver_rect_{};
    float auto_scroll_dir_ = 1.0f;
    int width_ = 1000;
    int height_ = 700;
    int last_mouse_x_ = -1;
    int last_mouse_y_ = -1;
    LONGLONG qpc_freq_ = 0;
    LONGLONG qpc_last_ = 0;
    ULONGLONG screensaver_entered_ms_ = 0;
    bool maximized_ = false;
    bool size_changed_ = true;
    bool selecting_text_ = false;
    bool grab_dragging_ = false;
    int grab_drag_last_x_ = 0;
    int grab_drag_last_y_ = 0;
    float grab_drag_vx_ = 0.0f;
    float grab_drag_vy_ = 0.0f;
    int resize_edge_ = 0;
    POINT resize_start_pt_{};
    RECT resize_start_rect_{};
    int hovered_button_ = -1;
    int pressed_button_ = -1;

    PendingOnlineAction pending_online_action_ = PendingOnlineAction::none;
    std::wstring pending_drop_path_; // playlist waiting for the Open Playlist choice
    std::size_t pending_online_index_ = 0;
};

} // namespace pmnfo
