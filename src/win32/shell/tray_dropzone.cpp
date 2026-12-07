#include "pmnfo/shell/tray_dropzone.h"
#include "version.h"

#include "pmnfo/shell/com_ptr.h"

#include "pmnfo/shell/offscreen_target.h"
#include "pmnfo/shell/theme.h"
#include "resource_ids.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>

namespace pmnfo {
namespace {

constexpr const wchar_t* dropzone_class = L"pmNFODropzone64";
constexpr const wchar_t* tray_menu_class = L"pmNFOTrayPopup";
constexpr int dropzone_size = 64;
constexpr int tray_menu_w = 210;
constexpr int tray_menu_h = 144;
constexpr int tray_row_h = 30;
constexpr UINT tray_icon_uid = 101;

} // namespace

TrayDropzoneController::~TrayDropzoneController() {
    shutdown();
}

void TrayDropzoneController::initialize(HINSTANCE instance,
                                        HWND main_hwnd,
                                        ActionCallback on_action,
                                        FileDropCallback on_file_drop) {
    instance_ = instance;
    main_hwnd_ = main_hwnd;
    on_action_ = std::move(on_action);
    on_file_drop_ = std::move(on_file_drop);
    taskbar_created_msg_ = RegisterWindowMessageW(L"TaskbarCreated");
}

void TrayDropzoneController::shutdown() {
    if (tray_icon_added_ && main_hwnd_ != nullptr) {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = main_hwnd_;
        nid.uID = tray_icon_uid;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_icon_added_ = false;
    }
    menu_target_.reset();
    write_factory_.reset();
    d2d_factory_.reset();
    if (tray_menu_hwnd_ != nullptr) {
        DestroyWindow(tray_menu_hwnd_);
        tray_menu_hwnd_ = nullptr;
    }
    if (dropzone_hwnd_ != nullptr) {
        DestroyWindow(dropzone_hwnd_);
        dropzone_hwnd_ = nullptr;
    }
    in_tray_ = false;
}

void TrayDropzoneController::add_tray_icon() {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_hwnd_;
    nid.uID = tray_icon_uid;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = wm_tray_icon;
    nid.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APPICON));
    if (nid.hIcon == nullptr) {
        nid.hIcon = LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    }
    wcsncpy_s(nid.szTip, PMNFO_WIDE(PMNFO_DESCRIPTION), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &nid);
    tray_icon_added_ = true;
    ++tray_icon_adds_;
}

void TrayDropzoneController::on_taskbar_created() {
    if (!in_tray_ || main_hwnd_ == nullptr) {
        return; // outside tray mode there is no icon to restore
    }
    tray_icon_added_ = false; // Explorer has dropped it
    add_tray_icon();
}

void TrayDropzoneController::enter_tray_mode(const Settings& settings) {
    if (main_hwnd_ == nullptr) {
        return;
    }
    if (!tray_icon_added_) {
        add_tray_icon();
    }
    in_tray_ = true;
    ShowWindow(main_hwnd_, SW_HIDE);

    if (settings.floating_dropzone) {
        ensure_dropzone_window(settings);
        update_dropzone_surface(false);
        ShowWindow(dropzone_hwnd_, SW_SHOWNOACTIVATE);
    }
}

void TrayDropzoneController::leave_tray_mode(Settings& settings) {
    if (!in_tray_) {
        return;
    }
    if (dropzone_hwnd_ != nullptr) {
        RECT rc = {};
        if (GetWindowRect(dropzone_hwnd_, &rc) != FALSE) {
            settings.dropzone_x = rc.left;
            settings.dropzone_y = rc.top;
        }
        ShowWindow(dropzone_hwnd_, SW_HIDE);
    }
    if (tray_menu_hwnd_ != nullptr) {
        ShowWindow(tray_menu_hwnd_, SW_HIDE);
    }
    if (tray_icon_added_ && main_hwnd_ != nullptr) {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = main_hwnd_;
        nid.uID = tray_icon_uid;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_icon_added_ = false;
    }
    in_tray_ = false;
    ShowWindow(main_hwnd_, IsIconic(main_hwnd_) != FALSE ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(main_hwnd_);
}

void TrayDropzoneController::handle_tray_message(LPARAM lparam,
                                                 const Settings& settings,
                                                 bool audio_playing) {
    const UINT event = LOWORD(lparam);
    if (event == WM_LBUTTONDBLCLK || event == WM_LBUTTONUP) {
        if (on_action_) {
            on_action_(ShellActionId::none); // Restore signal
        }
    } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
        POINT pt = {};
        GetCursorPos(&pt);
        show_tray_context_menu(pt.x, pt.y, settings, audio_playing);
    }
}

