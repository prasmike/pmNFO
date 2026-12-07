#include "pmnfo/shell/window.h"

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
#include "pmnfo/shell/test_scenes.h"
#include "pmnfo/shell/theme.h"
#include "pmnfo/shell/window_internal.h"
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

constexpr const wchar_t* window_class_name = L"pmNFOZorinShell";
constexpr float corner_radius = 12.0f;
constexpr int resize_border = 7;
constexpr UINT_PTR frame_timer_id = 1;
constexpr UINT_PTR tooltip_timer_id = 2;
constexpr UINT tooltip_delay_ms = 500;
constexpr UINT frame_timer_ms = 16;
// Interval while nothing animates, plays or receives input; input switches back at once.
constexpr UINT idle_timer_ms = 250;
constexpr int idle_ticks_before_slowdown = 30;

bool is_input_message(UINT msg) noexcept {
    return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
           (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_NCMOUSEMOVE || msg == WM_SIZE ||
           msg == WM_DROPFILES || msg == WM_ACTIVATE;
}
constexpr float scrollbar_track_margin = 6.0f;
constexpr float bar_lerp_speed = 0.25f; // per 60 Hz frame (rate_lerp)
} // namespace

// Overlay state that follows the shown document: ANSI art disables colouring effects, palette,
// invert and fonts, and the status bar shows its size instead of the palette name.
void set_ansi_ui(OverlayUiState& ui, const Document& doc) {
    ui.ansi_document = doc.ansi;
    ui.ansi_size_text = doc.ansi ? L"ANSI " + std::to_wstring(doc.columns) + L"\u00D7" +
                                       std::to_wstring(doc.lines.size())
                                 : std::wstring();
}

Document make_start_document(const Settings& settings) {
    if (settings.show_quick_help) {
        return create_default_document();
    }
    Document empty;
    empty.lines.emplace_back();
    return empty;
}

std::wstring extract_filename(const wchar_t* path) {
    if (path == nullptr || path[0] == L'\0') {
        return L"pmNFO";
    }
    const std::wstring full(path);
    const std::size_t pos = full.find_last_of(L"\\/");
    const std::wstring name = (pos == std::wstring::npos) ? full : full.substr(pos + 1);
    return name.empty() ? L"pmNFO" : (L"pmNFO | " + name);
}

WindowShell::WindowShell() {
    if (!load_default_settings(settings_)) {
        settings_ = make_default_settings();
    }
    sanitize_settings(settings_);
    settings_baseline_ = settings_;
    width_ = settings_.window_width;
    height_ = settings_.window_height;
    overlay_ui_.menu_reveal = settings_.pin_menu_bar ? 1.0f : 0.0f;
    overlay_ui_.status_reveal = settings_.pin_status_bar ? 1.0f : 0.0f;
    audio_engine_.set_volume(settings_.volume_percent);
    overlay_ui_.volume_percent = audio_engine_.volume();
    LARGE_INTEGER freq = {};
    if (QueryPerformanceFrequency(&freq) != FALSE) {
        qpc_freq_ = freq.QuadPart;
    }
    LARGE_INTEGER now = {};
    if (QueryPerformanceCounter(&now) != FALSE) {
        qpc_last_ = now.QuadPart;
    }
    document_view_.set_settings(settings_);
    document_view_.set_document(start_document());
    sync_ansi_state();
    audio_engine_.set_remote_fetch_allowed(settings_.online_music_consent ==
                                           OnlineMusicConsent::always_allow);
    song_lengths_.start_load();
    refresh_playlist_view();
}

WindowShell::~WindowShell() {
    tray_controller_.shutdown();
    discard_device_resources();
}

bool WindowShell::create(HINSTANCE instance, int show_cmd, const wchar_t* initial_file) {
    instance_ = (instance != nullptr) ? instance : GetModuleHandleW(nullptr);

    if (initial_file != nullptr && initial_file[0] != L'\0') {
        open_file(initial_file);
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance_;
    wc.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APPICON));
    if (wc.hIcon == nullptr) {
        wc.hIcon = LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    }
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = window_class_name;

    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    const int start_x = (settings_.window_x >= 0) ? settings_.window_x : 120;
    const int start_y = (settings_.window_y >= 0) ? settings_.window_y : 80;

    HWND created = CreateWindowExW(WS_EX_ACCEPTFILES,
                                   window_class_name,
                                   window_title_.c_str(),
                                   WS_POPUP | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU,
                                   start_x,
                                   start_y,
                                   width_,
                                   height_,
                                   nullptr,
                                   nullptr,
                                   instance_,
                                   this);
    if (created == nullptr) {
        return false;
    }

    hwnd_ = created;
    tray_controller_.initialize(
        instance_,
        hwnd_,
        [this](ShellActionId act) {
            if (act == ShellActionId::none) {
                tray_controller_.leave_tray_mode(settings_);
                persist_settings();
            } else {
                execute_action(act);
            }
        },
        [this](const wchar_t* dropped_path) {
            // Back from the tray, then the same handling as a drop on the window: a playlist
            // asks how to open it, music plays, anything else opens as a document.
            tray_controller_.leave_tray_mode(settings_);
            persist_settings();
            on_drop_path(dropped_path);
        });

    DragAcceptFiles(hwnd_, TRUE);
    SetTimer(hwnd_, frame_timer_id, frame_timer_ms, nullptr);

    const int cmd = (show_cmd == SW_HIDE) ? SW_SHOWNORMAL : show_cmd;
    ShowWindow(hwnd_, cmd);
    UpdateWindow(hwnd_);
    return true;
}

int WindowShell::run_message_loop() {
    while (pump_once(INFINITE)) {
    }
    return exit_code_;
}

