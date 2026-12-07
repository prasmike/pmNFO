#pragma once

#include "pmnfo/shell/com_ptr.h"

#include "pmnfo/settings.h"
#include "pmnfo/shell/overlay_ui.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <functional>

namespace pmnfo {

constexpr UINT wm_tray_icon = WM_APP + 42;

class TrayDropzoneController {
  public:
    using ActionCallback = std::function<void(ShellActionId)>;
    using FileDropCallback = std::function<void(const wchar_t*)>;

    TrayDropzoneController() = default;
    ~TrayDropzoneController();

    TrayDropzoneController(const TrayDropzoneController&) = delete;
    TrayDropzoneController& operator=(const TrayDropzoneController&) = delete;

    void initialize(HINSTANCE instance,
                    HWND main_hwnd,
                    ActionCallback on_action,
                    FileDropCallback on_file_drop);
    void shutdown();

    void enter_tray_mode(const Settings& settings);
    void leave_tray_mode(Settings& settings);
    bool is_in_tray() const noexcept {
        return in_tray_;
    }

    void handle_tray_message(LPARAM lparam, const Settings& settings, bool audio_playing);
    // The message the shell broadcasts after Explorer (re)starts; 0 before initialize().
    UINT taskbar_created_message() const noexcept {
        return taskbar_created_msg_;
    }
    // Explorer restarted and dropped every tray icon: add ours again while in tray mode.
    void on_taskbar_created();
    // Number of NIM_ADD calls made (diagnostics).
    // Floating drop zone window (nullptr until tray mode first shows it); for diagnostics.
    HWND dropzone_window() const noexcept {
        return dropzone_hwnd_;
    }
    int tray_icon_adds() const noexcept {
        return tray_icon_adds_;
    }

  private:
    static LRESULT CALLBACK dropzone_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK tray_menu_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    void add_tray_icon();
    void ensure_dropzone_window(const Settings& settings);
    void update_dropzone_surface(bool hovered);
    void show_tray_context_menu(int screen_x,
                                int screen_y,
                                const Settings& settings,
                                bool audio_playing);
    void paint_tray_menu();

    HINSTANCE instance_ = nullptr;
    HWND main_hwnd_ = nullptr;
    HWND dropzone_hwnd_ = nullptr;
    HWND tray_menu_hwnd_ = nullptr;
    ComPtr<ID2D1Factory> d2d_factory_;
    ComPtr<IDWriteFactory> write_factory_;
    ComPtr<ID2D1HwndRenderTarget> menu_target_;
    ActionCallback on_action_;
    FileDropCallback on_file_drop_;
    bool in_tray_ = false;
    UINT taskbar_created_msg_ = 0;
    int tray_icon_adds_ = 0;
    bool tray_icon_added_ = false;
    bool dropzone_hovered_ = false;
    bool dropzone_dragging_ = false;
    int dropzone_drag_off_x_ = 0;
    int dropzone_drag_off_y_ = 0;
    bool menu_is_dark_ = true;
    bool menu_audio_playing_ = false;
    int menu_hovered_row_ = -1;
};

} // namespace pmnfo