void TrayDropzoneController::ensure_dropzone_window(const Settings& settings) {
    if (dropzone_hwnd_ != nullptr) {
        return;
    }
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = dropzone_proc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_HAND));
    wc.lpszClassName = dropzone_class;
    RegisterClassExW(&wc);

    const int sx =
        (settings.dropzone_x >= 0) ? settings.dropzone_x : (GetSystemMetrics(SM_CXSCREEN) - 110);
    const int sy =
        (settings.dropzone_y >= 0) ? settings.dropzone_y : (GetSystemMetrics(SM_CYSCREEN) - 140);

    dropzone_hwnd_ =
        CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_ACCEPTFILES,
                        dropzone_class,
                        L"pmNFO Dropzone",
                        WS_POPUP,
                        sx,
                        sy,
                        dropzone_size,
                        dropzone_size,
                        nullptr,
                        nullptr,
                        instance_,
                        this);
    if (dropzone_hwnd_ != nullptr) {
        DragAcceptFiles(dropzone_hwnd_, TRUE);
    }
}

namespace {

// Clean larger 34x10 pixel bitmap for ".nfo" centered inside the 64x64 rounded card
constexpr std::array<const char*, 10> nfo_art = {"                 ####             ",
                                                 "                ##  ##            ",
                                                 "                ##                ",
                                                 "      ######   #####    ######    ",
                                                 "      ##   ##   ##     ##    ##   ",
                                                 "      ##   ##   ##     ##    ##   ",
                                                 "      ##   ##   ##     ##    ##   ",
                                                 "  ##  ##   ##   ##     ##    ##   ",
                                                 "  ##  ##   ##   ##      ######    ",
                                                 "                                  "};

// One premultiplied BGRA pixel of the 64 x 64 drop-zone card: rounded body, accent border,
// writing lines and the ".nfo" label, at `master_alpha` opacity.
std::uint32_t dropzone_pixel(int x, int y, float master_alpha) noexcept {
    const float dx = std::fabs(static_cast<float>(x) - 31.5f) - 18.0f;
    const float dy = std::fabs(static_cast<float>(y) - 31.5f) - 18.0f;
    const float ex = std::max(0.0f, dx);
    const float ey = std::max(0.0f, dy);
    const float dist = std::sqrt(ex * ex + ey * ey) + std::min(0.0f, std::max(dx, dy));

    const float cov = std::clamp(13.0f - dist, 0.0f, 1.0f);
    if (cov <= 0.0f) {
        return 0;
    }
    const bool is_border = (dist >= 11.2f && dist <= 13.0f);

    // Subtle horizontal writing lines above & below the .nfo label
    const bool is_text_line = ((y == 13 || y == 14) && x >= 15 && x <= 48) ||
                              ((y == 19 || y == 20) && x >= 15 && x <= 39) ||
                              ((y == 44 || y == 45) && x >= 15 && x <= 48) ||
                              ((y == 50 || y == 51) && x >= 15 && x <= 37);

    // Larger, calm non-glaring ".nfo" label
    bool is_nfo_label = false;
    if (y >= 27 && y < 37 && x >= 15 && x < 49) {
        is_nfo_label =
            (nfo_art[static_cast<std::size_t>(y - 27)][static_cast<std::size_t>(x - 15)] == '#');
    }

    std::uint8_t r = 0x1E;
    std::uint8_t g = 0x1E;
    std::uint8_t b = 0x24;
    if (is_border) {
        r = 0x15;
        g = 0xA6;
        b = 0xF0;
    } else if (is_nfo_label) {
        r = 0x8C;
        g = 0xB8;
        b = 0xD6;
    } else if (is_text_line) {
        r = 0x45;
        g = 0x58;
        b = 0x6B;
    }
    const float a_f = cov * master_alpha;
    const auto a = static_cast<std::uint8_t>(a_f * 255.0f);
    const auto pr = static_cast<std::uint8_t>(static_cast<float>(r) * a_f);
    const auto pg = static_cast<std::uint8_t>(static_cast<float>(g) * a_f);
    const auto pb = static_cast<std::uint8_t>(static_cast<float>(b) * a_f);
    return (static_cast<std::uint32_t>(a) << 24) | (static_cast<std::uint32_t>(pr) << 16) |
           (static_cast<std::uint32_t>(pg) << 8) | static_cast<std::uint32_t>(pb);
}

// Owners of the GDI objects used to paint the drop zone.
struct ScreenDcDeleter {
    void operator()(HDC dc) const noexcept {
        ReleaseDC(nullptr, dc);
    }
};
using ScreenDc = std::unique_ptr<std::remove_pointer_t<HDC>, ScreenDcDeleter>;

struct MemoryDcDeleter {
    void operator()(HDC dc) const noexcept {
        DeleteDC(dc);
    }
};
using MemoryDc = std::unique_ptr<std::remove_pointer_t<HDC>, MemoryDcDeleter>;

struct GdiObjectDeleter {
    void operator()(HGDIOBJ object) const noexcept {
        DeleteObject(object);
    }
};
using GdiObject = std::unique_ptr<std::remove_pointer_t<HBITMAP>, GdiObjectDeleter>;

// Selects `object` into `dc` and restores the previous object when destroyed.
class SelectionGuard {
  public:
    SelectionGuard(HDC dc, HGDIOBJ object) noexcept : dc_(dc), old_(SelectObject(dc, object)) {}
    ~SelectionGuard() {
        if (old_ != nullptr && old_ != HGDI_ERROR) {
            SelectObject(dc_, old_);
        }
    }
    SelectionGuard(const SelectionGuard&) = delete;
    SelectionGuard& operator=(const SelectionGuard&) = delete;