bool WindowShell::pump_once(DWORD max_wait_ms) {
    const bool pacing = frame_pacing_active();
    if (!pacing) {
        pacer_.idle();
        MsgWaitForMultipleObjectsEx(0, nullptr, max_wait_ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    MSG msg = {};
    while (next_message(pacing, msg)) {
        if (msg.message == WM_QUIT) {
            exit_code_ = static_cast<int>(msg.wParam);
            return false;
        }
        LARGE_INTEGER now = {};
        QueryPerformanceCounter(&now);
        last_pump_qpc_ = now.QuadPart;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (!pacing || !frame_pacing_active()) {
        return true;
    }
    if (!pacer_.ready()) {
        pacer_.wait(); // input woke a timer wait early: no frame before its due time
        return true;
    }
    frame_step();
    frame_pacing_ = pacer_.source();
    UpdateWindow(hwnd_); // paints now when the step marked the window dirty
    frame_pacing_ = PacingSource::timer;
    pacer_.frame_done();
    pacer_.wait();
    return true;
}

void WindowShell::pump_for(DWORD ms) {
    const ULONGLONG deadline = GetTickCount64() + ms;
    while (GetTickCount64() < deadline && pump_once(5)) {
    }
}

// Slow software rendering (Wine) settles animations in fewer frames per second: pumps until no
// paint happened for `quiet_ms`, at most `max_ms`.
void WindowShell::pump_until_quiet(DWORD quiet_ms, DWORD max_ms) {
    const ULONGLONG limit = GetTickCount64() + max_ms;
    std::uint64_t before = paint_count_ + 1;
    while (before != paint_count_ && GetTickCount64() < limit) {
        before = paint_count_;
        pump_for(quiet_ms);
    }
}

// Removes the next pending message. While frames are paced, WM_PAINT is left in the queue:
// redraw requests from input handlers accumulate and the frame's UpdateWindow paints them once
// per refresh instead of painting twice.
bool WindowShell::next_message(bool pacing, MSG& msg) {
    if (!pacing) {
        return PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE) != FALSE;
    }
    return PeekMessageW(&msg, nullptr, 0, WM_PAINT - 1, PM_REMOVE) != FALSE ||
           PeekMessageW(&msg, nullptr, WM_PAINT + 1, 0xFFFFFFFFU, PM_REMOVE) != FALSE;
}

bool WindowShell::frame_pacing_active() const noexcept {
    return hwnd_ != nullptr && frame_timer_fast_ && !in_modal_loop_ &&
           !tray_controller_.is_in_tray();
}

bool WindowShell::timer_should_step() const noexcept {
    if (!frame_pacing_active() || last_pump_qpc_ == 0 || qpc_freq_ <= 0) {
        return true;
    }
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    // Our loop stamps every message it dispatches, so a WM_TIMER it dispatches is always fresh;
    // a stale stamp means another message loop (a message box, a menu) is running.
    return (now.QuadPart - last_pump_qpc_) * 1000 > qpc_freq_ * 40;
}

bool WindowShell::open_file(const wchar_t* path) {
    Document doc;
    const DocumentLoad loaded = load_document_file_checked(path, doc);
    if (loaded == DocumentLoad::binary) {
        show_unsupported_file(path);
        return false;
    }
    if (loaded != DocumentLoad::ok) {
        return false;
    }
    document_view_.set_document(std::move(doc));
    sync_ansi_state();
    document_path_ = path;
    window_title_ = extract_filename(path);
    scroll_model_ = {};
    add_recent_file(path);
    if (hwnd_ != nullptr) {
        SetWindowTextW(hwnd_, window_title_.c_str());
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    return true;
}

LRESULT CALLBACK WindowShell::window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<LPCREATESTRUCTW>(lparam);
        auto* self = static_cast<WindowShell*>(cs->lpCreateParams);
        if (self != nullptr) {
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    auto* self = reinterpret_cast<WindowShell*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self != nullptr) {
        return self->handle_message(msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT WindowShell::handle_message(UINT msg, WPARAM wparam, LPARAM lparam) {
    if (is_input_message(msg)) {
        wake_frame_timer();
    }
    if (msg != 0 && msg == tray_controller_.taskbar_created_message()) {
        tray_controller_.on_taskbar_created();
        return 0;
    }
    LRESULT result = 0;
    if (handle_pointer_message(msg, wparam, lparam, result) ||
        handle_key_message(msg, wparam, lparam, result)) {
        return result;
    }
    switch (msg) {
    case WM_CREATE: {
        const MARGINS margins = {-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(hwnd_, &margins);
        return 0;
    }
    case WM_SETCURSOR:
        if (set_resize_cursor(lparam)) {
            return TRUE;
        }
        return DefWindowProcW(hwnd_, msg, wparam, lparam);
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        on_size(LOWORD(lparam), HIWORD(lparam));
        return 0;
    case WM_TIMER:
        if (wparam == frame_timer_id && timer_should_step()) {
            frame_step();
        } else if (wparam == tooltip_timer_id) {
            show_playlist_tooltip();
        }
        return 0;
    case WM_ENTERSIZEMOVE:
        in_modal_loop_ = true; // the move/size loop runs; WM_TIMER steps frames meanwhile
        return DefWindowProcW(hwnd_, msg, wparam, lparam);
    case WM_EXITSIZEMOVE:
        in_modal_loop_ = false;
        return DefWindowProcW(hwnd_, msg, wparam, lparam);
    case WM_DROPFILES:
        on_drop_files(reinterpret_cast<HDROP>(wparam));
        return 0;
    case wm_tray_icon:
        tray_controller_.handle_tray_message(lparam, settings_, overlay_ui_.playback_playing);
        return 0;
    case WM_PAINT:
        on_paint();
        return 0;
    case WM_DESTROY:
        persist_settings();
        tray_controller_.shutdown();
        KillTimer(hwnd_, frame_timer_id);
        KillTimer(hwnd_, tooltip_timer_id);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd_, msg, wparam, lparam);
    }
}

// Resize cursor over the window border (not when maximized or in Screensaver Mode).
bool WindowShell::set_resize_cursor(LPARAM lparam) {
    if (LOWORD(lparam) == HTCLIENT && !maximized_ && !overlay_ui_.screensaver_active) {
        POINT pt = {};
        if (GetCursorPos(&pt) != FALSE && ScreenToClient(hwnd_, &pt) != FALSE) {
            const int edge = hit_test_resize_edge(pt.x, pt.y);
            LPCWSTR cursor_id = nullptr;
            if (edge == (1 | 4) || edge == (2 | 8)) {
                cursor_id = reinterpret_cast<LPCWSTR>(IDC_SIZENWSE);
            } else if (edge == (2 | 4) || edge == (1 | 8)) {
                cursor_id = reinterpret_cast<LPCWSTR>(IDC_SIZENESW);
            } else if (edge == 1 || edge == 2) {
                cursor_id = reinterpret_cast<LPCWSTR>(IDC_SIZEWE);
            } else if (edge == 4 || edge == 8) {
                cursor_id = reinterpret_cast<LPCWSTR>(IDC_SIZENS);
            }
            if (cursor_id != nullptr) {
                SetCursor(LoadCursorW(nullptr, cursor_id));
                return true;
            }
        }
    }
    return false;
}

// Hit testing and mouse messages; in probe mode the real pointer is ignored.
bool WindowShell::handle_pointer_message(UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result) {
    switch (msg) {
    case WM_NCHITTEST:
        if (probe_mode_) {
            return HTCLIENT; // no hover tracking from the real pointer during diagnostics
        }
        result = on_hit_test(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        return true;
    case WM_MOUSEMOVE:
        if (probe_mode_) {
            return 0; // diagnostics drive the pointer themselves; the real one must not interfere
        }
        on_mouse_move(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        result = 0;
        return true;
    case WM_LBUTTONDOWN:
        if (probe_mode_) {
            result = 0;
            return true;
        }
        on_mouse_button(true,
                        GET_X_LPARAM(lparam),
                        GET_Y_LPARAM(lparam),
                        (wparam & MK_CONTROL) != 0,
                        (wparam & MK_SHIFT) != 0);
        result = 0;
        return true;
    case WM_LBUTTONUP:
        if (probe_mode_) {
            result = 0;
            return true;
        }
        on_mouse_button(false,
                        GET_X_LPARAM(lparam),
                        GET_Y_LPARAM(lparam),
                        (wparam & MK_CONTROL) != 0,
                        (wparam & MK_SHIFT) != 0);
        result = 0;
        return true;
    case WM_RBUTTONDOWN:
        if (probe_mode_) {
            result = 0;
            return true;
        }
        on_right_button(true, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        result = 0;
        return true;
    case WM_RBUTTONUP:
        if (probe_mode_) {
            result = 0;
            return true;
        }
        on_right_button(false, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        result = 0;
        return true;
    case WM_MOUSEWHEEL:
        if (probe_mode_) {
            result = 0;
            return true;
        }
        on_mouse_wheel(GET_WHEEL_DELTA_WPARAM(wparam),
                       (LOWORD(wparam) & MK_CONTROL) != 0,
                       (LOWORD(wparam) & MK_SHIFT) != 0);
        result = 0;
        return true;
    default:
        return false;
    }
}

// Keyboard messages: Alt / F10 toggle the menu bar, other keys and characters go to
// the key handlers.
bool WindowShell::handle_key_message(UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result) {
    switch (msg) {
    case WM_SYSKEYDOWN:
        if (wparam == VK_MENU || wparam == VK_F10) {
            overlay_ui_.menu_forced_by_alt = !overlay_ui_.menu_forced_by_alt;
            if (!overlay_ui_.menu_forced_by_alt) {
                overlay_ui_.open_top_menu = -1;
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            result = 0;
            return true;
        }
        result = DefWindowProcW(hwnd_, msg, wparam, lparam);
        return true;
    case WM_KEYDOWN:
        on_key_down(
            wparam, (GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        result = 0;
        return true;
    case WM_CHAR:
        on_char(static_cast<wchar_t>(wparam));
        result = 0;
        return true;
    default:
        return false;
    }
}

bool WindowShell::ensure_device_resources() {
    if (hwnd_ == nullptr) {
        return false;
    }
    if (!d2d_factory_.get()) {
        if (!create_d2d_factory(d2d_factory_)) {
            return false;
        }
    }
    if (!write_factory_.get()) {
        if (!create_dwrite_factory(write_factory_)) {
            return false;
        }
    }
    if (!render_target_) {
        RECT rc = {};
        GetClientRect(hwnd_, &rc);
        width_ = std::max<int>(1, rc.right - rc.left);
        height_ = std::max<int>(1, rc.bottom - rc.top);

        const D2D1_SIZE_U size = {static_cast<UINT>(width_), static_cast<UINT>(height_)};
        const D2D1_PIXEL_FORMAT pf =
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        const D2D1_RENDER_TARGET_PROPERTIES props =
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, pf);

        // No present wait: the message loop already waits for the DWM composition between
        // frames (frame pacing), so presenting must not block for a refresh a second time.
        if (FAILED(d2d_factory_->CreateHwndRenderTarget(
                props,
                D2D1::HwndRenderTargetProperties(hwnd_, size, D2D1_PRESENT_OPTIONS_IMMEDIATELY),
                render_target_.put()))) {
            return false;
        }
        size_changed_ = true;
    }
    if (!layer_.get()) {
        if (FAILED(render_target_->CreateLayer(nullptr, layer_.put()))) {
            return false;
        }
    }
    if (size_changed_) {
        if (!update_rounded_geometry()) {
            return false;
        }
        size_changed_ = false;
    }
    return true;
}

void WindowShell::discard_device_resources() {
    overlay_resources_reset();
    document_view_.discard_resources();
    release_embedded_font_collection(write_factory_.get());
    layer_.reset();
    rounded_geometry_.reset();
    render_target_.reset();
    write_factory_.reset();
    d2d_factory_.reset();
}

void WindowShell::on_size(int width, int height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    width_ = width;
    height_ = height;
    maximized_ = (IsZoomed(hwnd_) != FALSE) || overlay_ui_.screensaver_active;
    size_changed_ = true;
    clamp_scroll();

    if (render_target_) {
        const D2D1_SIZE_U size = {static_cast<UINT>(width_), static_cast<UINT>(height_)};
        if (FAILED(render_target_->Resize(size))) {
            discard_device_resources();
        }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool WindowShell::update_rounded_geometry() {
    rounded_geometry_.reset();
    const float radius = (maximized_ || overlay_ui_.screensaver_active) ? 0.0f : corner_radius;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_)),
        radius,
        radius);
    return SUCCEEDED(d2d_factory_->CreateRoundedRectangleGeometry(&rr, rounded_geometry_.put()));
}

int WindowShell::hit_test_resize_edge(int x, int y) const noexcept {
    if (maximized_ || overlay_ui_.screensaver_active) {
        return 0;
    }
    int edge = 0;
    if (x < resize_border) {
        edge |= 1;
    } else if (x >= width_ - resize_border) {
        edge |= 2;
    }
    if (y < resize_border) {
        edge |= 4;
    } else if (y >= height_ - resize_border) {
        edge |= 8;
    }
    return edge;
}

LRESULT WindowShell::on_hit_test(int screen_x, int screen_y) {
    if (overlay_ui_.screensaver_active) {
        return HTCLIENT;
    }
    POINT pt = {screen_x, screen_y};
    ScreenToClient(hwnd_, &pt);

    if (hit_test_resize_edge(pt.x, pt.y) != 0) {
        return HTCLIENT;
    }

    if (pt.y < static_cast<int>(titlebar_height)) {
        if (pt.x >= width_ - static_cast<int>(caption_client_zone_width)) {
            return HTCLIENT;
        }
        return HTCAPTION;
    }
    return HTCLIENT;
}

// Playing With Water: pointer movement over the page (hover or drag) pushes the water surface in
// proportion to the distance moved. Only the simulation is fed here; the frame timer repaints.
void WindowShell::feed_water(int x, int y) {
    if (!settings_.fx_playing_with_water || last_mouse_x_ < 0) {
        return;
    }
    const float top = content_top_offset();
    const float bottom = content_bottom_limit();
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    if (fx < 0.0f || fx >= content_view_width() || fy < top || fy >= bottom) {
        return;
    }
    const float px = static_cast<float>(last_mouse_x_);
    const float py = static_cast<float>(last_mouse_y_);
    document_view_.water_push(px, py - top, fx, fy - top);
    wake_frame_timer();
}

// Geometry of the open top-menu dropdown with `entry_count` rows at the current reveal state.
DropdownGeometry WindowShell::open_dropdown_geometry(std::size_t entry_count) const noexcept {
    const float menu_top =
        (titlebar_height + 1.0f) - (1.0f - overlay_ui_.menu_reveal) * menubar_height;
    return dropdown_geometry(overlay_ui_.open_top_menu,
                             menu_top + menubar_height,
                             entry_count,
                             static_cast<float>(height_),
                             dropdown_scroll_for(overlay_ui_));
}

void WindowShell::on_mouse_move(int x, int y) {
    if (overlay_ui_.screensaver_active) {
        if (screensaver_grace_elapsed() && last_mouse_x_ >= 0 &&
            (std::abs(x - last_mouse_x_) > 8 || std::abs(y - last_mouse_y_) > 8)) {
            toggle_screensaver(false);
        }
        last_mouse_x_ = x;
        last_mouse_y_ = y;
        return;
    }
    feed_water(x, y);
    last_mouse_x_ = x;
    last_mouse_y_ = y;

    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);

    if (resize_edge_ != 0) {
        drag_resize_window();
        return;
    }

    if (overlay_ui_.volume_slider_dragging) {
        const int new_vol = map_status_volume_slider(static_cast<float>(width_), fx);
        if (new_vol != audio_engine_.volume()) {
            audio_engine_.set_volume(new_vol);
            settings_.volume_percent = audio_engine_.volume();
            overlay_ui_.volume_percent = audio_engine_.volume();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return;
    }

    update_bar_hover(fx, fy);
    if (drag_playlist_controls(fx, y)) {
        return;
    }
    update_playlist_hover(x, y);
    if (drag_list_scrollbar(y) || drag_url_selection(fx) || drag_document(x, y)) {
        return;
    }
    if (overlay_ui_.settings_modal_open) {
        hover_settings_modal(fx, fy);
        return;
    }
    if (hover_open_modal(fx, fy)) {
        return;
    }
    update_menu_hover(fx, fy);
}

// Resizes the window while a border is dragged (minimum 760 x 480).
void WindowShell::drag_resize_window() {
    POINT cur = {};
    if (GetCursorPos(&cur) != FALSE) {
        const int dx = cur.x - resize_start_pt_.x;
        const int dy = cur.y - resize_start_pt_.y;
        RECT r = resize_start_rect_;
        constexpr int min_w = 760;
        constexpr int min_h = 480;
        if ((resize_edge_ & 1) != 0) {
            r.left = std::min<int>(r.right - min_w, r.left + dx);
        }
        if ((resize_edge_ & 2) != 0) {
            r.right = std::max<int>(r.left + min_w, r.right + dx);
        }
        if ((resize_edge_ & 4) != 0) {
            r.top = std::min<int>(r.bottom - min_h, r.top + dy);
        }
        if ((resize_edge_ & 8) != 0) {
            r.bottom = std::max<int>(r.top + min_h, r.bottom + dy);
        }
        SetWindowPos(hwnd_,
                     nullptr,
                     r.left,
                     r.top,
                     r.right - r.left,
                     r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// Hover state of the volume slider and the menu-bar and status-bar buttons.
void WindowShell::update_bar_hover(float fx, float fy) {
    const bool vol_hov = hit_test_status_volume_slider(
        static_cast<float>(width_), static_cast<float>(height_), overlay_ui_.status_reveal, fx, fy);
    if (vol_hov != overlay_ui_.volume_slider_hovered) {
        overlay_ui_.volume_slider_hovered = vol_hov;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    const bool m_pin_hov =
        hit_test_menu_pin_button(static_cast<float>(width_), overlay_ui_.menu_reveal, fx, fy);
    if (m_pin_hov != overlay_ui_.menu_pin_hovered) {
        overlay_ui_.menu_pin_hovered = m_pin_hov;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    const bool pl_btn_hov =
        hit_test_menu_playlist_button(static_cast<float>(width_), overlay_ui_.menu_reveal, fx, fy);
    if (pl_btn_hov != overlay_ui_.playlist_btn_hovered) {
        overlay_ui_.playlist_btn_hovered = pl_btn_hov;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    const int audio_hov = hit_test_status_audio_button(
        static_cast<float>(width_), static_cast<float>(height_), overlay_ui_, fx, fy);
    if (audio_hov != overlay_ui_.hovered_audio_btn) {
        overlay_ui_.hovered_audio_btn = audio_hov;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    const int subtune_hov = hit_test_status_subtune_button(
        static_cast<float>(width_), static_cast<float>(height_), overlay_ui_, fx, fy);
    if (subtune_hov != overlay_ui_.hovered_subtune_btn) {
        overlay_ui_.hovered_subtune_btn = subtune_hov;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    const bool s_pin_hov = hit_test_status_pin_button(
        static_cast<float>(width_), static_cast<float>(height_), overlay_ui_.status_reveal, fx, fy);
    if (s_pin_hov != overlay_ui_.status_pin_hovered) {
        overlay_ui_.status_pin_hovered = s_pin_hov;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// Dragging the playlist seek bar or the playlist scrollbar.
bool WindowShell::drag_playlist_controls(float fx, int y) {
    if (overlay_ui_.seek_bar_dragging) {
        overlay_ui_.seek_preview_ratio = map_playlist_seek_ratio(
            static_cast<float>(width_), content_top_offset(), content_bottom_limit(), fx);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    if (overlay_ui_.playlist_scrollbar_dragging) {
        const float max_s = max_playlist_scroll(
            overlay_ui_.playlist_items.size(), content_top_offset(), content_bottom_limit());
        const float track_h =
            std::max(1.0f, (content_bottom_limit() - content_top_offset()) - 64.0f);
        const float dy = static_cast<float>(y - overlay_ui_.playlist_drag_start_y);
        overlay_ui_.playlist_scroll_px = std::clamp(
            overlay_ui_.playlist_drag_start_scroll + (dy / track_h) * max_s, 0.0f, max_s);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return false;
}

// Hover state of the playlist panel (seek bar, info button, unplayable marker, rows) and the
// row tooltip.
void WindowShell::update_playlist_hover(int x, int y) {
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    if (settings_.playlist_panel_open && !overlay_ui_.screensaver_active) {
        const bool seek_hov = hit_test_playlist_seek_bar(
            static_cast<float>(width_), content_top_offset(), content_bottom_limit(), fx, fy);
        if (seek_hov != overlay_ui_.seek_bar_hovered) {
            overlay_ui_.seek_bar_hovered = seek_hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        const bool info_hov = hit_test_playlist_info_button(static_cast<float>(width_),
                                                            content_top_offset(),
                                                            content_bottom_limit(),
                                                            overlay_ui_.playlist_scroll_px,
                                                            overlay_ui_.active_playlist_index,
                                                            overlay_ui_.playlist_items,
                                                            fx,
                                                            fy);
        if (info_hov != overlay_ui_.playlist_info_hovered) {
            overlay_ui_.playlist_info_hovered = info_hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        const int marker_hov = hit_test_playlist_block_marker(static_cast<float>(width_),
                                                              content_top_offset(),
                                                              content_bottom_limit(),
                                                              overlay_ui_.playlist_scroll_px,
                                                              overlay_ui_.playlist_items,
                                                              fx,
                                                              fy);
        if (marker_hov != overlay_ui_.hovered_block_marker) {
            overlay_ui_.hovered_block_marker = marker_hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        const int pl_row = hit_test_playlist_row(static_cast<float>(width_),
                                                 content_top_offset(),
                                                 content_bottom_limit(),
                                                 overlay_ui_.playlist_scroll_px,
                                                 overlay_ui_.playlist_items.size(),
                                                 fx,
                                                 fy);
        if (pl_row != overlay_ui_.hovered_playlist_row) {
            overlay_ui_.hovered_playlist_row = pl_row;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        update_playlist_tooltip(pl_row, x, y);
    } else {
        update_playlist_tooltip(-1, x, y);
    }
}

// Dragging the scrollbar of an open menu list or of the Settings palette or font list.
bool WindowShell::drag_list_scrollbar(int y) {
    if (overlay_ui_.dropdown_scrollbar_dragging && overlay_ui_.open_top_menu >= 0) {
        const auto entries =
            build_top_menu_entries(overlay_ui_.open_top_menu, settings_, overlay_ui_);
        const DropdownGeometry geo = open_dropdown_geometry(entries.size());
        const float track_h =
            std::max(1.0f, (geo.track.bottom - geo.track.top) - (geo.thumb.bottom - geo.thumb.top));
        const float dy = static_cast<float>(y - overlay_ui_.dropdown_drag_start_y);
        overlay_ui_.dropdown_scroll =
            std::clamp(overlay_ui_.dropdown_drag_start_scroll + (dy / track_h) * geo.max_scroll,
                       0.0f,
                       geo.max_scroll);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    if (overlay_ui_.palette_scrollbar_dragging) {
        const D2D1_RECT_F list = settings_palette_list_rect(static_cast<float>(width_),
                                                            static_cast<float>(height_),
                                                            overlay_ui_.settings_scroll_px);
        const float track_h = std::max(1.0f, (list.bottom - list.top) - 36.0f);
        const float dy = static_cast<float>(y - overlay_ui_.palette_drag_start_y);
        overlay_ui_.palette_dropdown_scroll = std::clamp(
            overlay_ui_.palette_drag_start_scroll + (dy / track_h) * max_palette_dropdown_scroll(),
            0.0f,
            max_palette_dropdown_scroll());
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    if (overlay_ui_.font_scrollbar_dragging) {
        const D2D1_RECT_F list = settings_font_list_rect(static_cast<float>(width_),
                                                         static_cast<float>(height_),
                                                         overlay_ui_.settings_scroll_px);
        const float track_h = std::max(1.0f, (list.bottom - list.top) - 36.0f);
        const float dy = static_cast<float>(y - overlay_ui_.font_drag_start_y);
        overlay_ui_.font_dropdown_scroll = std::clamp(
            overlay_ui_.font_drag_start_scroll + (dy / track_h) * max_font_dropdown_scroll(),
            0.0f,
            max_font_dropdown_scroll());
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return false;
}

// Extending the URL selection in Track Information, auto-scrolling near the box edges.
bool WindowShell::drag_url_selection(float fx) {
    if (overlay_ui_.url_selecting) {
        const D2D1_RECT_F box = track_info_layout(write_factory_.get(),
                                                  overlay_ui_,
                                                  static_cast<float>(width_),
                                                  static_cast<float>(height_))
                                    .url_box;
        const float url_w = track_info_url_text_width(write_factory_.get(), overlay_ui_.track_url);
        const float max_url_scroll = std::max(0.0f, url_w - (box.right - box.left) + 8.0f);
        if (fx > box.right - 10.0f) {
            overlay_ui_.url_scroll_px = std::min(
                max_url_scroll, overlay_ui_.url_scroll_px + (fx - (box.right - 10.0f)) * 0.4f);
        } else if (fx < box.left + 10.0f) {
            overlay_ui_.url_scroll_px =
                std::max(0.0f, overlay_ui_.url_scroll_px - ((box.left + 10.0f) - fx) * 0.4f);
        }
        overlay_ui_.url_sel_end = track_info_url_char_index(
            write_factory_.get(), box, overlay_ui_.url_scroll_px, overlay_ui_.track_url, fx);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return false;
}

// Document drags: the scrollbars, grab-and-drag panning and text selection.
bool WindowShell::drag_document(int x, int y) {
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    if (hscrollbar_.dragging) {
        scroll_x_ = map_hscrollbar_drag(
            hscrollbar_, x, document_view_.content_width(), content_view_width(), htrack_width());
        scroll_vx_ = 0.0f;
        clamp_scroll();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    if (scrollbar_.dragging) {
        scroll_model_.offset_px = map_scrollbar_drag(
            scrollbar_, y, document_view_.content_height(), viewport_height(), track_height());
        scroll_model_.velocity_px_per_second = 0.0f;
        clamp_scroll();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    if (grab_dragging_) {
        const int dx = x - grab_drag_last_x_;
        const int dy = y - grab_drag_last_y_;
        grab_drag_last_x_ = x;
        grab_drag_last_y_ = y;
        scroll_x_ -= static_cast<float>(dx);
        scroll_model_.offset_px -= static_cast<float>(dy);
        // Smooth velocity EMA for authentic smartphone flick inertia
        grab_drag_vx_ = grab_drag_vx_ * 0.55f + (-static_cast<float>(dx) * 62.0f) * 0.45f;
        grab_drag_vy_ = grab_drag_vy_ * 0.55f + (-static_cast<float>(dy) * 62.0f) * 0.45f;
        clamp_scroll();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    if (selecting_text_) {
        SelectionRange range = document_view_.selection();
        range.end = document_view_.hit_test_position(
            fx, fy, content_top_offset(), scroll_x_, scroll_model_.offset_px);
        document_view_.set_selection(range);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return false;
}

// Hover state inside Settings: the open palette or font list and the rows.
void WindowShell::hover_settings_modal(float fx, float fy) {
    if (overlay_ui_.palette_dropdown_open) {
        const int pal_hov = hit_test_palette_dropdown(static_cast<float>(width_),
                                                      static_cast<float>(height_),
                                                      overlay_ui_.settings_scroll_px,
                                                      overlay_ui_.palette_dropdown_scroll,
                                                      fx,
                                                      fy);
        if (pal_hov != overlay_ui_.hovered_palette_item) {
            overlay_ui_.hovered_palette_item = pal_hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
    if (overlay_ui_.font_dropdown_open) {
        const int font_hov = hit_test_font_dropdown(static_cast<float>(width_),
                                                    static_cast<float>(height_),
                                                    overlay_ui_.settings_scroll_px,
                                                    overlay_ui_.font_dropdown_scroll,
                                                    fx,
                                                    fy);
        if (font_hov != overlay_ui_.hovered_font_item) {
            overlay_ui_.hovered_font_item = font_hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
    const int hov = hit_test_settings_modal(static_cast<float>(width_),
                                            static_cast<float>(height_),
                                            overlay_ui_.settings_scroll_px,
                                            fx,
                                            fy);
    if (hov != overlay_ui_.hovered_modal_control) {
        overlay_ui_.hovered_modal_control = hov;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// Hover state of the Open Playlist card, message box, About, Track Information and consent
// dialogs. False when none of them is open.
bool WindowShell::hover_open_modal(float fx, float fy) {
    if (overlay_ui_.playlist_drop_modal_open) {
        const int hov = hit_test_playlist_drop_modal(
            static_cast<float>(width_), static_cast<float>(height_), fx, fy);
        if (hov != overlay_ui_.hovered_modal_control) {
            overlay_ui_.hovered_modal_control = hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }

    if (overlay_ui_.message_modal_open) {
        const int hov =
            hit_test_message_modal(static_cast<float>(width_), static_cast<float>(height_), fx, fy);
        if (hov != overlay_ui_.hovered_modal_control) {
            overlay_ui_.hovered_modal_control = hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }

    if (overlay_ui_.about_modal_open) {
        const int hov = hit_test_about_modal(about_layout(write_factory_.get(),
                                                          static_cast<float>(width_),
                                                          static_cast<float>(height_)),
                                             fx,
                                             fy);
        if (hov != overlay_ui_.hovered_modal_control) {
            overlay_ui_.hovered_modal_control = hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }

    if (overlay_ui_.track_info_modal_open) {
        const int hov = hit_test_track_info_modal(track_info_layout(write_factory_.get(),
                                                                    overlay_ui_,
                                                                    static_cast<float>(width_),
                                                                    static_cast<float>(height_)),
                                                  fx,
                                                  fy);
        if (hov != overlay_ui_.hovered_modal_control) {
            overlay_ui_.hovered_modal_control = hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }

    if (overlay_ui_.network_consent_modal_open) {
        const int hov = hit_test_network_consent_modal(
            static_cast<float>(width_), static_cast<float>(height_), fx, fy);
        if (hov != overlay_ui_.hovered_modal_control) {
            overlay_ui_.hovered_modal_control = hov;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }
    return false;
}

// Hover state of the top menu titles, the open menu list and the title-bar buttons.
void WindowShell::update_menu_hover(float fx, float fy) {
    const float menu_top =
        (titlebar_height + 1.0f) - (1.0f - overlay_ui_.menu_reveal) * menubar_height;
    const int top_hit = hit_test_top_menu(fx, fy, menu_top, overlay_ui_.menu_reveal);
    if (top_hit != overlay_ui_.hovered_top_menu) {
        overlay_ui_.hovered_top_menu = top_hit;
        if (overlay_ui_.open_top_menu >= 0 && top_hit >= 0 && top_hit < 4) {
            overlay_ui_.open_top_menu = top_hit;
            overlay_ui_.hovered_dropdown_item = -1;
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    if (overlay_ui_.open_top_menu >= 0) {
        const auto entries =
            build_top_menu_entries(overlay_ui_.open_top_menu, settings_, overlay_ui_);
        const int dd_hit =
            hit_test_dropdown_entry(open_dropdown_geometry(entries.size()), entries, fx, fy);
        if (dd_hit != overlay_ui_.hovered_dropdown_item) {
            overlay_ui_.hovered_dropdown_item = dd_hit;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    const TitlebarMetrics metrics = calculate_titlebar_metrics(static_cast<float>(width_));
    const int hit = hit_test_titlebar_button(metrics, fx, fy);
    if (hit != hovered_button_) {
        hovered_button_ = hit;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void WindowShell::on_mouse_button(bool down, int x, int y, bool ctrl_down, bool shift_down) {
    if (down) {
        hide_playlist_tooltip();
    }
    if (overlay_ui_.screensaver_active && down) {
        if (screensaver_grace_elapsed()) {
            toggle_screensaver(false);
        }
        return;
    }

    if (down) {
        mouse_press(x, y, ctrl_down, shift_down);
        return;
    }

    ReleaseCapture();
    if (release_mouse_drag()) {
        return;
    }
    release_titlebar_button(static_cast<float>(x), static_cast<float>(y));
}

// Left button press: resize edge, open modal, menus and bars, title bar, volume, playlist panel,
// then the document, in that order of precedence.
void WindowShell::mouse_press(int x, int y, bool ctrl_down, bool shift_down) {
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);

    const int edge = hit_test_resize_edge(x, y);
    if (edge != 0 && !overlay_ui_.settings_modal_open && !overlay_ui_.about_modal_open &&
        !overlay_ui_.track_info_modal_open && !overlay_ui_.network_consent_modal_open &&
        !overlay_ui_.message_modal_open && !overlay_ui_.playlist_drop_modal_open) {
        resize_edge_ = edge;
        GetCursorPos(&resize_start_pt_);
        GetWindowRect(hwnd_, &resize_start_rect_);
        SetCapture(hwnd_);
        return;
    }

    if (overlay_ui_.playlist_drop_modal_open) {
        press_playlist_drop_modal(fx, fy);
        return;
    }
    if (overlay_ui_.settings_modal_open) {
        press_settings_modal(fx, fy, y);
        return;
    }
    if (overlay_ui_.message_modal_open) {
        press_message_modal(fx, fy);
        return;
    }
    if (overlay_ui_.about_modal_open) {
        press_about_modal(fx, fy);
        return;
    }
    if (overlay_ui_.track_info_modal_open) {
        press_track_info_modal(fx, fy);
        return;
    }
    if (overlay_ui_.network_consent_modal_open) {
        press_consent_modal(fx, fy);
        return;
    }

    if (press_open_dropdown(fx, fy, y) || press_bar_button(fx, fy) || press_top_menu(fx, fy)) {
        return;
    }

    const TitlebarMetrics metrics = calculate_titlebar_metrics(static_cast<float>(width_));
    const int hit = hit_test_titlebar_button(metrics, fx, fy);
    if (fy < titlebar_height) {
        pressed_button_ = hit;
        if (hit >= 0) {
            SetCapture(hwnd_);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (press_volume_slider(fx, fy) || press_playlist_panel(fx, fy, y)) {
        return;
    }
    press_document(x, y, ctrl_down, shift_down);
}

// Settings is open: an open palette or font list takes the click, otherwise the hit row.
void WindowShell::press_settings_modal(float fx, float fy, int y) {
    if (press_settings_dropdown(fx, fy, y)) {
        return;
    }

    const int hit = hit_test_settings_modal(static_cast<float>(width_),
                                            static_cast<float>(height_),
                                            overlay_ui_.settings_scroll_px,
                                            fx,
                                            fy);
    activate_settings_row(hit);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// The open palette or font list of Settings: its scrollbar, an entry, or a click outside that
// closes it. False when neither list is open.
bool WindowShell::press_settings_dropdown(float fx, float fy, int y) {
    if (overlay_ui_.palette_dropdown_open) {
        if (hit_test_palette_scrollbar(static_cast<float>(width_),
                                       static_cast<float>(height_),
                                       overlay_ui_.settings_scroll_px,
                                       fx,
                                       fy)) {
            overlay_ui_.palette_scrollbar_dragging = true;
            overlay_ui_.palette_drag_start_y = y;
            overlay_ui_.palette_drag_start_scroll = overlay_ui_.palette_dropdown_scroll;
            SetCapture(hwnd_);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        const int pal_idx = hit_test_palette_dropdown(static_cast<float>(width_),
                                                      static_cast<float>(height_),
                                                      overlay_ui_.settings_scroll_px,
                                                      overlay_ui_.palette_dropdown_scroll,
                                                      fx,
                                                      fy);
        if (pal_idx >= 0) {
            settings_.palette_name = palettes()[static_cast<std::size_t>(pal_idx)].name;
            document_view_.set_effect_background(false); // the user's palette wins
            document_view_.set_settings(settings_);
            persist_settings();
            overlay_ui_.palette_dropdown_open = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        overlay_ui_.palette_dropdown_open = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.font_dropdown_open) {
        if (hit_test_font_scrollbar(static_cast<float>(width_),
                                    static_cast<float>(height_),
                                    overlay_ui_.settings_scroll_px,
                                    fx,
                                    fy)) {
            overlay_ui_.font_scrollbar_dragging = true;
            overlay_ui_.font_drag_start_y = y;
            overlay_ui_.font_drag_start_scroll = overlay_ui_.font_dropdown_scroll;
            SetCapture(hwnd_);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        const int font_idx = hit_test_font_dropdown(static_cast<float>(width_),
                                                    static_cast<float>(height_),
                                                    overlay_ui_.settings_scroll_px,
                                                    overlay_ui_.font_dropdown_scroll,
                                                    fx,
                                                    fy);
        if (font_idx >= 0) {
            settings_.font = font_preset_from_dropdown_index(font_idx);
            document_view_.set_settings(settings_);
            clamp_scroll();
            persist_settings();
            overlay_ui_.font_dropdown_open = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        overlay_ui_.font_dropdown_open = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return false;
}

// Settings row `hit` (hit_test_settings_modal): -2 and 0 close Settings, 1 and up are the rows.
void WindowShell::activate_settings_row(int hit) {
    if (hit == -2 || hit == 0) {
        overlay_ui_.settings_modal_open = false;
        overlay_ui_.palette_dropdown_open = false;
        overlay_ui_.font_dropdown_open = false;
    } else if (hit >= 1 && overlay_ui_.ansi_document && settings_row_disabled_for_ansi(hit - 1)) {
        // ANSI art: palette, font and invert rows do nothing.
    } else if (hit == 1) {
        overlay_ui_.font_dropdown_open = false;
        overlay_ui_.palette_dropdown_open = !overlay_ui_.palette_dropdown_open;
    } else if (hit == 2) {
        overlay_ui_.palette_dropdown_open = false;
        overlay_ui_.font_dropdown_open = !overlay_ui_.font_dropdown_open;
    } else if (hit == 3) {
        cycle_font_size();
    } else if (hit == 4) {
        execute_action(ShellActionId::view_pixel_perfect);
    } else if (hit == 5) {
        execute_action(ShellActionId::view_invert);
    } else if (hit == 6) {
        cycle_scroll_speed();
    } else if (hit == 7) {
        settings_.minimize_to_tray = !settings_.minimize_to_tray;
        persist_settings();
    } else if (hit == 8) {
        settings_.floating_dropzone = !settings_.floating_dropzone;
        persist_settings();
    } else if (hit == 9) {
        settings_.playlist_source = (settings_.playlist_source == PlaylistSource::local_file)
                                        ? PlaylistSource::online_url
                                        : PlaylistSource::local_file;
        persist_settings();
        if (settings_.playlist_source == PlaylistSource::online_url) {
            request_reload_online_playlist();
        } else {
            audio_engine_.reload_playlist(settings_);
            sync_audio_metadata();
        }
    } else if (hit == 10) {
        if (settings_.playlist_source == PlaylistSource::local_file) {
            open_playlist_dialog();
        } else {
            paste_online_playlist_url();
        }
    } else if (hit == 11) {
        if (settings_.online_music_consent == OnlineMusicConsent::always_allow) {
            settings_.online_music_consent = OnlineMusicConsent::allow_once;
        } else if (settings_.online_music_consent == OnlineMusicConsent::allow_once) {
            settings_.online_music_consent = OnlineMusicConsent::disabled_skip;
        } else {
            settings_.online_music_consent = OnlineMusicConsent::always_allow;
        }
        persist_settings();
        apply_online_mode_change();
    } else if (hit == 13) {
        // Explicit user action: allowed regardless of the Online Music Playback mode,
        // which only governs audio sources.
        song_lengths_.start_download();
    } else if (hit == 14) {
        // Exact -> Smooth While Scrolling -> Always Smooth -> Exact.
        settings_.ansi_shade_mode =
            static_cast<AnsiShadeMode>((static_cast<int>(settings_.ansi_shade_mode) + 1) % 3);
        document_view_.set_settings(settings_);
        persist_settings();
    } else if (hit == 12) {
        settings_.show_quick_help = !settings_.show_quick_help;
        persist_settings();
        if (document_path_.empty()) {
            reset_to_start_document();
        }
    }
}

// Message box: OK, close or a click outside closes it.
void WindowShell::press_message_modal(float fx, float fy) {
    const int hit =
        hit_test_message_modal(static_cast<float>(width_), static_cast<float>(height_), fx, fy);
    if (hit == -2 || hit == 0 || hit == 1) {
        close_message_box();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// About: the close button or a click outside closes it.
void WindowShell::press_about_modal(float fx, float fy) {
    const int hit = hit_test_about_modal(
        about_layout(write_factory_.get(), static_cast<float>(width_), static_cast<float>(height_)),
        fx,
        fy);
    if (hit == -2 || hit == 0) {
        overlay_ui_.about_modal_open = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// Track Information: close, copy the URL, or start selecting URL text.
void WindowShell::press_track_info_modal(float fx, float fy) {
    const TrackInfoLayout& info = track_info_layout(
        write_factory_.get(), overlay_ui_, static_cast<float>(width_), static_cast<float>(height_));
    const int hit = hit_test_track_info_modal(info, fx, fy);
    if (hit == -2 || hit == 0) {
        overlay_ui_.track_info_modal_open = false;
        overlay_ui_.url_selecting = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
    } else if (hit == 1) {
        copy_text_to_clipboard(overlay_ui_.track_url);
    } else if (hit == 2) {
        const std::size_t idx = track_info_url_char_index(write_factory_.get(),
                                                          info.url_box,
                                                          overlay_ui_.url_scroll_px,
                                                          overlay_ui_.track_url,
                                                          fx);
        overlay_ui_.url_sel_start = idx;
        overlay_ui_.url_sel_end = idx;
        overlay_ui_.url_selecting = true;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// Online playback consent: Allow Once, Always Allow, Skip, or close.
void WindowShell::press_consent_modal(float fx, float fy) {
    const int hit = hit_test_network_consent_modal(
        static_cast<float>(width_), static_cast<float>(height_), fx, fy);
    if (hit == -2 || hit == 0) {
        overlay_ui_.network_consent_modal_open = false;
        pending_online_action_ = PendingOnlineAction::none;
    } else if (hit == 1) {
        overlay_ui_.network_consent_modal_open = false;
        execute_pending_online_action();
    } else if (hit == 2) {
        overlay_ui_.network_consent_modal_open = false;
        const PendingOnlineAction act = pending_online_action_;
        const std::size_t idx = pending_online_index_;
        settings_.online_music_consent = OnlineMusicConsent::always_allow;
        persist_settings();
        apply_online_mode_change();
        pending_online_action_ = act;
        pending_online_index_ = idx;
        execute_pending_online_action();
    } else if (hit == 3) {
        overlay_ui_.network_consent_modal_open = false;
        skip_pending_online_action();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// The open menu list: its scrollbar or an entry. False when the click is elsewhere.
bool WindowShell::press_open_dropdown(float fx, float fy, int y) {
    if (overlay_ui_.open_top_menu >= 0) {
        const auto entries =
            build_top_menu_entries(overlay_ui_.open_top_menu, settings_, overlay_ui_);
        const DropdownGeometry geo = open_dropdown_geometry(entries.size());
        if (hit_test_dropdown_scrollbar(geo, fx, fy)) {
            overlay_ui_.dropdown_scroll_menu = overlay_ui_.open_top_menu;
            overlay_ui_.dropdown_scroll = geo.scroll;
            overlay_ui_.dropdown_scrollbar_dragging = true;
            overlay_ui_.dropdown_drag_start_y = y;
            overlay_ui_.dropdown_drag_start_scroll = geo.scroll;
            SetCapture(hwnd_);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        const int dd_hit = hit_test_dropdown_entry(geo, entries, fx, fy);
        if (dd_hit >= 0) {
            const ShellActionId act = entries[static_cast<std::size_t>(dd_hit)].action;
            overlay_ui_.open_top_menu = -1;
            overlay_ui_.hovered_dropdown_item = -1;
            overlay_ui_.menu_forced_by_alt = false;
            execute_action(act);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
    }
    return false;
}

// Buttons on the menu bar (pin, playlist) and the status bar (subtunes, playback, pin).
bool WindowShell::press_bar_button(float fx, float fy) {
    if (hit_test_menu_pin_button(static_cast<float>(width_), overlay_ui_.menu_reveal, fx, fy)) {
        execute_action(ShellActionId::settings_pin_menu);
        return true;
    }
    if (hit_test_menu_playlist_button(
            static_cast<float>(width_), overlay_ui_.menu_reveal, fx, fy)) {
        execute_action(ShellActionId::playback_playlist_toggle);
        return true;
    }
    const int subtune_btn = hit_test_status_subtune_button(
        static_cast<float>(width_), static_cast<float>(height_), overlay_ui_, fx, fy);
    if (subtune_btn >= 0) {
        step_subtune(subtune_btn == 0 ? -1 : 1);
        return true;
    }
    const int audio_btn = hit_test_status_audio_button(
        static_cast<float>(width_), static_cast<float>(height_), overlay_ui_, fx, fy);
    if (audio_btn == 0) { // "+": open a local playlist
        open_playlist_dialog();
        return true;
    }
    if (audio_btn > 0) {
        constexpr std::array<ShellActionId, 6> acts = {ShellActionId::playback_prev,
                                                       ShellActionId::playback_play,
                                                       ShellActionId::playback_pause,
                                                       ShellActionId::playback_stop,
                                                       ShellActionId::playback_next,
                                                       ShellActionId::playback_shuffle_toggle};
        execute_action(acts[static_cast<std::size_t>(audio_btn - 1)]);
        return true;
    }
    if (hit_test_status_pin_button(static_cast<float>(width_),
                                   static_cast<float>(height_),
                                   overlay_ui_.status_reveal,
                                   fx,
                                   fy)) {
        execute_action(ShellActionId::settings_pin_status);
        return true;
    }
    return false;
}

// A top menu title opens, toggles or (Settings, About) runs; a click elsewhere closes an open
// menu and returns false so the click still reaches what lies below.
bool WindowShell::press_top_menu(float fx, float fy) {
    const float menu_top =
        (titlebar_height + 1.0f) - (1.0f - overlay_ui_.menu_reveal) * menubar_height;
    const int top_hit = hit_test_top_menu(fx, fy, menu_top, overlay_ui_.menu_reveal);
    if (top_hit >= 0) {
        if (top_hit == 4 || top_hit == 5) {
            overlay_ui_.open_top_menu = -1;
            overlay_ui_.hovered_dropdown_item = -1;
            overlay_ui_.menu_forced_by_alt = false;
            execute_action((top_hit == 4) ? ShellActionId::settings_open
                                          : ShellActionId::about_open);
            return true;
        }
        overlay_ui_.open_top_menu = (overlay_ui_.open_top_menu == top_hit) ? -1 : top_hit;
        overlay_ui_.hovered_dropdown_item = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.open_top_menu >= 0 || overlay_ui_.menu_forced_by_alt) {
        overlay_ui_.open_top_menu = -1;
        overlay_ui_.menu_forced_by_alt = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    return false;
}

// Starts dragging the status-bar volume slider.
bool WindowShell::press_volume_slider(float fx, float fy) {
    if (hit_test_status_volume_slider(static_cast<float>(width_),
                                      static_cast<float>(height_),
                                      overlay_ui_.status_reveal,
                                      fx,
                                      fy)) {
        overlay_ui_.volume_slider_dragging = true;
        const int new_vol = map_status_volume_slider(static_cast<float>(width_), fx);
        audio_engine_.set_volume(new_vol);
        settings_.volume_percent = audio_engine_.volume();
        overlay_ui_.volume_percent = audio_engine_.volume();
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return false;
}

// Playlist panel: seek bar, scrollbar, info button, unplayable marker or a row. Every click
// inside the open panel is consumed.
bool WindowShell::press_playlist_panel(float fx, float fy, int y) {
    if (settings_.playlist_panel_open && !overlay_ui_.screensaver_active) {
        const D2D1_RECT_F pl_panel = playlist_panel_rect(
            static_cast<float>(width_), content_top_offset(), content_bottom_limit());
        if (fx >= pl_panel.left && fx <= pl_panel.right && fy >= pl_panel.top &&
            fy <= pl_panel.bottom) {
            if (hit_test_playlist_seek_bar(static_cast<float>(width_),
                                           content_top_offset(),
                                           content_bottom_limit(),
                                           fx,
                                           fy)) {
                if (audio_engine_.has_active_decoder()) {
                    overlay_ui_.seek_bar_dragging = true;
                    overlay_ui_.seek_preview_ratio =
                        map_playlist_seek_ratio(static_cast<float>(width_),
                                                content_top_offset(),
                                                content_bottom_limit(),
                                                fx);
                    SetCapture(hwnd_);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return true;
            }
            if (hit_test_playlist_scrollbar(static_cast<float>(width_),
                                            content_top_offset(),
                                            content_bottom_limit(),
                                            fx,
                                            fy)) {
                overlay_ui_.playlist_scrollbar_dragging = true;
                overlay_ui_.playlist_drag_start_y = y;
                overlay_ui_.playlist_drag_start_scroll = overlay_ui_.playlist_scroll_px;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return true;
            }
            if (hit_test_playlist_info_button(static_cast<float>(width_),
                                              content_top_offset(),
                                              content_bottom_limit(),
                                              overlay_ui_.playlist_scroll_px,
                                              overlay_ui_.active_playlist_index,
                                              overlay_ui_.playlist_items,
                                              fx,
                                              fy)) {
                execute_action(ShellActionId::playback_track_info);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return true;
            }
            const int marker_row = hit_test_playlist_block_marker(static_cast<float>(width_),
                                                                  content_top_offset(),
                                                                  content_bottom_limit(),
                                                                  overlay_ui_.playlist_scroll_px,
                                                                  overlay_ui_.playlist_items,
                                                                  fx,
                                                                  fy);
            if (marker_row >= 0) {
                // Explain why the entry is unplayable; never start playback from the marker.
                const PlaylistEntryInfo& entry =
                    overlay_ui_.playlist_items[static_cast<std::size_t>(marker_row)];
                const std::wstring reason =
                    entry.block_detail.empty() ? L"Track is unplayable" : entry.block_detail;
                show_message_box(L"Track Unavailable", entry.display_title, reason);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return true;
            }
            const int pl_row = hit_test_playlist_row(static_cast<float>(width_),
                                                     content_top_offset(),
                                                     content_bottom_limit(),
                                                     overlay_ui_.playlist_scroll_px,
                                                     overlay_ui_.playlist_items.size(),
                                                     fx,
                                                     fy);
            if (pl_row >= 0) {
                request_play_index(static_cast<std::size_t>(pl_row), PlayRequestOrigin::user);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return true;
        }
    }
    return false;
}

// Document area: scrollbar drags, Ctrl+click on a link, Shift+click selection, otherwise the
// grab-and-drag panning.
void WindowShell::press_document(int x, int y, bool ctrl_down, bool shift_down) {
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const float view_w = content_view_width();
    if (fx >= view_w - scrollbar_hover_zone_width && fx <= view_w &&
        scrollbar_.thumb_height > 0.0f) {
        scrollbar_.dragging = true;
        scrollbar_.drag_start_y = y;
        scrollbar_.drag_start_scroll = scroll_model_.offset_px;
        scroll_model_.velocity_px_per_second = 0.0f;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    const float active_status_h =
        settings_.pin_status_bar ? 0.0f : (overlay_ui_.status_reveal * statusbar_height);
    const float hbar_bottom = content_bottom_limit() - active_status_h;
    if (hscrollbar_.thumb_width > 0.0f && fx <= view_w &&
        fy >= hbar_bottom - scrollbar_hover_zone_width && fy <= hbar_bottom) {
        hscrollbar_.dragging = true;
        hscrollbar_.drag_start_x = x;
        hscrollbar_.drag_start_scroll = scroll_x_;
        scroll_vx_ = 0.0f;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (ctrl_down) {
        const std::wstring url = document_view_.link_at(
            fx, fy, content_top_offset(), scroll_x_, scroll_model_.offset_px);
        if (!url.empty()) {
            ShellExecuteW(hwnd_, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
    }

    if (shift_down) {
        const TextPosition pos = document_view_.hit_test_position(
            fx, fy, content_top_offset(), scroll_x_, scroll_model_.offset_px);
        document_view_.set_selection({pos, pos});
        selecting_text_ = true;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    // Default Left-Click Drag: smooth 2D Grab & Drag panning!
    if (document_view_.has_selection()) {
        document_view_.clear_selection();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    grab_dragging_ = true;
    grab_drag_last_x_ = x;
    grab_drag_last_y_ = y;
    grab_drag_vx_ = 0.0f;
    grab_drag_vy_ = 0.0f;
    scroll_vx_ = 0.0f;
    scroll_model_.velocity_px_per_second = 0.0f;
    SetCapture(hwnd_);
}

// Button release ending a drag (resize, URL selection, sliders, scrollbars, panning, text
// selection). False when no drag was active.
bool WindowShell::release_mouse_drag() {
    if (resize_edge_ != 0) {
        resize_edge_ = 0;
        persist_settings();
        return true;
    }
    if (overlay_ui_.url_selecting) {
        overlay_ui_.url_selecting = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.volume_slider_dragging) {
        overlay_ui_.volume_slider_dragging = false;
        persist_settings();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.seek_bar_dragging) {
        overlay_ui_.seek_bar_dragging = false;
        audio_engine_.seek_ratio(overlay_ui_.seek_preview_ratio);
        overlay_ui_.track_progress_ratio = audio_engine_.progress_ratio();
        overlay_ui_.track_elapsed_sec = audio_engine_.elapsed_seconds();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.playlist_scrollbar_dragging) {
        overlay_ui_.playlist_scrollbar_dragging = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.dropdown_scrollbar_dragging) {
        overlay_ui_.dropdown_scrollbar_dragging = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.palette_scrollbar_dragging) {
        overlay_ui_.palette_scrollbar_dragging = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (overlay_ui_.font_scrollbar_dragging) {
        overlay_ui_.font_scrollbar_dragging = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (hscrollbar_.dragging) {
        hscrollbar_.dragging = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (scrollbar_.dragging) {
        scrollbar_.dragging = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (grab_dragging_) {
        grab_dragging_ = false;
        scroll_vx_ = grab_drag_vx_;
        scroll_model_.velocity_px_per_second = grab_drag_vy_;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    if (selecting_text_) {
        selecting_text_ = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
    return false;
}

// Button release over the title-bar button that was pressed: minimize, maximize, close, theme.
void WindowShell::release_titlebar_button(float fx, float fy) {
    const TitlebarMetrics metrics = calculate_titlebar_metrics(static_cast<float>(width_));
    const int hit = hit_test_titlebar_button(metrics, fx, fy);
    const int activated_button = pressed_button_;
    pressed_button_ = -1;
    InvalidateRect(hwnd_, nullptr, FALSE);

    if (hit < 0 || hit != activated_button) {
        return;
    }

    switch (static_cast<TitlebarButtonId>(hit)) {
    case TitlebarButtonId::minimize:
        if (settings_.minimize_to_tray) {
            tray_controller_.enter_tray_mode(settings_);
        } else {
            ShowWindow(hwnd_, SW_MINIMIZE);
        }
        break;
    case TitlebarButtonId::maximize:
        ShowWindow(hwnd_, maximized_ ? SW_RESTORE : SW_MAXIMIZE);
        break;
    case TitlebarButtonId::close:
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        break;
    case TitlebarButtonId::theme:
        execute_action(ShellActionId::settings_theme_toggle);
        break;
    }
}

void WindowShell::on_right_button(bool down, int x, int y) {
    if (down) {
        hide_playlist_tooltip();
    }
    if (overlay_ui_.screensaver_active && down) {
        if (screensaver_grace_elapsed()) {
            toggle_screensaver(false);
        }
        return;
    }
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    if (down) {
        if (y < static_cast<int>(content_top_offset())) {
            return;
        }
        const TextPosition pos = document_view_.hit_test_position(
            fx, fy, content_top_offset(), scroll_x_, scroll_model_.offset_px);
        document_view_.set_selection({pos, pos});
        selecting_text_ = true;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (selecting_text_) {
        selecting_text_ = false;
        ReleaseCapture();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// Wheel over the Settings card: its rows scroll when they do not fit the window.
void WindowShell::scroll_settings_rows(short delta) {
    const float fx = static_cast<float>(last_mouse_x_);
    const float fy = static_cast<float>(last_mouse_y_);
    const SettingsLayout lay = settings_layout(
        static_cast<float>(width_), static_cast<float>(height_), overlay_ui_.settings_scroll_px);
    if (lay.max_scroll <= 0.0f || fx < lay.card.left || fx > lay.card.right || fy < lay.card.top ||
        fy > lay.card.bottom) {
        return;
    }
    const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
    overlay_ui_.settings_scroll_px =
        std::clamp(lay.scroll - steps * 36.0f * 2.0f, 0.0f, lay.max_scroll);
    overlay_ui_.hovered_modal_control = hit_test_settings_modal(static_cast<float>(width_),
                                                                static_cast<float>(height_),
                                                                overlay_ui_.settings_scroll_px,
                                                                fx,
                                                                fy);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowShell::on_mouse_wheel(short delta, bool ctrl_down, bool shift_down) {
    hide_playlist_tooltip();
    if (overlay_ui_.screensaver_active) {
        if (screensaver_grace_elapsed()) {
            toggle_screensaver(false);
        }
        return;
    }
    if (overlay_ui_.open_top_menu >= 0) {
        const auto entries =
            build_top_menu_entries(overlay_ui_.open_top_menu, settings_, overlay_ui_);
        const DropdownGeometry geo = open_dropdown_geometry(entries.size());
        const float fx = static_cast<float>(last_mouse_x_);
        const float fy = static_cast<float>(last_mouse_y_);
        if (geo.max_scroll > 0.0f && fx >= geo.panel.left && fx < geo.panel.right &&
            fy >= geo.panel.top && fy < geo.panel.bottom) {
            const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            overlay_ui_.dropdown_scroll_menu = overlay_ui_.open_top_menu;
            overlay_ui_.dropdown_scroll =
                std::clamp(geo.scroll - steps * 25.0f * 3.0f, 0.0f, geo.max_scroll);
            overlay_ui_.hovered_dropdown_item =
                hit_test_dropdown_entry(open_dropdown_geometry(entries.size()), entries, fx, fy);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
    }
    if (overlay_ui_.settings_modal_open && overlay_ui_.palette_dropdown_open) {
        const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
        overlay_ui_.palette_dropdown_scroll =
            std::clamp(overlay_ui_.palette_dropdown_scroll - steps * palette_dropdown_row_h * 2.5f,
                       0.0f,
                       max_palette_dropdown_scroll());
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (overlay_ui_.settings_modal_open && overlay_ui_.font_dropdown_open) {
        const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
        overlay_ui_.font_dropdown_scroll =
            std::clamp(overlay_ui_.font_dropdown_scroll - steps * palette_dropdown_row_h * 2.5f,
                       0.0f,
                       max_font_dropdown_scroll());
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (overlay_ui_.settings_modal_open) {
        scroll_settings_rows(delta);
        return; // the page behind the Settings card does not scroll
    }
    if (overlay_ui_.about_modal_open) {
        const AboutLayout& lay = about_layout(
            write_factory_.get(), static_cast<float>(width_), static_cast<float>(height_));
        const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
        overlay_ui_.about_scroll_px =
            std::clamp(overlay_ui_.about_scroll_px - steps * 48.0f, 0.0f, lay.max_scroll);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return; // the page behind About does not scroll
    }
    if (settings_.playlist_panel_open && !overlay_ui_.screensaver_active &&
        last_mouse_x_ >= static_cast<int>(content_view_width())) {
        const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
        const float max_s = max_playlist_scroll(
            overlay_ui_.playlist_items.size(), content_top_offset(), content_bottom_limit());
        overlay_ui_.playlist_scroll_px = std::clamp(
            overlay_ui_.playlist_scroll_px - steps * playlist_row_height * 2.0f, 0.0f, max_s);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (ctrl_down) {
        execute_action((delta > 0) ? ShellActionId::view_zoom_in : ShellActionId::view_zoom_out);
        return;
    }
    const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
    if (shift_down) {
        scroll_vx_ += -steps * document_view_.cell_width() * 32.0f;
    } else if (settings_.fx_auto_scroll || overlay_ui_.screensaver_active) {
        return; // Auto Scroll owns the vertical position; stored velocity would jump on stop
    } else {
        scroll_model_.velocity_px_per_second += -steps * document_view_.line_height() * 20.0f;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowShell::on_key_down(WPARAM key, bool ctrl_down, bool shift_down) {
    if (overlay_ui_.screensaver_active) {
        if (screensaver_grace_elapsed()) {
            toggle_screensaver(false);
        }
        return;
    }
    if (overlay_ui_.playlist_drop_modal_open) {
        handle_playlist_drop_key(key, shift_down);
        return;
    }
    if (overlay_ui_.message_modal_open) {
        // The message box is modal: Esc, Enter and Space dismiss it, other keys are ignored.
        if (key == VK_ESCAPE || key == VK_RETURN || key == VK_SPACE) {
            close_message_box();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return;
    }
    if (key == VK_F11) {
        toggle_screensaver(true);
        return;
    }
    if (key == VK_ESCAPE) {
        handle_escape_key();
        return;
    }

    if (key == VK_F10) {
        overlay_ui_.menu_forced_by_alt = !overlay_ui_.menu_forced_by_alt;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (ctrl_down) {
        handle_ctrl_key(key);
        return;
    }

    if (overlay_ui_.search_visible) {
        handle_search_key(key, shift_down);
        return;
    }

    // Effects: Auto Scroll on plain A, every other effect on Shift + letter (see effect_catalog).
    if (key >= 'A' && key <= 'Z') {
        if (const std::optional<std::size_t> fx =
                find_effect_toggle(static_cast<wchar_t>(key), shift_down)) {
            toggle_effect_at(*fx);
            return;
        }
        if (shift_down) {
            return; // Shift + letter never falls through to the plain-letter commands
        }
    }

    handle_plain_key(key);
}

// Esc closes the innermost open thing: a Settings list, a dialog, the menu, the search bar, or
// the selection.
void WindowShell::handle_escape_key() {
    if (overlay_ui_.palette_dropdown_open) {
        overlay_ui_.palette_dropdown_open = false;
    } else if (overlay_ui_.font_dropdown_open) {
        overlay_ui_.font_dropdown_open = false;
    } else if (overlay_ui_.settings_modal_open || overlay_ui_.about_modal_open ||
               overlay_ui_.track_info_modal_open) {
        overlay_ui_.settings_modal_open = false;
        overlay_ui_.about_modal_open = false;
        overlay_ui_.track_info_modal_open = false;
    } else if (overlay_ui_.open_top_menu >= 0 || overlay_ui_.menu_forced_by_alt) {
        overlay_ui_.open_top_menu = -1;
        overlay_ui_.menu_forced_by_alt = false;
    } else if (overlay_ui_.search_visible) {
        overlay_ui_.search_visible = false;
        document_view_.set_search_query(L"");
    } else if (document_view_.has_selection()) {
        document_view_.clear_selection();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// Ctrl shortcuts: find, open, export, copy, invert and zoom.
void WindowShell::handle_ctrl_key(WPARAM key) {
    if (key == 'F') {
        execute_action(ShellActionId::view_find);
    } else if (key == 'O') {
        execute_action(ShellActionId::file_open);
    } else if (key == 'E') {
        execute_action(ShellActionId::file_export_png);
    } else if (key == 'C') {
        copy_selection_to_clipboard();
    } else if (key == 'I') {
        execute_action(ShellActionId::view_invert);
    } else if (key == VK_OEM_PLUS || key == VK_ADD) {
        execute_action(ShellActionId::view_zoom_in);
    } else if (key == VK_OEM_MINUS || key == VK_SUBTRACT) {
        execute_action(ShellActionId::view_zoom_out);
    } else if (key == '0' || key == VK_NUMPAD0) {
        execute_action(ShellActionId::view_zoom_reset);
    }
}

// Keys while the search bar is open: Backspace edits the query, Enter / Shift+Enter jump to the
// next / previous match; other keys do nothing (letters arrive through WM_CHAR).
void WindowShell::handle_search_key(WPARAM key, bool shift_down) {
    if (key == VK_BACK) {
        std::wstring q = document_view_.search_query();
        if (!q.empty()) {
            q.pop_back();
            document_view_.set_search_query(q);
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return;
    }
    if (key == VK_RETURN) {
        float target = scroll_model_.offset_px;
        const bool moved = shift_down ? document_view_.prev_search_match(target, viewport_height())
                                      : document_view_.next_search_match(target, viewport_height());
        if (moved) {
            scroll_model_.offset_px = target;
            scroll_model_.velocity_px_per_second = 0.0f;
            clamp_scroll();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return;
    }
}

// Single-key commands: file, view, playback, subtunes, palettes, volume and scrolling.
void WindowShell::handle_plain_key(WPARAM key) {
    switch (key) {
    case 'O':
        execute_action(ShellActionId::file_open);
        break;
    case 'C':
        execute_action(ShellActionId::file_close);
        break;
    case 'T':
        execute_action(ShellActionId::file_minimize_tray);
        break;
    case 'I':
        execute_action(ShellActionId::view_invert);
        break;
    case 'P':
        execute_action(ShellActionId::view_pixel_perfect);
        break;
    case 'M':
        execute_action(ShellActionId::playback_toggle);
        break;
    case 'N':
        execute_action(ShellActionId::playback_next);
        break;
    case VK_OEM_COMMA:
        step_subtune(-1);
        break;
    case VK_OEM_PERIOD:
        step_subtune(1);
        break;
    case VK_OEM_6:
        cycle_palette(1);
        break;
    case VK_OEM_4:
        cycle_palette(-1);
        break;
    case VK_OEM_PLUS:
    case VK_ADD:
        execute_action(ShellActionId::playback_vol_up);
        break;
    case VK_OEM_MINUS:
    case VK_SUBTRACT:
        execute_action(ShellActionId::playback_vol_down);
        break;
    case VK_UP:
        scroll_model_ = add_scroll_impulse(scroll_model_, -document_view_.line_height() * 10.0f);
        break;
    case VK_DOWN:
        scroll_model_ = add_scroll_impulse(scroll_model_, document_view_.line_height() * 10.0f);
        break;
    case VK_PRIOR:
        scroll_model_ = add_scroll_impulse(scroll_model_, -viewport_height() * 4.0f);
        break;
    case VK_NEXT:
        scroll_model_ = add_scroll_impulse(scroll_model_, viewport_height() * 4.0f);
        break;
    default:
        break;
    }
}

void WindowShell::on_char(wchar_t ch) {
    if (!overlay_ui_.search_visible || overlay_ui_.message_modal_open ||
        overlay_ui_.playlist_drop_modal_open) {
        return;
    }
    if (ch >= 32 && ch != 127) {
        std::wstring q = document_view_.search_query();
        q.push_back(ch);
        document_view_.set_search_query(q);
        if (!document_view_.search_matches().empty()) {
            const float y = static_cast<float>(document_view_.search_matches()[0].begin.line) *
                            document_view_.line_height();
            scroll_model_.offset_px = std::max(0.0f, y - viewport_height() * 0.35f);
            clamp_scroll();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void WindowShell::frame_step() {
    ++timer_tick_count_;
    if (tray_controller_.is_in_tray()) {
        return;
    }
    if (status_notice_until_ms_ != 0 && GetTickCount64() >= status_notice_until_ms_) {
        status_notice_until_ms_ = 0;
        overlay_ui_.status_notice.clear();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    const float dt = frame_dt();
    const PointerZones zones = pointer_zones();

    bool needs_redraw = poll_audio_events();
    const float view_w = content_view_width();
    const float view_h = viewport_height();
    const float doc_w = document_view_.content_width();
    const float doc_h = document_view_.content_height();
    const float center_doc_x = (doc_w <= view_w) ? (doc_w * 0.5f) : (scroll_x_ + view_w * 0.5f);
    const float center_doc_y =
        (doc_h <= view_h) ? (doc_h * 0.5f) : (scroll_model_.offset_px + view_h * 0.5f);
    if (document_view_.step_effects(dt, overlay_ui_.playback_playing, center_doc_x, center_doc_y)) {
        needs_redraw = true;
    }

    if (animate_bars(dt, zones)) {
        needs_redraw = true;
    }
    if (step_scrolling(dt)) {
        needs_redraw = true;
    }

    needs_redraw = update_title_marquee(dt) || needs_redraw;
    // ANSI art drawn with smoothed shade glyphs (it moved in the last frame): one more frame at
    // rest shows the exact patterns again.
    needs_redraw = needs_redraw || document_view_.ansi_shade_settling();

    if (needs_redraw) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    update_frame_timer_rate(needs_redraw);
}

// Seconds since the previous frame, from the performance counter, clamped to 2 to 50 ms.
float WindowShell::frame_dt() {
    float dt = 0.016f;
    if (qpc_freq_ > 0) {
        LARGE_INTEGER now = {};
        if (QueryPerformanceCounter(&now) != FALSE) {
            const double raw_dt =
                static_cast<double>(now.QuadPart - qpc_last_) / static_cast<double>(qpc_freq_);
            qpc_last_ = now.QuadPart;
            dt = static_cast<float>(std::clamp(raw_dt, 0.002, 0.050));
        }
    }
    return dt;
}

// Which reveal and scrollbar zones the pointer is over (nothing during Screensaver Mode);
// leaving the title bar also clears the title-bar button hover.
WindowShell::PointerZones WindowShell::pointer_zones() {
    PointerZones zones;
    POINT pt = {};

    if (!overlay_ui_.screensaver_active && GetCursorPos(&pt) != FALSE &&
        ScreenToClient(hwnd_, &pt) != FALSE) {
        const bool inside_x = (pt.x >= 0 && pt.x < width_);
        const bool inside_y = (pt.y >= 0 && pt.y < height_);
        const float view_w = content_view_width();
        zones.vscrollbar =
            inside_x && inside_y && pt.x >= static_cast<int>(view_w - scrollbar_hover_zone_width) &&
            pt.x <= static_cast<int>(view_w) && pt.y >= static_cast<int>(titlebar_height);

        const float active_status_h =
            settings_.pin_status_bar ? 0.0f : (overlay_ui_.status_reveal * statusbar_height);
        const float hbar_bot = content_bottom_limit() - active_status_h;
        zones.hscrollbar = inside_x && pt.x <= static_cast<int>(view_w) &&
                           hscrollbar_.thumb_width > 0.0f &&
                           pt.y >= static_cast<int>(hbar_bot - scrollbar_hover_zone_width) &&
                           pt.y <= static_cast<int>(hbar_bot);

        zones.playlist_scrollbar = inside_x && inside_y && settings_.playlist_panel_open &&
                                   hit_test_playlist_scrollbar(static_cast<float>(width_),
                                                               content_top_offset(),
                                                               content_bottom_limit(),
                                                               static_cast<float>(pt.x),
                                                               static_cast<float>(pt.y));

        const float menu_trigger_h =
            titlebar_height + 4.0f + overlay_ui_.menu_reveal * menubar_height;
        zones.top = inside_x && pt.y >= static_cast<int>(titlebar_height) &&
                    pt.y <= static_cast<int>(menu_trigger_h);

        const float status_trigger_h = 10.0f + overlay_ui_.status_reveal * statusbar_height;
        zones.bottom = inside_x && inside_y && pt.y >= height_ - static_cast<int>(status_trigger_h);

        if (pt.y >= static_cast<int>(titlebar_height) && hovered_button_ != -1) {
            hovered_button_ = -1;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
    return zones;
}

// Song-length, playlist and player events since the last frame, and the playback
// position. True when the window must be redrawn.
bool WindowShell::poll_audio_events() {
    bool needs_redraw = false;
    if (song_lengths_.consume_changed()) {
        on_song_lengths_changed();
        needs_redraw = true;
    }
    if (audio_engine_.consume_playlist_ready()) {
        on_playlist_ready();
        needs_redraw = true;
    }
    if (audio_engine_.consume_metadata_changed()) {
        sync_audio_metadata();
        needs_redraw = true;
    }
    if (audio_engine_.consume_load_failed()) {
        advance_to_next_playable(audio_engine_.current_track_index(), true);
        needs_redraw = true;
    }
    if (audio_engine_.consume_track_finished()) {
        // Items of the entry play linearly (1 / N .. N / N); then the playlist advances.
        if (audio_engine_.advance_within_entry()) {
            sync_audio_metadata();
            refresh_playlist_view();
        } else if (!overlay_ui_.playlist_items.empty()) {
            advance_to_next_playable(audio_engine_.current_track_index(), true);
        }
        needs_redraw = true;
    }
    if (audio_engine_.is_playing()) {
        document_view_.set_audio_rms(audio_engine_.current_rms());
        const int elapsed = audio_engine_.elapsed_seconds();
        if (elapsed != overlay_ui_.track_elapsed_sec) {
            overlay_ui_.track_elapsed_sec = elapsed;
            needs_redraw = true;
        }
        const float prog = audio_engine_.progress_ratio();
        if (std::fabs(prog - overlay_ui_.track_progress_ratio) >= 0.002f) {
            overlay_ui_.track_progress_ratio = prog;
            if (settings_.playlist_panel_open) {
                needs_redraw = true;
            }
        }
    }
    return needs_redraw;
}

// Slides the menu bar and status bar in or out and fades the scrollbars.
bool WindowShell::animate_bars(float dt, const PointerZones& zones) {
    bool needs_redraw = false;
    const float target_menu = (!overlay_ui_.screensaver_active &&
                               (settings_.pin_menu_bar || overlay_ui_.menu_forced_by_alt ||
                                overlay_ui_.open_top_menu >= 0 || zones.top))
                                  ? 1.0f
                                  : 0.0f;
    if (std::fabs(target_menu - overlay_ui_.menu_reveal) > 0.005f) {
        overlay_ui_.menu_reveal +=
            (target_menu - overlay_ui_.menu_reveal) * rate_lerp(bar_lerp_speed, dt);
        needs_redraw = true;
    } else if (overlay_ui_.menu_reveal != target_menu) {
        overlay_ui_.menu_reveal = target_menu;
        needs_redraw = true;
    }

    const float target_status = (!overlay_ui_.screensaver_active &&
                                 (settings_.pin_status_bar || overlay_ui_.volume_slider_dragging ||
                                  zones.bottom || !overlay_ui_.status_notice.empty()))
                                    ? 1.0f
                                    : 0.0f;
    if (std::fabs(target_status - overlay_ui_.status_reveal) > 0.005f) {
        overlay_ui_.status_reveal +=
            (target_status - overlay_ui_.status_reveal) * rate_lerp(bar_lerp_speed, dt);
        needs_redraw = true;
    } else if (overlay_ui_.status_reveal != target_status) {
        overlay_ui_.status_reveal = target_status;
        needs_redraw = true;
    }

    scrollbar_.hovered = zones.vscrollbar;
    if (update_scrollbar_animation(scrollbar_, dt)) {
        needs_redraw = true;
    }
    hscrollbar_.hovered = zones.hscrollbar;
    if (update_hscrollbar_animation(hscrollbar_, dt)) {
        needs_redraw = true;
    }
    overlay_ui_.playlist_scrollbar_hovered = zones.playlist_scrollbar;
    if (step_playlist_scrollbar(overlay_ui_, dt)) {
        needs_redraw = true;
    }
    return needs_redraw;
}

// Auto Scroll and Screensaver Mode movement, otherwise the vertical and horizontal
// inertia after a flick.
bool WindowShell::step_scrolling(float dt) {
    bool needs_redraw = false;
    const bool auto_scroll = settings_.fx_auto_scroll || overlay_ui_.screensaver_active;
    if (auto_scroll) {
        scroll_model_.velocity_px_per_second = 0.0f; // e.g. a grab released during Auto Scroll
    }
    if (auto_scroll && !scrollbar_.dragging && !grab_dragging_) {
        const float max_s = std::max(0.0f, document_view_.content_height() - viewport_height());
        if (max_s > 0.0f) {
            const float dist_edge =
                std::min(scroll_model_.offset_px, max_s - scroll_model_.offset_px);
            const float edge_damp = std::clamp(dist_edge / 48.0f, 0.25f, 1.0f);
            scroll_model_.offset_px +=
                auto_scroll_dir_ * auto_scroll_speed_px() * (dt * 60.0f) * edge_damp;
            if (scroll_model_.offset_px >= max_s) {
                scroll_model_.offset_px = max_s;
                auto_scroll_dir_ = -1.0f;
            } else if (scroll_model_.offset_px <= 0.0f) {
                scroll_model_.offset_px = 0.0f;
                auto_scroll_dir_ = 1.0f;
            }
            needs_redraw = true;
        }
    } else if (!scrollbar_.dragging && !grab_dragging_ &&
               std::fabs(scroll_model_.velocity_px_per_second) > 1.0f) {
        // Smartphone-style low-friction inertia coasting (exp(-3.4 * dt))
        scroll_model_.offset_px += scroll_model_.velocity_px_per_second * dt;
        scroll_model_.velocity_px_per_second *= std::exp(-3.4f * dt);
        if (std::fabs(scroll_model_.velocity_px_per_second) < 4.0f) {
            scroll_model_.velocity_px_per_second = 0.0f;
        }
        clamp_scroll();
        needs_redraw = true;
    }

    if (!hscrollbar_.dragging && !grab_dragging_ && std::fabs(scroll_vx_) > 1.0f) {
        scroll_x_ += scroll_vx_ * dt;
        scroll_vx_ *= std::exp(-3.8f * dt);
        if (std::fabs(scroll_vx_) < 4.0f) {
            scroll_vx_ = 0.0f;
        }
        clamp_scroll();
        needs_redraw = true;
    }
    return needs_redraw;
}

void WindowShell::update_playlist_tooltip(int row, int x, int y) {
    if (row == overlay_ui_.tooltip_row) {
        return; // same row: the timer runs or the tooltip stays where it was shown
    }
    hide_playlist_tooltip();
    overlay_ui_.tooltip_row = row;
    overlay_ui_.tooltip_x = static_cast<float>(x);
    overlay_ui_.tooltip_y = static_cast<float>(y);
    if (row >= 0 && !any_modal_open(overlay_ui_) &&
        playlist_row_truncated(write_factory_.get(),
                               overlay_ui_,
                               static_cast<std::size_t>(row),
                               static_cast<float>(width_),
                               content_top_offset(),
                               content_bottom_limit())) {
        SetTimer(hwnd_, tooltip_timer_id, tooltip_delay_ms, nullptr);
    }
}

void WindowShell::show_playlist_tooltip() {
    KillTimer(hwnd_, tooltip_timer_id);
    // The row may have changed since the timer started; only its own row shows the tooltip.
    if (overlay_ui_.tooltip_row < 0 ||
        overlay_ui_.tooltip_row != overlay_ui_.hovered_playlist_row ||
        !settings_.playlist_panel_open || any_modal_open(overlay_ui_)) {
        return;
    }
    POINT pt{};
    if (GetCursorPos(&pt) != FALSE && ScreenToClient(hwnd_, &pt) != FALSE) {
        overlay_ui_.tooltip_x = static_cast<float>(pt.x);
        overlay_ui_.tooltip_y = static_cast<float>(pt.y);
    }
    overlay_ui_.tooltip_visible = true;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowShell::hide_playlist_tooltip() {
    KillTimer(hwnd_, tooltip_timer_id);
    if (overlay_ui_.tooltip_visible) {
        overlay_ui_.tooltip_visible = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

// Scrolls the status-bar track info back and forth when it is wider than its space; restarts
// from the beginning whenever the track (not just its elapsed time) changes.
bool WindowShell::update_title_marquee(float dt) {
    const std::wstring text = status_left_info(overlay_ui_);
    const std::wstring key = overlay_ui_.status_notice + L"\n" + overlay_ui_.track_title;
    if (key != marquee_key_) {
        marquee_key_ = key;
        marquee_elapsed_ = 0.0f;
    }
    if (text != marquee_text_ || width_ != marquee_window_w_) {
        marquee_text_ = text;
        marquee_window_w_ = width_;
        const float box = layout_status_bar(static_cast<float>(width_)).title_right - 14.0f;
        marquee_overflow_ =
            std::max(0.0f, track_info_url_text_width(write_factory_.get(), text) - box);
    }
    const bool visible = overlay_ui_.status_reveal > 0.35f && !overlay_ui_.screensaver_active;
    const float target = visible ? marquee_offset(marquee_overflow_, marquee_elapsed_) : 0.0f;
    if (visible && marquee_overflow_ > 0.0f) {
        marquee_elapsed_ += dt;
    }
    if (std::fabs(target - overlay_ui_.title_scroll_px) < 0.25f) {
        return false;
    }
    overlay_ui_.title_scroll_px = target;
    return true;
}

void WindowShell::wake_frame_timer() {
    idle_ticks_ = 0;
    if (!frame_timer_fast_ && hwnd_ != nullptr) {
        frame_timer_fast_ = true;
        SetTimer(hwnd_, frame_timer_id, frame_timer_ms, nullptr);
    }
}

void WindowShell::update_frame_timer_rate(bool redrew) {
    const bool busy = redrew || audio_engine_.is_playing() || audio_engine_.is_loading() ||
                      audio_engine_.is_playlist_loading() || song_lengths_.busy() ||
                      grab_dragging_ || scrollbar_.dragging || hscrollbar_.dragging ||
                      !overlay_ui_.status_notice.empty();
    if (busy) {
        wake_frame_timer();
        return;
    }
    if (frame_timer_fast_ && ++idle_ticks_ >= idle_ticks_before_slowdown) {
        frame_timer_fast_ = false;
        SetTimer(hwnd_, frame_timer_id, idle_timer_ms, nullptr);
    }
}

void WindowShell::on_drop_files(HDROP drop) {
    std::array<wchar_t, MAX_PATH> path = {};
    if (DragQueryFileW(drop, 0, path.data(), static_cast<UINT>(path.size())) > 0) {
        on_drop_path(path.data());
    }
    DragFinish(drop);
}

// A dropped playlist asks whether to load or view it; music plays, anything else opens.
void WindowShell::on_drop_path(const wchar_t* path) {
    if (is_playlist_file_name(path)) {
        pending_drop_path_ = path;
        const std::wstring full(path);
        const std::size_t slash = full.find_last_of(L"\\/");
        overlay_ui_.playlist_drop_label =
            slash == std::wstring::npos ? full : full.substr(slash + 1);
        overlay_ui_.playlist_drop_default = 1;
        overlay_ui_.playlist_drop_modal_open = true;
        overlay_ui_.hovered_modal_control = -1;
        overlay_ui_.open_top_menu = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
    } else if (drop_plays_music(path)) {
        play_local_music(path);
    } else {
        open_file(path);
    }
}

// Runs the Open Playlist choice (1 Load Playlist, 2 Open as Text, anything else cancels) and
// closes the card.
void WindowShell::choose_playlist_drop(int choice) {
    const std::wstring path = pending_drop_path_;
    overlay_ui_.playlist_drop_modal_open = false;
    overlay_ui_.hovered_modal_control = -1;
    pending_drop_path_.clear();
    if (choice == 1) {
        play_local_music(path.c_str());
    } else if (choice == 2) {
        open_file(path.c_str());
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// Open Playlist card: a button, the close button or a click outside (cancel).
void WindowShell::press_playlist_drop_modal(float fx, float fy) {
    const int hit = hit_test_playlist_drop_modal(
        static_cast<float>(width_), static_cast<float>(height_), fx, fy);
    if (hit == -2 || hit == 0 || hit == 3) {
        choose_playlist_drop(3);
    } else if (hit == 1 || hit == 2) {
        choose_playlist_drop(hit);
    }
}

// Keys while the Open Playlist card is open: Enter runs the default button, Tab / Left / Right
// move it, Esc cancels; other keys are ignored. Always true (the card takes every key).
bool WindowShell::handle_playlist_drop_key(WPARAM key, bool shift_down) {
    int& def = overlay_ui_.playlist_drop_default;
    if (key == VK_RETURN) {
        choose_playlist_drop(def);
    } else if (key == VK_ESCAPE) {
        choose_playlist_drop(3);
    } else if (key == VK_RIGHT || (key == VK_TAB && !shift_down)) {
        def = def % 3 + 1;
        InvalidateRect(hwnd_, nullptr, FALSE);
    } else if (key == VK_LEFT || (key == VK_TAB && shift_down)) {
        def = (def + 1) % 3 + 1;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
    return true;
}

// A dropped file plays when the player takes it, unless it is ANSI art that only shares a music
// extension (".ice" is also an Ice Tracker module): text content with ANSI codes is a document.
bool WindowShell::drop_plays_music(const wchar_t* path) {
    if (!ShellAudioEngine::is_playable_music_file(path)) {
        return false;
    }
    Document doc;
    return !(load_document_file_checked(path, doc) == DocumentLoad::ok && doc.ansi);
}

void WindowShell::show_unsupported_file(const wchar_t* path) {
    show_message_box(L"Unsupported File", extract_filename(path), unsupported_file_text);
}

bool WindowShell::screensaver_grace_elapsed() const noexcept {
    return (GetTickCount64() - screensaver_entered_ms_) >= 1000ULL;
}

void WindowShell::toggle_screensaver(bool enable) {
    if (overlay_ui_.screensaver_active == enable) {
        return;
    }
    overlay_ui_.screensaver_active = enable;
    document_view_.set_water_enabled(!enable); // no pointer, no water in Screensaver Mode
    last_mouse_x_ = -1;
    last_mouse_y_ = -1;
    if (enable) {
        screensaver_entered_ms_ = GetTickCount64();
        GetWindowRect(hwnd_, &pre_screensaver_rect_);
        overlay_ui_.playback_playing = true;
        const int sw = GetSystemMetrics(SM_CXSCREEN);
        const int sh = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(hwnd_, HWND_TOP, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        SetWindowPos(hwnd_,
                     HWND_NOTOPMOST,
                     pre_screensaver_rect_.left,
                     pre_screensaver_rect_.top,
                     pre_screensaver_rect_.right - pre_screensaver_rect_.left,
                     pre_screensaver_rect_.bottom - pre_screensaver_rect_.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    size_changed_ = true;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// Toggles the Effects menu entry `index`; colouring animated effects replace each other.
void WindowShell::sync_ansi_state() {
    set_ansi_ui(overlay_ui_, document_view_.document());
}

// Invert and the font choice do not apply to ANSI art (always its colours, the VGA font).
bool WindowShell::action_disabled_for_ansi(ShellActionId action) noexcept {
    const int a = static_cast<int>(action);
    return action == ShellActionId::view_invert ||
           (a >= static_cast<int>(ShellActionId::view_font_modern) &&
            a <= static_cast<int>(ShellActionId::view_font_amiga));
}

void WindowShell::toggle_effect_at(std::size_t index) {
    const auto& toggles = effect_toggles();
    if (index >= toggles.size() || (overlay_ui_.ansi_document && is_colouring_toggle(index))) {
        return; // ANSI art keeps its colours: colouring effects cannot be switched
    }
    bool Settings::* flag = toggles[index].flag;
    toggle_effect(settings_, flag);
    const auto& colors = color_effect_flags();
    if (settings_.*flag && std::find(colors.begin(), colors.end(), flag) != colors.end()) {
        document_view_.set_effect_background(true); // a newly enabled effect shows its background
    }
    if (flag == &Settings::fx_matrix_reveal && settings_.fx_matrix_reveal) {
        document_view_.trigger_matrix_reveal();
    }
    document_view_.set_settings(settings_);
    wake_frame_timer();
    persist_settings();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowShell::execute_action(ShellActionId action) {
    if (overlay_ui_.ansi_document && action_disabled_for_ansi(action)) {
        return;
    }
    ActionOutcome outcome = run_file_action(action);
    if (outcome == ActionOutcome::not_mine) {
        outcome = run_view_action(action);
    }
    if (outcome == ActionOutcome::not_mine) {
        outcome = run_playback_action(action);
    }
    if (outcome == ActionOutcome::not_mine) {
        outcome = run_window_action(action);
    }
    if (outcome == ActionOutcome::done) {
        return;
    }
    document_view_.set_settings(settings_);
    clamp_scroll();
    persist_settings();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// File menu: open, export, close, recent files, tray and exit.
WindowShell::ActionOutcome WindowShell::run_file_action(ShellActionId action) {
    switch (action) {
    case ShellActionId::file_open:
        open_file_dialog();
        return ActionOutcome::refresh;
    case ShellActionId::file_export_png:
        export_png_dialog();
        return ActionOutcome::refresh;
    case ShellActionId::file_close:
        reset_to_start_document();
        document_path_.clear();
        window_title_ = L"pmNFO";
        scroll_model_ = {};
        SetWindowTextW(hwnd_, window_title_.c_str());
        return ActionOutcome::refresh;
    case ShellActionId::file_clear_recent:
        settings_.recent_files.clear();
        persist_settings();
        return ActionOutcome::refresh;
    case ShellActionId::file_minimize_tray:
        tray_controller_.enter_tray_mode(settings_);
        return ActionOutcome::refresh;
    case ShellActionId::file_exit:
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return ActionOutcome::refresh;
    default:
        break;
    }
    if (action < ShellActionId::file_recent_0 || action > ShellActionId::file_recent_9) {
        return ActionOutcome::not_mine;
    }
    const std::size_t idx = static_cast<std::size_t>(
        static_cast<int>(action) - static_cast<int>(ShellActionId::file_recent_0));
    if (idx < settings_.recent_files.size()) {
        const std::wstring path = settings_.recent_files[idx];
        open_file(path.c_str());
    }
    return ActionOutcome::refresh;
}

// View menu: fonts, pixel-perfect, invert, palettes, zoom and search.
WindowShell::ActionOutcome WindowShell::run_view_action(ShellActionId action) {
    switch (action) {
    case ShellActionId::view_font_modern:
        settings_.font = FontPreset::modern;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_cascadia:
        settings_.font = FontPreset::cascadia_mono;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_jetbrains:
        settings_.font = FontPreset::jetbrains_mono;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_monaspace:
        settings_.font = FontPreset::monaspace_neon;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_ibm_plex:
        settings_.font = FontPreset::ibm_plex_mono;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_anonymous:
        settings_.font = FontPreset::anonymous_pro;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_comic:
        settings_.font = FontPreset::comic_mono;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_fantasma:
        settings_.font = FontPreset::fantasma;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_fira_code:
        settings_.font = FontPreset::fira_code;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_meslo:
        settings_.font = FontPreset::meslo_lgs_nf;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_classic_pc:
        settings_.font = FontPreset::classic_pc;
        return ActionOutcome::refresh;
    case ShellActionId::view_font_amiga:
        settings_.font = FontPreset::amiga;
        return ActionOutcome::refresh;
    case ShellActionId::view_pixel_perfect:
        settings_.pixel_perfect = !settings_.pixel_perfect;
        return ActionOutcome::refresh;
    case ShellActionId::view_invert:
        settings_.inverted = !settings_.inverted;
        return ActionOutcome::refresh;
    case ShellActionId::view_palette_next:
        cycle_palette(1);
        return ActionOutcome::done;
    case ShellActionId::view_palette_prev:
        cycle_palette(-1);
        return ActionOutcome::done;
    case ShellActionId::view_zoom_in:
        settings_.zoom_percent = std::min(400, settings_.zoom_percent + 25);
        return ActionOutcome::refresh;
    case ShellActionId::view_zoom_out:
        settings_.zoom_percent = std::max(25, settings_.zoom_percent - 25);
        return ActionOutcome::refresh;
    case ShellActionId::view_zoom_reset:
        settings_.zoom_percent = 100;
        return ActionOutcome::refresh;
    case ShellActionId::view_find:
        overlay_ui_.search_visible = !overlay_ui_.search_visible;
        if (!overlay_ui_.search_visible) {
            document_view_.set_search_query(L"");
        }
        return ActionOutcome::refresh;
    default:
        return ActionOutcome::not_mine;
    }
}

// Playback menu and status-bar controls: play, pause, stop, next, previous, shuffle,
// playlist panel, volume and track information.
WindowShell::ActionOutcome WindowShell::run_playback_action(ShellActionId action) {
    switch (action) {
    case ShellActionId::playback_toggle:
        if (audio_engine_.is_playing()) {
            audio_engine_.pause();
            sync_audio_metadata();
        } else if (audio_engine_.has_active_decoder()) {
            audio_engine_.play(settings_);
            sync_audio_metadata();
        } else if (settings_.playlist_source == PlaylistSource::online_url &&
                   overlay_ui_.playlist_items.empty() && !settings_.online_playlist_url.empty() &&
                   !audio_engine_.is_playlist_loading()) {
            request_reload_online_playlist();
        } else if (!overlay_ui_.playlist_items.empty() || audio_engine_.is_playlist_loading()) {
            start_playlist_playback();
        }
        return ActionOutcome::refresh;
    case ShellActionId::playback_play:
        if (audio_engine_.has_active_decoder()) {
            audio_engine_.play(settings_);
            sync_audio_metadata();
        } else if (settings_.playlist_source == PlaylistSource::online_url &&
                   overlay_ui_.playlist_items.empty() && !settings_.online_playlist_url.empty() &&
                   !audio_engine_.is_playlist_loading()) {
            request_reload_online_playlist();
        } else if (!overlay_ui_.playlist_items.empty() || audio_engine_.is_playlist_loading()) {
            start_playlist_playback();
        }
        return ActionOutcome::refresh;
    case ShellActionId::playback_pause:
        audio_engine_.pause();
        sync_audio_metadata();
        return ActionOutcome::refresh;
    case ShellActionId::playback_stop:
        audio_engine_.stop();
        sync_audio_metadata();
        return ActionOutcome::refresh;
    case ShellActionId::playback_prev:
        if (settings_.playlist_source == PlaylistSource::online_url &&
            overlay_ui_.playlist_items.empty() && !settings_.online_playlist_url.empty()) {
            request_reload_online_playlist();
        } else if (!overlay_ui_.playlist_items.empty()) {
            advance_to_next_playable(audio_engine_.current_track_index(), false);
        }
        return ActionOutcome::refresh;
    case ShellActionId::playback_next:
        if (settings_.playlist_source == PlaylistSource::online_url &&
            overlay_ui_.playlist_items.empty() && !settings_.online_playlist_url.empty()) {
            request_reload_online_playlist();
        } else if (!overlay_ui_.playlist_items.empty()) {
            advance_to_next_playable(audio_engine_.current_track_index(), true);
        }
        return ActionOutcome::refresh;
    case ShellActionId::playback_shuffle_toggle:
        settings_.shuffle_mode = !settings_.shuffle_mode;
        return ActionOutcome::refresh;
    case ShellActionId::playback_playlist_toggle:
        settings_.playlist_panel_open = !settings_.playlist_panel_open;
        hide_playlist_tooltip();
        if (settings_.playlist_panel_open) {
            refresh_playlist_view();
        }
        clamp_scroll();
        return ActionOutcome::refresh;
    case ShellActionId::playback_vol_up:
        audio_engine_.set_volume(audio_engine_.volume() + 10);
        settings_.volume_percent = audio_engine_.volume();
        overlay_ui_.volume_percent = audio_engine_.volume();
        return ActionOutcome::refresh;
    case ShellActionId::playback_vol_down:
        audio_engine_.set_volume(audio_engine_.volume() - 10);
        settings_.volume_percent = audio_engine_.volume();
        overlay_ui_.volume_percent = audio_engine_.volume();
        return ActionOutcome::refresh;
    case ShellActionId::playback_track_info:
        sync_audio_metadata();
        overlay_ui_.track_info_modal_open = true;
        overlay_ui_.settings_modal_open = false;
        overlay_ui_.about_modal_open = false;
        overlay_ui_.network_consent_modal_open = false;
        return ActionOutcome::refresh;
    default:
        return ActionOutcome::not_mine;
    }
}

// Effects toggles, Screensaver Mode, Settings, About, the bar pins and the theme.
WindowShell::ActionOutcome WindowShell::run_window_action(ShellActionId action) {
    switch (action) {
    case ShellActionId::effects_screensaver:
        toggle_screensaver(!overlay_ui_.screensaver_active);
        return ActionOutcome::done;
    case ShellActionId::settings_open:
        overlay_ui_.settings_modal_open = true;
        overlay_ui_.settings_scroll_px = 0.0f;
        overlay_ui_.about_modal_open = false;
        overlay_ui_.track_info_modal_open = false;
        overlay_ui_.palette_dropdown_open = false;
        overlay_ui_.font_dropdown_open = false;
        return ActionOutcome::refresh;
    case ShellActionId::about_open:
        overlay_ui_.about_modal_open = true;
        overlay_ui_.about_scroll_px = 0.0f;
        overlay_ui_.settings_modal_open = false;
        overlay_ui_.track_info_modal_open = false;
        overlay_ui_.network_consent_modal_open = false;
        overlay_ui_.palette_dropdown_open = false;
        overlay_ui_.font_dropdown_open = false;
        return ActionOutcome::refresh;
    case ShellActionId::settings_pin_menu:
        settings_.pin_menu_bar = !settings_.pin_menu_bar;
        if (!settings_.pin_menu_bar) {
            overlay_ui_.menu_forced_by_alt = false;
            overlay_ui_.open_top_menu = -1;
        }
        return ActionOutcome::refresh;
    case ShellActionId::settings_pin_status:
        settings_.pin_status_bar = !settings_.pin_status_bar;
        return ActionOutcome::refresh;
    case ShellActionId::settings_theme_toggle:
        settings_.theme = (settings_.theme == UiTheme::dark) ? UiTheme::light : UiTheme::dark;
        return ActionOutcome::refresh;
    default:
        if (action >= ShellActionId::effects_toggle_0 &&
            action <= ShellActionId::effects_toggle_last) {
            toggle_effect_at(static_cast<std::size_t>(
                static_cast<int>(action) - static_cast<int>(ShellActionId::effects_toggle_0)));
            return ActionOutcome::done;
        }
        return ActionOutcome::not_mine;
    }
}

void WindowShell::open_file_dialog() {
    std::array<wchar_t, MAX_PATH> file_buf = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"NFO, DIZ & ANSI Files (*.nfo;*.diz;*.ans;*.asc;*.ice;*.txt)\0"
                      L"*.nfo;*.diz;*.ans;*.asc;*.ice;*.txt\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf.data();
    ofn.nMaxFile = static_cast<DWORD>(file_buf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn) != FALSE) {
        open_file(file_buf.data());
    }
}

Document WindowShell::start_document() const {
    return make_start_document(settings_);
}

void WindowShell::reset_to_start_document() {
    document_view_.set_document(start_document());
    sync_ansi_state();
    scroll_model_ = {};
    scroll_x_ = 0.0f;
    scroll_vx_ = 0.0f;
}

void WindowShell::on_song_lengths_changed() {
    overlay_ui_.song_lengths_text = describe_song_length_status(song_lengths_.status());
    std::shared_ptr<const SidLengthDb> db = song_lengths_.database();
    if (db != applied_song_lengths_) {
        applied_song_lengths_ = db;
        audio_engine_.set_sid_length_db(std::move(db));
    }
}

void WindowShell::step_subtune(int delta) {
    if (audio_engine_.step_item(delta)) {
        sync_audio_metadata();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void WindowShell::show_message_box(const std::wstring& title,
                                   const std::wstring& heading,
                                   const std::wstring& body) {
    overlay_ui_.message_title = title;
    overlay_ui_.message_heading = heading;
    overlay_ui_.message_body = body;
    overlay_ui_.message_modal_open = true;
    overlay_ui_.hovered_modal_control = -1;
    overlay_ui_.open_top_menu = -1;
}

void WindowShell::close_message_box() {
    overlay_ui_.message_modal_open = false;
    overlay_ui_.hovered_modal_control = -1;
}

void WindowShell::show_status_notice(const std::wstring& text) {
    constexpr ULONGLONG notice_duration_ms = 5000;
    overlay_ui_.status_notice = text;
    status_notice_until_ms_ = GetTickCount64() + notice_duration_ms;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowShell::export_png_dialog() {
    std::wstring default_name = L"pmNFO";
    if (!document_path_.empty()) {
        const std::size_t slash = document_path_.find_last_of(L"\\/");
        default_name =
            (slash == std::wstring::npos) ? document_path_ : document_path_.substr(slash + 1);
        const std::size_t dot = default_name.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            default_name.resize(dot);
        }
    }
    default_name += L".png";

    std::array<wchar_t, MAX_PATH> file_buf = {};
    const std::size_t copy_len = std::min(default_name.size(), file_buf.size() - 1);
    std::copy_n(default_name.begin(), copy_len, file_buf.begin());

    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"PNG Images (*.png)\0*.png\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf.data();
    ofn.nMaxFile = static_cast<DWORD>(file_buf.size());
    ofn.lpstrDefExt = L"png";
    ofn.lpstrTitle = L"Export to PNG";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn) == FALSE) {
        return; // cancelled (or dialog failure): nothing is written
    }

    std::wstring error;
    const ThemeColors colors = resolve_theme(settings_.theme == UiTheme::dark);
    const ExportEffects effects{document_view_.effect_time(), document_view_.effect_background()};
    if (export_document_png(
            document_view_.document(), settings_, colors, effects, file_buf.data(), error)) {
        show_status_notice(L"Exported to " + std::wstring(file_buf.data()));
        return;
    }
    show_status_notice(L"PNG export failed");
    const std::wstring message = L"Could not export the document to PNG.\n\n" + error;
    MessageBoxW(hwnd_, message.c_str(), L"Export to PNG", MB_OK | MB_ICONERROR);
}

void WindowShell::open_playlist_dialog() {
    std::array<wchar_t, MAX_PATH> file_buf = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter =
        L"Playlists & Demoscene Music "
        L"(*.m3u;*.pls;*.mod;*.xm;*.s3m;*.it;*.sid;*.spc;*.nsf;*.vgz;*.mp3;*.ogg;*.zip)\0"
        L"*.m3u;*.m3u8;*.pls;*.txt;*.mod;*.xm;*.s3m;*.it;*.mptm;*.med;*.stm;*.669;*.mo3;"
        L"*.sid;*.spc;*.nsf;*.nsfe;*.gbs;*.vgz;*.vgm;*.gym;*.sap;*.ay;"
        L"*.mp3;*.ogg;*.wav;*.flac;*.zip\0"
        L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf.data();
    ofn.nMaxFile = static_cast<DWORD>(file_buf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn) != FALSE) {
        play_local_music(file_buf.data()); // also from the "+" button
    }
}

void WindowShell::play_local_music(const wchar_t* path) {
    settings_.playlist_source = PlaylistSource::local_file;
    settings_.local_playlist_path = path;
    persist_settings();
    audio_engine_.reload_playlist(settings_);
    // The playlist thread loads the entries; playback starts in on_playlist_ready().
    autoplay_after_playlist_load_ = true;
    refresh_playlist_view();
    overlay_ui_.active_playlist_index = 0;
    overlay_ui_.playlist_scroll_px = 0.0f;
    sync_audio_metadata();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowShell::paste_online_playlist_url() {
    if (OpenClipboard(hwnd_) == FALSE) {
        return;
    }
    constexpr std::size_t max_url_chars = 2048; // longer clipboard text is not a playlist URL
    std::wstring url;
    HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
    if (hdata != nullptr) {
        if (const auto* wtext = static_cast<const wchar_t*>(GlobalLock(hdata))) {
            const std::size_t limit = GlobalSize(hdata) / sizeof(wchar_t);
            const std::size_t len = wcsnlen(wtext, std::min(limit, max_url_chars + 1));
            if (len <= max_url_chars) {
                url.assign(wtext, len);
            }
            GlobalUnlock(hdata); // always: an empty text was locked too
        }
    }
    CloseClipboard();
    while (!url.empty() && (url.back() == L'\r' || url.back() == L'\n' || url.back() == L' ')) {
        url.pop_back();
    }
    if (!url.empty()) {
        settings_.online_playlist_url = url;
        persist_settings();
        request_reload_online_playlist();
    }
}

void WindowShell::copy_text_to_clipboard(const std::wstring& text) {
    if (text.empty() || OpenClipboard(hwnd_) == FALSE) {
        return;
    }
    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem != nullptr) {
        void* locked = GlobalLock(mem);
        if (locked != nullptr) {
            std::memcpy(locked, text.c_str(), bytes);
            GlobalUnlock(mem);
            // On success the clipboard owns the memory; on failure it is still ours to free.
            if (SetClipboardData(CF_UNICODETEXT, mem) == nullptr) {
                GlobalFree(mem);
            }
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void WindowShell::copy_selection_to_clipboard() {
    if (overlay_ui_.track_info_modal_open && overlay_ui_.url_sel_start != overlay_ui_.url_sel_end) {
        const std::size_t s0 = std::min(overlay_ui_.url_sel_start, overlay_ui_.url_sel_end);
        const std::size_t s1 =
            std::min(std::max(overlay_ui_.url_sel_start, overlay_ui_.url_sel_end),
                     overlay_ui_.track_url.size());
        if (s1 > s0) {
            copy_text_to_clipboard(overlay_ui_.track_url.substr(s0, s1 - s0));
            return;
        }
    }
    copy_text_to_clipboard(document_view_.selected_wstring());
}

void WindowShell::sync_audio_metadata() {
    overlay_ui_.playback_playing = audio_engine_.is_playing();
    overlay_ui_.playback_loading = audio_engine_.is_loading();
    overlay_ui_.volume_percent = audio_engine_.volume();
    const auto info = audio_engine_.track_info();
    // Keep a selection in the Source box while only other metadata (e.g. a length) changes.
    const bool source_changed = info.source_url != overlay_ui_.track_url;
    overlay_ui_.track_title = info.title;
    overlay_ui_.track_artist = info.artist;
    overlay_ui_.track_format = info.format;
    overlay_ui_.track_url = info.source_url;
    overlay_ui_.track_member = info.archive_member;
    overlay_ui_.track_album = info.album;
    overlay_ui_.track_duration_sec = info.duration_sec;
    overlay_ui_.track_elapsed_sec = audio_engine_.elapsed_seconds();
    overlay_ui_.track_progress_ratio = audio_engine_.progress_ratio();
    const ItemState items = audio_engine_.item_state();
    overlay_ui_.subtune_index = items.current;
    overlay_ui_.subtune_count = audio_engine_.has_active_decoder() ? items.count : 0;
    refresh_playlist_view();
    if (source_changed) {
        overlay_ui_.url_scroll_px = 0.0f;
        overlay_ui_.url_sel_start = 0;
        overlay_ui_.url_sel_end = 0;
    }
}

void WindowShell::refresh_playlist_view() {
    if (settings_.online_music_consent == OnlineMusicConsent::disabled_skip) {
        audio_engine_.block_remote_entries(settings_);
    }
    overlay_ui_.playlist_items = audio_engine_.playlist_snapshot(settings_);
    overlay_ui_.active_playlist_index = audio_engine_.current_track_index();
    overlay_ui_.playlist_loading = audio_engine_.is_playlist_loading();
}

void WindowShell::on_playlist_ready() {
    refresh_playlist_view();
    const bool autoplay = autoplay_after_playlist_load_;
    autoplay_after_playlist_load_ = false;
    if (autoplay && !overlay_ui_.playlist_items.empty()) {
        start_playlist_playback();
    }
    sync_audio_metadata();
    const std::wstring fetch_error = audio_engine_.playlist_error();
    if (overlay_ui_.playlist_items.empty() && !fetch_error.empty()) {
        show_status_notice(L"Playlist could not be loaded: " + fetch_error);
    }
}

void WindowShell::apply_online_mode_change() {
    pending_online_action_ = PendingOnlineAction::none;
    overlay_ui_.network_consent_modal_open = false;
    audio_engine_.set_remote_fetch_allowed(settings_.online_music_consent ==
                                           OnlineMusicConsent::always_allow);
    if (settings_.online_music_consent != OnlineMusicConsent::disabled_skip) {
        audio_engine_.clear_blocks(EntryBlockReason::remote_disabled);
    }
    refresh_playlist_view();
}

void WindowShell::open_consent_modal(PendingOnlineAction action,
                                     std::size_t index,
                                     const std::wstring& label) {
    pending_online_action_ = action;
    pending_online_index_ = index;
    overlay_ui_.pending_consent_label = label;
    overlay_ui_.network_consent_modal_open = true;
    overlay_ui_.settings_modal_open = false;
    overlay_ui_.about_modal_open = false;
    overlay_ui_.track_info_modal_open = false;
}

void WindowShell::stop_no_playable_tracks() {
    audio_engine_.stop();
    sync_audio_metadata();
    overlay_ui_.track_title = L"No playable tracks in playlist";
    overlay_ui_.track_artist.clear();
}

bool WindowShell::start_playlist_track(std::size_t index) {
    const bool ok = audio_engine_.play_index(settings_, index);
    sync_audio_metadata();
    return ok;
}

bool WindowShell::request_play_index(std::size_t index, PlayRequestOrigin origin) {
    const std::size_t count = audio_engine_.playlist_size(settings_);
    if (count == 0) {
        return false;
    }
    index %= count;
    // Each pass either starts/prompts (returns) or blocks/skips one entry, so 2 * count passes
    // are enough to visit every entry; afterwards nothing is playable (cycle guard).
    for (std::size_t pass = 0; pass <= count * 2; ++pass) {
        const EntryBlockReason reason = audio_engine_.entry_block_reason(settings_, index);
        if (reason == EntryBlockReason::load_failed && origin == PlayRequestOrigin::user) {
            audio_engine_.block_entry(index, EntryBlockReason::none); // explicit retry
        } else if (reason != EntryBlockReason::none) {
            const std::optional<std::size_t> next =
                audio_engine_.next_playable(settings_, index, true);
            if (!next.has_value()) {
                break;
            }
            index = *next;
            continue;
        }
        if (!audio_engine_.is_entry_remote(settings_, index)) {
            return start_playlist_track(index);
        }
        switch (decide_remote(settings_.online_music_consent)) {
        case RemoteDecision::play:
            return start_playlist_track(index);
        case RemoteDecision::prompt:
            open_consent_modal(PendingOnlineAction::play_index,
                               index,
                               audio_engine_.entry_display_name(settings_, index));
            return false;
        case RemoteDecision::skip:
            audio_engine_.block_entry(
                index, EntryBlockReason::remote_disabled, L"Online playback disabled in Settings");
            refresh_playlist_view();
            break;
        }
    }
    stop_no_playable_tracks();
    return false;
}

bool WindowShell::advance_to_next_playable(std::size_t from, bool forward) {
    const std::optional<std::size_t> next = audio_engine_.next_playable(settings_, from, forward);
    if (!next.has_value()) {
        stop_no_playable_tracks();
        return false;
    }
    return request_play_index(*next, PlayRequestOrigin::automatic);
}

void WindowShell::start_playlist_playback() {
    const std::size_t count = audio_engine_.playlist_size(settings_);
    if (count == 0) {
        // Still loading: start as soon as the entries arrive.
        autoplay_after_playlist_load_ = audio_engine_.is_playlist_loading();
        sync_audio_metadata();
        return;
    }
    // Without shuffle start from the first playable entry (search wraps from the last one).
    const std::size_t from =
        settings_.shuffle_mode ? audio_engine_.current_track_index() : count - 1;
    advance_to_next_playable(from, true);
}

void WindowShell::request_reload_online_playlist() {
    const std::wstring& url = settings_.online_playlist_url;
    if (url.empty() || !is_remote_source(url)) {
        audio_engine_.reload_playlist(settings_);
        refresh_playlist_view();
        overlay_ui_.playlist_scroll_px = 0.0f;
        sync_audio_metadata();
        return;
    }
    switch (decide_remote(settings_.online_music_consent)) {
    case RemoteDecision::play:
        pending_online_action_ = PendingOnlineAction::reload_online_playlist;
        execute_pending_online_action();
        return;
    case RemoteDecision::prompt:
        open_consent_modal(PendingOnlineAction::reload_online_playlist, 0, url);
        return;
    case RemoteDecision::skip:
        audio_engine_.reload_playlist(settings_);
        refresh_playlist_view();
        sync_audio_metadata();
        overlay_ui_.track_title = L"Online playback is disabled in Settings";
        overlay_ui_.track_artist.clear();
        return;
    }
}

void WindowShell::execute_pending_online_action() {
    const PendingOnlineAction act = pending_online_action_;
    const std::size_t idx = pending_online_index_;
    pending_online_action_ = PendingOnlineAction::none;
    if (act == PendingOnlineAction::play_index) {
        // The user approved exactly this track; the mode itself is unchanged.
        start_playlist_track(idx);
    } else if (act == PendingOnlineAction::reload_online_playlist) {
        // Approved fetch: download on the playlist thread, start playback once it arrives.
        audio_engine_.reload_playlist(settings_, true);
        autoplay_after_playlist_load_ = true;
        refresh_playlist_view();
        overlay_ui_.playlist_scroll_px = 0.0f;
        sync_audio_metadata();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void WindowShell::skip_pending_online_action() {
    const PendingOnlineAction act = pending_online_action_;
    const std::size_t idx = pending_online_index_;
    pending_online_action_ = PendingOnlineAction::none;
    if (act != PendingOnlineAction::play_index) {
        return;
    }
    const std::optional<std::size_t> next = audio_engine_.next_playable(settings_, idx, true);
    if (next.has_value() && *next != idx) {
        request_play_index(*next, PlayRequestOrigin::automatic);
    }
}

void WindowShell::cycle_palette(int direction) {
    if (overlay_ui_.ansi_document) {
        return; // ANSI art keeps its own colours
    }
    const auto& table = palettes();
    std::size_t idx = 0;
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (table[i].name == settings_.palette_name) {
            idx = i;
            break;
        }
    }
    idx = (direction > 0) ? ((idx + 1) % table.size()) : ((idx + table.size() - 1) % table.size());
    settings_.palette_name = table[idx].name;
    document_view_.set_effect_background(false); // the user's palette wins
    document_view_.set_settings(settings_);
    persist_settings();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowShell::cycle_font_size() {
    if (settings_.zoom_percent < 115) {
        settings_.zoom_percent = 125;
    } else if (settings_.zoom_percent < 140) {
        settings_.zoom_percent = 150;
    } else if (settings_.zoom_percent < 185) {
        settings_.zoom_percent = 200;
    } else {
        settings_.zoom_percent = 100;
    }
    document_view_.set_settings(settings_);
    clamp_scroll();
    persist_settings();
}

void WindowShell::cycle_scroll_speed() {
    const int next = (static_cast<int>(settings_.scroll_speed) + 1) % 4;
    settings_.scroll_speed = static_cast<ScrollSpeed>(next);
    persist_settings();
}

float WindowShell::auto_scroll_speed_px() const noexcept {
    switch (settings_.scroll_speed) {
    case ScrollSpeed::slow:
        return 0.45f;
    case ScrollSpeed::fast:
        return 1.65f;
    case ScrollSpeed::turbo:
        return 3.20f;
    default:
        return 0.90f;
    }
}

void WindowShell::add_recent_file(const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    auto& recent = settings_.recent_files;
    recent.erase(std::remove(recent.begin(), recent.end(), path), recent.end());
    recent.insert(recent.begin(), path);
    if (recent.size() > 10) {
        recent.resize(10);
    }
    persist_settings();
}

void WindowShell::persist_settings() {
    if (probe_mode_ && !probe_persists_) {
        return; // diagnostics runs never overwrite the user's settings
    }
    if (hwnd_ != nullptr && !maximized_ && !overlay_ui_.screensaver_active &&
        IsIconic(hwnd_) == FALSE) {
        RECT rc = {};
        if (GetWindowRect(hwnd_, &rc) != FALSE) {
            settings_.window_x = rc.left;
            settings_.window_y = rc.top;
            settings_.window_width = rc.right - rc.left;
            settings_.window_height = rc.bottom - rc.top;
        }
    }
    sanitize_settings(settings_);
    // Write only what this window changed, on top of the file as it is now: another pmNFO window
    // may have saved settings since this one loaded them (for example Always Allow).
    const std::string baseline_text = settings_to_text(settings_baseline_);
    const std::string own_text = settings_to_text(settings_);
    const std::wstring path = default_settings_path();
    const std::optional<std::string> disk = path.empty() ? std::nullopt : read_text_file(path);
    Settings merged;
    settings_from_text(merge_settings_text(disk.value_or(baseline_text), baseline_text, own_text),
                       merged);
    const bool adopted = settings_to_text(merged) != own_text;
    settings_ = merged;
    if (save_default_settings(settings_)) {
        settings_baseline_ = settings_;
    }
    if (adopted) {
        apply_adopted_settings();
    }
}

// Settings saved by another window were taken over while saving: refresh what depends on them.
void WindowShell::apply_adopted_settings() {
    document_view_.set_settings(settings_);
    sync_ansi_state();
    audio_engine_.set_remote_fetch_allowed(settings_.online_music_consent ==
                                           OnlineMusicConsent::always_allow);
    if (settings_.online_music_consent != OnlineMusicConsent::disabled_skip) {
        audio_engine_.clear_blocks(EntryBlockReason::remote_disabled);
    }
    if (hwnd_ != nullptr) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void WindowShell::clamp_scroll() noexcept {
    const float max_scroll = std::max(0.0f, document_view_.content_height() - viewport_height());
    scroll_model_.offset_px = std::clamp(scroll_model_.offset_px, 0.0f, max_scroll);
    const float max_scroll_x =
        std::max(0.0f, document_view_.content_width() - content_view_width());
    scroll_x_ = std::clamp(scroll_x_, 0.0f, max_scroll_x);
}

float WindowShell::content_top_offset() const noexcept {
    if (overlay_ui_.screensaver_active) {
        return 0.0f;
    }
    return titlebar_height + 1.0f + (settings_.pin_menu_bar ? menubar_height : 0.0f);
}

float WindowShell::content_bottom_limit() const noexcept {
    if (overlay_ui_.screensaver_active) {
        return static_cast<float>(height_);
    }
    return static_cast<float>(height_) - (settings_.pin_status_bar ? statusbar_height : 0.0f);
}

float WindowShell::content_view_width() const noexcept {
    if (settings_.playlist_panel_open && !overlay_ui_.screensaver_active) {
        return std::max(240.0f, static_cast<float>(width_) - playlist_panel_width);
    }
    return static_cast<float>(width_);
}

float WindowShell::viewport_height() const noexcept {
    return std::max(0.0f, content_bottom_limit() - content_top_offset());
}

float WindowShell::track_top() const noexcept {
    return content_top_offset() + scrollbar_track_margin;
}

float WindowShell::track_height() const noexcept {
    return std::max(0.0f, viewport_height() - scrollbar_track_margin * 2.0f);
}

float WindowShell::htrack_left() const noexcept {
    return scrollbar_track_margin;
}

float WindowShell::htrack_width() const noexcept {
    return std::max(0.0f, content_view_width() - scrollbar_track_margin * 2.0f - 14.0f);
}

void WindowShell::draw_frame() {
    const bool is_dark = (settings_.theme == UiTheme::dark);
    const ThemeColors colors = resolve_theme(is_dark);
    const float fwidth = static_cast<float>(width_);
    const float fheight = static_cast<float>(height_);
    const float view_w = content_view_width();

    render_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    if (rounded_geometry_.get()) {
        const D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(
            D2D1::InfiniteRect(), rounded_geometry_.get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        render_target_->PushLayer(params, layer_.get());
    }

    ComPtr<ID2D1SolidColorBrush> bg;
    if (SUCCEEDED(render_target_->CreateSolidColorBrush(to_d2d_color(colors.bg, 1.0f), bg.put()))) {
        render_target_->FillRectangle(D2D1::RectF(0.0f, 0.0f, fwidth, fheight), bg.get());
    }

    document_view_.render(render_target_.get(),
                          write_factory_.get(),
                          colors,
                          view_w,
                          content_top_offset(),
                          content_bottom_limit(),
                          scroll_x_,
                          scroll_model_.offset_px,
                          overlay_ui_.screensaver_active);

    if (!overlay_ui_.screensaver_active) {
        const ContentColors content_cols = resolve_content_colors(settings_, colors);
        const float active_status_h =
            settings_.pin_status_bar ? 0.0f : (overlay_ui_.status_reveal * statusbar_height);
        const float hbar_bottom = content_bottom_limit() - active_status_h;

        update_scrollbar_geometry(scrollbar_,
                                  document_view_.content_height(),
                                  viewport_height(),
                                  scroll_model_.offset_px,
                                  track_top(),
                                  track_height());
        draw_scrollbar(
            render_target_.get(), content_cols.bg, scrollbar_, view_w, track_top(), track_height());

        update_hscrollbar_geometry(hscrollbar_,
                                   document_view_.content_width(),
                                   view_w,
                                   scroll_x_,
                                   htrack_left(),
                                   htrack_width());
        draw_hscrollbar(render_target_.get(),
                        content_cols.bg,
                        hscrollbar_,
                        hbar_bottom,
                        htrack_left(),
                        htrack_width());

        draw_overlay_bars_and_modals(render_target_.get(),
                                     write_factory_.get(),
                                     colors,
                                     settings_,
                                     overlay_ui_,
                                     document_view_.search_query(),
                                     document_view_.current_match_index(),
                                     document_view_.search_matches().size(),
                                     fwidth,
                                     fheight);

        draw_titlebar(render_target_.get(),
                      d2d_factory_.get(),
                      write_factory_.get(),
                      colors,
                      window_title_.c_str(),
                      maximized_,
                      is_dark,
                      hovered_button_,
                      pressed_button_);
    }

    if (rounded_geometry_.get()) {
        if (!overlay_ui_.screensaver_active) {
            ComPtr<ID2D1SolidColorBrush> border;
            if (SUCCEEDED(render_target_->CreateSolidColorBrush(to_d2d_color(colors.border, 1.0f),
                                                                border.put()))) {
                render_target_->DrawGeometry(rounded_geometry_.get(), border.get(), 1.0f);
            }
        }
        render_target_->PopLayer();
    }
}

void WindowShell::on_paint() {
    ++paint_count_;
    PAINTSTRUCT ps = {};
    BeginPaint(hwnd_, &ps);

    if (!ensure_device_resources()) {
        EndPaint(hwnd_, &ps);
        return;
    }

    LARGE_INTEGER draw_begin{};
    QueryPerformanceCounter(&draw_begin);
    render_target_->BeginDraw();
    draw_frame();
    const HRESULT hr = render_target_->EndDraw();
    if (frame_log_) {
        LARGE_INTEGER draw_end{};
        QueryPerformanceCounter(&draw_end);
        record_frame(draw_begin, draw_end);
    }

    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
        InvalidateRect(hwnd_, nullptr, FALSE);
    } else if (FAILED(hr)) {
        discard_device_resources();
    }

    EndPaint(hwnd_, &ps);
}

void WindowShell::enable_frame_log(int auto_close_frames) {
    frame_log_ = std::make_unique<FrameLog>();
    refresh_hz_for_log_ = pacer_.refresh_hz();
    auto_close_frames_ = std::max(0, auto_close_frames);
    probe_mode_ = probe_mode_ || auto_close_frames_ > 0;
    frame_log_stats_ = document_view_.draw_stats();
}

void WindowShell::record_frame(const LARGE_INTEGER& begin, const LARGE_INTEGER& end) {
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    const auto ms = [&freq](const LARGE_INTEGER& a, const LARGE_INTEGER& b) {
        return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 /
               static_cast<double>(freq.QuadPart);
    };
    const ShellDocumentView::DrawStats now = document_view_.draw_stats();
    const ShellDocumentView::FrameTimings t = document_view_.take_frame_timings();
    FrameLogRow row;
    row.interval_ms = frame_log_last_.QuadPart != 0 ? ms(frame_log_last_, begin) : 0.0;
    row.render_ms = ms(begin, end);
    row.prepare_ms = t.prepare_ms;
    row.water_ms = t.water_ms;
    row.scroll_y = scroll_model_.offset_px;
    row.pacing = frame_pacing_;
    row.width = width_;
    row.height = height_;
    row.atlas_draws = now.atlas_draws - frame_log_stats_.atlas_draws;
    row.phase_draws = now.phase_draws - frame_log_stats_.phase_draws;
    row.rect_glyphs = now.rect_glyphs - frame_log_stats_.rect_glyphs;
    row.rect_calls = now.rect_calls - frame_log_stats_.rect_calls;
    row.masks_created = now.masks_created - frame_log_stats_.masks_created;
    row.layer_builds = now.layer_builds - frame_log_stats_.layer_builds;
    row.layer_fills = now.layer_fills - frame_log_stats_.layer_fills;
    frame_log_->add(row);
    frame_log_stats_ = now;
    frame_log_last_ = begin;
    if (auto_close_frames_ > 0 &&
        frame_log_->size() >= static_cast<std::size_t>(auto_close_frames_)) {
        auto_close_frames_ = 0;
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
}

bool WindowShell::write_frame_log(const std::wstring& path, std::wstring& error) const {
    if (!frame_log_) {
        return true;
    }
    frame_log_->set_refresh_hz(refresh_hz_for_log_);
    if (!write_text_file(path, frame_log_->to_csv())) {
        error = L"Frame log: cannot write " + path;
        return false;
    }
    return true;
}

} // namespace pmnfo