  private:
    HDC dc_;
    HGDIOBJ old_;
};

} // namespace

void TrayDropzoneController::update_dropzone_surface(bool hovered) {
    if (dropzone_hwnd_ == nullptr) {
        return;
    }
    dropzone_hovered_ = hovered;

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = dropzone_size;
    bmi.bmiHeader.biHeight = -dropzone_size; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    // Declared in acquisition order, so they are released in reverse: the old bitmap is
    // selected back before the DIB is deleted, and the memory DC before the screen DC.
    const ScreenDc screen_dc(GetDC(nullptr));
    if (!screen_dc) {
        return;
    }
    const MemoryDc mem_dc(CreateCompatibleDC(screen_dc.get()));
    if (!mem_dc) {
        return;
    }
    void* bits = nullptr;
    const GdiObject dib(CreateDIBSection(mem_dc.get(), &bmi, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!dib || bits == nullptr) {
        return;
    }
    const SelectionGuard selection(mem_dc.get(), dib.get());

    auto* pixels = static_cast<std::uint32_t*>(bits);
    const float master_alpha = hovered ? 0.96f : 0.78f;
    for (int y = 0; y < dropzone_size; ++y) {
        for (int x = 0; x < dropzone_size; ++x) {
            pixels[y * dropzone_size + x] = dropzone_pixel(x, y, master_alpha);
        }
    }

    RECT wnd_rc = {};
    GetWindowRect(dropzone_hwnd_, &wnd_rc);
    POINT pt_dst = {wnd_rc.left, wnd_rc.top};
    SIZE sz = {dropzone_size, dropzone_size};
    POINT pt_src = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(
        dropzone_hwnd_, screen_dc.get(), &pt_dst, &sz, mem_dc.get(), &pt_src, 0, &blend, ULW_ALPHA);
}

LRESULT CALLBACK TrayDropzoneController::dropzone_proc(HWND hwnd,
                                                       UINT msg,
                                                       WPARAM wparam,
                                                       LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<LPCREATESTRUCTW>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    auto* self = reinterpret_cast<TrayDropzoneController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    switch (msg) {
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_MOUSEMOVE:
        if (self->dropzone_dragging_) {
            POINT pt = {};
            if (GetCursorPos(&pt) != FALSE) {
                SetWindowPos(hwnd,
                             HWND_TOPMOST,
                             pt.x - self->dropzone_drag_off_x_,
                             pt.y - self->dropzone_drag_off_y_,
                             0,
                             0,
                             SWP_NOSIZE | SWP_NOACTIVATE);
            }
            return 0;
        }
        if (!self->dropzone_hovered_) {
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->update_dropzone_surface(true);
        }
        return 0;
    case WM_MOUSELEAVE:
        self->update_dropzone_surface(false);
        return 0;
    case WM_LBUTTONDOWN:
        self->dropzone_dragging_ = true;
        self->dropzone_drag_off_x_ = GET_X_LPARAM(lparam);
        self->dropzone_drag_off_y_ = GET_Y_LPARAM(lparam);
        SetCapture(hwnd);
        return 0;
    case WM_LBUTTONUP:
        if (self->dropzone_dragging_) {
            self->dropzone_dragging_ = false;
            ReleaseCapture();
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        self->dropzone_dragging_ = false;
        ReleaseCapture();
        if (self->on_action_) {
            self->on_action_(ShellActionId::none);
        }
        return 0;
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wparam);
        std::array<wchar_t, MAX_PATH> path = {};
        if (DragQueryFileW(drop, 0, path.data(), static_cast<UINT>(path.size())) > 0) {
            if (self->on_file_drop_) {
                self->on_file_drop_(path.data());
            }
        }
        DragFinish(drop);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

void TrayDropzoneController::show_tray_context_menu(int screen_x,
                                                    int screen_y,
                                                    const Settings& settings,
                                                    bool audio_playing) {
    menu_is_dark_ = (settings.theme == UiTheme::dark);
    menu_audio_playing_ = audio_playing;
    menu_hovered_row_ = -1;

    if (tray_menu_hwnd_ == nullptr) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = tray_menu_proc;
        wc.hInstance = instance_;
        wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        wc.lpszClassName = tray_menu_class;
        RegisterClassExW(&wc);

        tray_menu_hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                          tray_menu_class,
                                          L"",
                                          WS_POPUP,
                                          0,
                                          0,
                                          tray_menu_w,
                                          tray_menu_h,
                                          main_hwnd_,
                                          nullptr,
                                          instance_,
                                          this);
        if (tray_menu_hwnd_ != nullptr) {
            const MARGINS m = {-1, -1, -1, -1};
            DwmExtendFrameIntoClientArea(tray_menu_hwnd_, &m);
        }
    }
    if (tray_menu_hwnd_ == nullptr) {
        return;
    }

    const int sw = GetSystemMetrics(SM_CXSCREEN);
    const int sh = GetSystemMetrics(SM_CYSCREEN);
    const int x = std::clamp(screen_x - tray_menu_w + 16, 8, sw - tray_menu_w - 8);
    const int y = std::clamp(screen_y - tray_menu_h - 8, 8, sh - tray_menu_h - 8);

    SetWindowPos(tray_menu_hwnd_, HWND_TOPMOST, x, y, tray_menu_w, tray_menu_h, SWP_SHOWWINDOW);
    SetForegroundWindow(tray_menu_hwnd_);
    InvalidateRect(tray_menu_hwnd_, nullptr, FALSE);
}

void TrayDropzoneController::paint_tray_menu() {
    if (tray_menu_hwnd_ == nullptr) {
        return;
    }
    if (!d2d_factory_.get()) {
        create_d2d_factory(d2d_factory_);
    }
    if (!write_factory_.get()) {
        create_dwrite_factory(write_factory_);
    }
    if (!menu_target_ && d2d_factory_.get()) {
        const D2D1_SIZE_U sz = {static_cast<UINT>(tray_menu_w), static_cast<UINT>(tray_menu_h)};
        const D2D1_RENDER_TARGET_PROPERTIES props =
            offscreen_target_properties(D2D1_RENDER_TARGET_TYPE_DEFAULT, 0.0f);
        d2d_factory_->CreateHwndRenderTarget(
            props, D2D1::HwndRenderTargetProperties(tray_menu_hwnd_, sz), menu_target_.put());
    }
    if (!menu_target_.get()) {
        return;
    }

    const ThemeColors theme = resolve_theme(menu_is_dark_);
    menu_target_->BeginDraw();
    menu_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const D2D1_RECT_F card = D2D1::RectF(
        1.0f, 1.0f, static_cast<float>(tray_menu_w - 1), static_cast<float>(tray_menu_h - 1));
    ComPtr<ID2D1SolidColorBrush> bg;
    if (SUCCEEDED(
            menu_target_->CreateSolidColorBrush(to_d2d_color(theme.titleBg, 0.98f), bg.put()))) {
        menu_target_->FillRoundedRectangle(D2D1::RoundedRect(card, 10.0f, 10.0f), bg.get());
    }
    ComPtr<ID2D1SolidColorBrush> bdr;
    if (SUCCEEDED(
            menu_target_->CreateSolidColorBrush(to_d2d_color(theme.border, 1.0f), bdr.put()))) {
        menu_target_->DrawRoundedRectangle(D2D1::RoundedRect(card, 10.0f, 10.0f), bdr.get(), 1.2f);
    }

    ComPtr<IDWriteTextFormat> fmt;
    if (write_factory_.get()) {
        write_factory_->CreateTextFormat(L"Segoe UI",
                                         nullptr,
                                         DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL,
                                         12.5f,
                                         L"en-us",
                                         fmt.put());
        if (fmt) {
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    const std::array<std::wstring, 4> items = {L"Restore pmNFO",
                                               menu_audio_playing_ ? L"Pause Music (M)"
                                                                   : L"Play Music (M)",
                                               L"Next Random Track (N)",
                                               L"Exit pmNFO"};

    for (int i = 0; i < 4; ++i) {
        const float ry = 12.0f + static_cast<float>(i * tray_row_h);
        const D2D1_RECT_F row =
            D2D1::RectF(8.0f, ry, static_cast<float>(tray_menu_w - 8), ry + 26.0f);
        if (i == menu_hovered_row_) {
            ComPtr<ID2D1SolidColorBrush> hb;
            if (SUCCEEDED(menu_target_->CreateSolidColorBrush(
                    to_d2d_color((i == 3) ? theme.closeHoverCircle : theme.accent, 0.28f),
                    hb.put()))) {
                menu_target_->FillRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), hb.get());
            }
        }
        ComPtr<ID2D1SolidColorBrush> tb;
        if (fmt && SUCCEEDED(menu_target_->CreateSolidColorBrush(
                       to_d2d_color(theme.titleText, 1.0f), tb.put()))) {
            const D2D1_RECT_F tr =
                D2D1::RectF(row.left + 12.0f, row.top, row.right - 10.0f, row.bottom);
            menu_target_->DrawText(items[static_cast<std::size_t>(i)].c_str(),
                                   static_cast<UINT32>(items[static_cast<std::size_t>(i)].size()),
                                   fmt.get(),
                                   &tr,
                                   tb.get(),
                                   D2D1_DRAW_TEXT_OPTIONS_CLIP,
                                   DWRITE_MEASURING_MODE_NATURAL);
        }
    }
    if (FAILED(menu_target_->EndDraw())) {
        menu_target_.reset();
    }
}

LRESULT CALLBACK TrayDropzoneController::tray_menu_proc(HWND hwnd,
                                                        UINT msg,
                                                        WPARAM wparam,
                                                        LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<LPCREATESTRUCTW>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    auto* self = reinterpret_cast<TrayDropzoneController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE) {
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        const int y = GET_Y_LPARAM(lparam);
        int row = (y >= 12 && y < 12 + 4 * tray_row_h) ? ((y - 12) / tray_row_h) : -1;
        if (row != self->menu_hovered_row_) {
            self->menu_hovered_row_ = row;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const int row = self->menu_hovered_row_;
        ShowWindow(hwnd, SW_HIDE);
        if (self->on_action_ && row >= 0) {
            if (row == 0) {
                self->on_action_(ShellActionId::none);
            } else if (row == 1) {
                self->on_action_(ShellActionId::playback_toggle);
            } else if (row == 2) {
                self->on_action_(ShellActionId::playback_next);
            } else if (row == 3) {
                self->on_action_(ShellActionId::file_exit);
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        BeginPaint(hwnd, &ps);
        self->paint_tray_menu();
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

} // namespace pmnfo
