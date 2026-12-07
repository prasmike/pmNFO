#include "pmnfo/shell/overlay_ui.h"
#include "version.h"

#include "pmnfo/effect_catalog.h"
#include "pmnfo/palette.h"
#include "pmnfo/rate_lerp.h"
#include "pmnfo/settings_layout.h"
#include "pmnfo/shell/com_ptr.h"
#include "pmnfo/shell/titlebar.h"
#include "pmnfo/text_convert.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmnfo {
namespace {

// The View > font actions follow FontPreset order (modern .. amiga).
ShellActionId font_action(FontPreset font) noexcept {
    static_assert(static_cast<int>(ShellActionId::view_font_amiga) -
                          static_cast<int>(ShellActionId::view_font_modern) ==
                      static_cast<int>(FontPreset::amiga) - static_cast<int>(FontPreset::modern),
                  "one font action per menu font, in FontPreset order");
    return static_cast<ShellActionId>(static_cast<int>(ShellActionId::view_font_modern) +
                                      static_cast<int>(font));
}

constexpr std::array<const wchar_t*, 6> top_menu_labels = {
    L"File", L"View", L"Fonts", L"Effects", L"Settings", L"About"};
constexpr std::array<float, 6> top_menu_widths = {52.0f, 56.0f, 58.0f, 68.0f, 74.0f, 62.0f};
constexpr int top_menu_count = 6;
constexpr float font_dropdown_visible_rows = 7.0f;
constexpr float top_menu_start_x = 12.0f;
constexpr float top_menu_gap = 6.0f;
constexpr float dropdown_width = 296.0f;
constexpr float dropdown_row_h = 25.0f;
constexpr float dropdown_pad_y = 6.0f;
constexpr float settings_header_h = 46.0f;  // title bar of the card, above the rows
constexpr float settings_section_h = 22.0f; // group label above each group's rows
constexpr float settings_row_pitch = 36.0f; // row height (30 px) plus the gap
constexpr float settings_row_h = 30.0f;
constexpr float settings_bottom_pad = 14.0f;
constexpr float playlist_header_h = 34.0f;

std::wstring format_mm_ss(int total_sec) {
    const int s = std::max(0, total_sec);
    const int m = s / 60;
    const int rem = s % 60;
    return (m < 10 ? L"0" : L"") + std::to_wstring(m) + L":" + (rem < 10 ? L"0" : L"") +
           std::to_wstring(rem);
}

const wchar_t* font_size_label(int zoom_percent) noexcept {
    if (zoom_percent >= 185) {
        return L"Extra Large (200%)";
    }
    if (zoom_percent >= 140) {
        return L"Large (150%)";
    }
    if (zoom_percent >= 115) {
        return L"Medium (125%)";
    }
    return L"Small (100%)";
}

// Per-process cache of overlay brushes and text formats. Brushes belong to one render target
// and are dropped when the target changes or overlay_resources_reset() is called (device
// loss); text formats belong to one DirectWrite factory. Returned pointers are non-owning and
// stay valid until the next frame starts.
struct OverlayResourceCache {
    ID2D1RenderTarget* target = nullptr; // identity only, not owned
    IDWriteFactory* factory = nullptr;   // identity only, not owned
    std::unordered_map<std::uint64_t, ComPtr<ID2D1SolidColorBrush>> brushes;
    std::unordered_map<std::uint64_t, ComPtr<IDWriteTextFormat>> formats;
    // Ellipsis trimming signs, per cached format (cleared with `formats`).
    std::unordered_map<IDWriteTextFormat*, ComPtr<IDWriteInlineObject>> ellipsis_signs;
};

OverlayResourceCache& overlay_cache() {
    static OverlayResourceCache cache;
    return cache;
}

ID2D1SolidColorBrush* make_brush(ID2D1RenderTarget* target, std::uint32_t rgb, float alpha = 1.0f) {
    OverlayResourceCache& cache = overlay_cache();
    if (cache.target != target) {
        cache.brushes.clear();
        cache.target = target;
    }
    const auto alpha_q =
        static_cast<std::uint64_t>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 1000.0f));
    const std::uint64_t key = (static_cast<std::uint64_t>(rgb & 0xFFFFFFU) << 16U) | alpha_q;
    auto it = cache.brushes.find(key);
    if (it != cache.brushes.end()) {
        return it->second.get();
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(target->CreateSolidColorBrush(
            to_d2d_color(rgb, static_cast<float>(alpha_q) / 1000.0f), brush.put()))) {
        return nullptr;
    }
    ID2D1SolidColorBrush* raw = brush.get();
    cache.brushes.emplace(key, std::move(brush));
    return raw;
}

std::uint32_t rgba_hex(const RgbaColor& c) noexcept {
    return (static_cast<std::uint32_t>(c.r) << 16) | (static_cast<std::uint32_t>(c.g) << 8) |
           static_cast<std::uint32_t>(c.b);
}

// Returns a cached Segoe UI format reset to the requested alignment. Single-line formats are
// vertically centered without wrapping; `wrapped` formats are a separate cache entry that wraps
// and aligns to the top, for multi-line body text. Callers may change the alignment while
// drawing and must restore it before returning.
IDWriteTextFormat* make_ui_format(IDWriteFactory* wf,
                                  float size,
                                  DWRITE_FONT_WEIGHT weight,
                                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                                  bool wrapped = false) {
    if (wf == nullptr) {
        return nullptr;
    }
    OverlayResourceCache& cache = overlay_cache();
    if (cache.factory != wf) {
        cache.ellipsis_signs.clear();
        cache.formats.clear();
        cache.factory = wf;
    }
    const std::uint64_t key = (static_cast<std::uint64_t>(std::lround(size * 100.0f)) << 17U) |
                              (static_cast<std::uint64_t>(weight) << 1U) | (wrapped ? 1U : 0U);
    IDWriteTextFormat* fmt = nullptr;
    auto it = cache.formats.find(key);
    if (it != cache.formats.end()) {
        fmt = it->second.get();
    } else {
        ComPtr<IDWriteTextFormat> created;
        if (FAILED(wf->CreateTextFormat(L"Segoe UI",
                                        nullptr,
                                        weight,
                                        DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL,
                                        size,
                                        L"en-us",
                                        created.put())) ||
            !created) {
            return nullptr;
        }
        fmt = created.get();
        cache.formats.emplace(key, std::move(created));
    }
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(wrapped ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
                                       : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(wrapped ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    return fmt;
}

void draw_text_str(ID2D1RenderTarget* target,
                   IDWriteTextFormat* fmt,
                   ID2D1SolidColorBrush* brush,
                   const std::wstring& text,
                   const D2D1_RECT_F& rect) {
    if (fmt == nullptr || brush == nullptr || text.empty()) {
        return;
    }
    target->DrawText(text.c_str(),
                     static_cast<UINT32>(text.size()),
                     fmt,
                     &rect,
                     brush,
                     D2D1_DRAW_TEXT_OPTIONS_CLIP,
                     DWRITE_MEASURING_MODE_NATURAL);
}

IDWriteInlineObject* ellipsis_sign(IDWriteFactory* wf, IDWriteTextFormat* fmt) {
    OverlayResourceCache& cache = overlay_cache();
    auto it = cache.ellipsis_signs.find(fmt);
    if (it != cache.ellipsis_signs.end()) {
        return it->second.get();
    }
    ComPtr<IDWriteInlineObject> sign;
    if (wf == nullptr || fmt == nullptr ||
        FAILED(wf->CreateEllipsisTrimmingSign(fmt, sign.put()))) {
        return nullptr;
    }
    IDWriteInlineObject* raw = sign.get();
    cache.ellipsis_signs.emplace(fmt, std::move(sign));
    return raw;
}

// Draws one line of text that ends with "\u2026" when it does not fit `rect`.
void draw_text_trimmed(ID2D1RenderTarget* target,
                       IDWriteFactory* wf,
                       IDWriteTextFormat* fmt,
                       ID2D1SolidColorBrush* brush,
                       const std::wstring& text,
                       const D2D1_RECT_F& rect) {
    if (fmt == nullptr) {
        return;
    }
    const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    fmt->SetTrimming(&trim, ellipsis_sign(wf, fmt));
    draw_text_str(target, fmt, brush, text, rect);
    const DWRITE_TRIMMING none{DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
    fmt->SetTrimming(&none, nullptr);
}

void draw_modal_close_button(ID2D1RenderTarget* target,
                             const ThemeColors& theme,
                             const D2D1_RECT_F& card,
                             bool hovered) {
    const float cx = card.right - 23.0f;
    const float cy = card.top + 23.0f;
    if (hovered) {
        if (ID2D1SolidColorBrush* circle = make_brush(target, theme.closeHoverCircle, 1.0f)) {
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 12.0f, 12.0f), circle);
        }
    }
    const std::uint32_t icon_rgb = hovered ? 0xFFFFFF : theme.btnIcon;
    if (ID2D1SolidColorBrush* icon = make_brush(target, icon_rgb, 1.0f)) {
        target->DrawLine(
            D2D1::Point2F(cx - 5.0f, cy - 5.0f), D2D1::Point2F(cx + 5.0f, cy + 5.0f), icon, 1.2f);
        target->DrawLine(
            D2D1::Point2F(cx + 5.0f, cy - 5.0f), D2D1::Point2F(cx - 5.0f, cy + 5.0f), icon, 1.2f);
    }
}

void draw_thumbtack_button(ID2D1RenderTarget* target,
                           const ThemeColors& theme,
                           float cx,
                           float cy,
                           bool pinned,
                           bool hovered) {
    if (pinned || hovered) {
        if (ID2D1SolidColorBrush* circle = make_brush(target,
                                                      pinned ? theme.accent : theme.overlayBase,
                                                      pinned ? (hovered ? 0.36f : 0.24f) : 0.14f)) {
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 10.0f, 10.0f), circle);
        }
    }

    const D2D1_MATRIX_3X2_F prev_transform = [&]() {
        D2D1_MATRIX_3X2_F m;
        target->GetTransform(&m);
        return m;
    }();

    if (!pinned) {
        target->SetTransform(D2D1::Matrix3x2F::Rotation(42.0f, D2D1::Point2F(cx, cy)) *
                             prev_transform);
    }

    const std::uint32_t col =
        pinned ? theme.accent : (hovered ? theme.btnIconHover : theme.btnIcon);
    if (ID2D1SolidColorBrush* br = make_brush(target, col, 1.0f)) {
        // Top cap of thumbtack
        target->DrawLine(
            D2D1::Point2F(cx - 3.6f, cy - 5.2f), D2D1::Point2F(cx + 3.6f, cy - 5.2f), br, 1.6f);
        // Body cylinder
        target->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 2.3f, cy - 5.0f, cx + 2.3f, cy - 0.5f), 1.0f, 1.0f),
            br);
        // Wide flange
        target->DrawLine(
            D2D1::Point2F(cx - 4.8f, cy - 0.3f), D2D1::Point2F(cx + 4.8f, cy - 0.3f), br, 1.6f);
        // Sharp needle
        target->DrawLine(D2D1::Point2F(cx, cy + 0.2f), D2D1::Point2F(cx, cy + 5.8f), br, 1.5f);
    }

    target->SetTransform(prev_transform);
}

void draw_palette_swatches(ID2D1RenderTarget* target,
                           const ThemeColors& theme,
                           const std::string& palette_name,
                           float right_x,
                           float center_y) {
    std::uint32_t bg_rgb = theme.bg;
    std::uint32_t fg_rgb = theme.nfoText;
    if (palette_name != "Default") {
        if (const Palette* pal = find_palette(palette_name)) {
            bg_rgb = rgba_hex(pal->background);
            fg_rgb = rgba_hex(pal->foreground);
        }
    }
    const D2D1_RECT_F box1 =
        D2D1::RectF(right_x - 32.0f, center_y - 6.0f, right_x - 20.0f, center_y + 6.0f);
    const D2D1_RECT_F box2 =
        D2D1::RectF(right_x - 16.0f, center_y - 6.0f, right_x - 4.0f, center_y + 6.0f);
    if (ID2D1SolidColorBrush* b1 = make_brush(target, bg_rgb, 1.0f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(box1, 2.5f, 2.5f), b1);
    }
    if (ID2D1SolidColorBrush* b2 = make_brush(target, fg_rgb, 1.0f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(box2, 2.5f, 2.5f), b2);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.border, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(box1, 2.5f, 2.5f), bdr, 1.0f);
        target->DrawRoundedRectangle(D2D1::RoundedRect(box2, 2.5f, 2.5f), bdr, 1.0f);
    }
}

std::wstring short_filename(const std::wstring& path) {
    const std::size_t pos = path.find_last_of(L"\\/");
    const std::wstring name = (pos == std::wstring::npos) ? path : path.substr(pos + 1);
    return name.empty() ? path : name;
}

const wchar_t* ansi_shade_label(AnsiShadeMode mode) noexcept {
    switch (mode) {
    case AnsiShadeMode::smooth_while_scrolling:
        return L"Smooth While Scrolling";
    case AnsiShadeMode::always_smooth:
        return L"Always Smooth";
    default:
        return L"Exact";
    }
}

const wchar_t* online_consent_label(OnlineMusicConsent c) noexcept {
    switch (c) {
    case OnlineMusicConsent::always_allow:
        return L"Enabled (Always Allow)";
    case OnlineMusicConsent::disabled_skip:
        return L"Disabled (Skip Track)";
    default:
        return L"Enabled (Allow Once)";
    }
}

const wchar_t* scroll_speed_label(ScrollSpeed s) noexcept {
    switch (s) {
    case ScrollSpeed::slow:
        return L"Slow";
    case ScrollSpeed::fast:
        return L"Fast";
    case ScrollSpeed::turbo:
        return L"Turbo";
    default:
        return L"Normal";
    }
}

} // namespace

namespace {

// File menu: open, close, export, recent files, tray and exit.
std::vector<DropdownEntry> file_menu_entries(const Settings& settings) {
    std::vector<DropdownEntry> list;
    list.push_back({L"Open\u2026", L"O", ShellActionId::file_open});
    list.push_back({L"Close", L"C", ShellActionId::file_close});
    list.push_back({L"Export to PNG\u2026", L"Ctrl+E", ShellActionId::file_export_png});
    list.push_back({L"", L"", ShellActionId::none, false, true, true});
    if (settings.recent_files.empty()) {
        list.push_back({L"(No Recent Files)", L"", ShellActionId::none, false, false, false});
    } else {
        for (std::size_t i = 0; i < settings.recent_files.size() && i < 5; ++i) {
            const auto act = static_cast<ShellActionId>(
                static_cast<int>(ShellActionId::file_recent_0) + static_cast<int>(i));
            list.push_back(
                {std::to_wstring(i + 1) + L". " + short_filename(settings.recent_files[i]),
                 L"",
                 act});
        }
        list.push_back({L"Clear History", L"", ShellActionId::file_clear_recent});
    }
    list.push_back({L"", L"", ShellActionId::none, false, true, true});
    list.push_back({L"Minimize to Tray", L"T", ShellActionId::file_minimize_tray});
    list.push_back({L"Exit", L"Alt+F4", ShellActionId::file_exit});
    return list;
}

// View menu: pixel-perfect, invert, palettes, zoom and find.
std::vector<DropdownEntry> view_menu_entries(const Settings& settings, const OverlayUiState& ui) {
    std::vector<DropdownEntry> list;
    list.push_back(
        {L"Pixel-Perfect Mode", L"P", ShellActionId::view_pixel_perfect, settings.pixel_perfect});
    // ANSI art keeps its own colours: invert and palettes are disabled.
    list.push_back({L"Invert Colors",
                    L"I",
                    ShellActionId::view_invert,
                    settings.inverted,
                    false,
                    !ui.ansi_document});
    list.push_back(
        {L"Next Palette", L"]", ShellActionId::view_palette_next, false, false, !ui.ansi_document});
    list.push_back({L"Previous Palette",
                    L"[",
                    ShellActionId::view_palette_prev,
                    false,
                    false,
                    !ui.ansi_document});
    list.push_back({L"", L"", ShellActionId::none, false, true, true});
    list.push_back({L"Zoom In", L"Ctrl++", ShellActionId::view_zoom_in});
    list.push_back({L"Zoom Out", L"Ctrl+-", ShellActionId::view_zoom_out});
    list.push_back({L"Reset Zoom (100%)", L"Ctrl+0", ShellActionId::view_zoom_reset});
    list.push_back({L"", L"", ShellActionId::none, false, true, true});
    list.push_back({L"Find\u2026", L"Ctrl+F", ShellActionId::view_find, ui.search_visible});
    return list;
}

// Fonts menu: the font groups; ANSI art shows the VGA font, all disabled.
std::vector<DropdownEntry> font_menu_entries(const Settings& settings, const OverlayUiState& ui) {
    std::vector<DropdownEntry> list;
    const auto& groups = font_menu_groups();
    for (std::size_t g = 0; g < groups.size(); ++g) {
        if (g > 0) {
            list.push_back({L"", L"", ShellActionId::none, false, true, true});
        }
        for (FontPreset fp : groups[g]) {
            list.push_back({font_label(fp), L"", font_action(fp), settings.font == fp});
        }
    }
    if (ui.ansi_document) { // ANSI art is always drawn with the VGA font
        for (DropdownEntry& e : list) {
            if (e.separator) {
                continue;
            }
            e.checked = (e.action == ShellActionId::view_font_classic_pc);
            e.enabled = false;
        }
    }
    return list;
}

// Effects menu: every effect toggle, the colouring effects after a separator, then Screensaver
// Mode.
std::vector<DropdownEntry> effects_menu_entries(const Settings& settings,
                                                const OverlayUiState& ui) {
    std::vector<DropdownEntry> list;
    static_assert(static_cast<int>(ShellActionId::effects_toggle_last) -
                          static_cast<int>(ShellActionId::effects_toggle_0) + 1 ==
                      static_cast<int>(effect_toggle_count),
                  "one action id per effect toggle");
    const auto& toggles = effect_toggles();
    for (std::size_t t = 0; t < toggles.size(); ++t) {
        if (t == first_color_toggle) {
            list.push_back({L"", L"", ShellActionId::none, false, true, true});
        }
        const EffectToggle& et = toggles[t];
        list.push_back(
            {et.label,
             effect_shortcut_label(et),
             static_cast<ShellActionId>(static_cast<int>(ShellActionId::effects_toggle_0) +
                                        static_cast<int>(t)),
             settings.*et.flag,
             false,
             !(ui.ansi_document && is_colouring_toggle(t))});
    }
    list.push_back({L"", L"", ShellActionId::none, false, true, true});
    list.push_back(
        {L"Screensaver Mode", L"F11", ShellActionId::effects_screensaver, ui.screensaver_active});
    return list;
}

} // namespace

std::vector<DropdownEntry>
build_top_menu_entries(int menu_index, const Settings& settings, const OverlayUiState& ui) {
    switch (menu_index) {
    case 0:
        return file_menu_entries(settings);
    case 1:
        return view_menu_entries(settings, ui);
    case 2:
        return font_menu_entries(settings, ui);
    case 3:
        return effects_menu_entries(settings, ui);
    default:
        return {};
    }
}

D2D1_RECT_F top_menu_pill_rect(int menu_index, float menu_top) noexcept {
    float x = top_menu_start_x;
    for (int i = 0; i < menu_index && i < top_menu_count; ++i) {
        x += top_menu_widths[static_cast<std::size_t>(i)] + top_menu_gap;
    }
    const float w = (menu_index >= 0 && menu_index < top_menu_count)
                        ? top_menu_widths[static_cast<std::size_t>(menu_index)]
                        : 60.0f;
    return D2D1::RectF(x, menu_top + 3.0f, x + w, menu_top + menubar_height - 3.0f);
}

DropdownGeometry dropdown_geometry(int menu_index,
                                   float menu_bottom,
                                   std::size_t entry_count,
                                   float window_h,
                                   float scroll) noexcept {
    const D2D1_RECT_F pill = top_menu_pill_rect(menu_index, menu_bottom - menubar_height);
    const float content_h =
        static_cast<float>(entry_count) * dropdown_row_h + dropdown_pad_y * 2.0f;
    const float top = menu_bottom + 2.0f;
    const float avail = std::max(dropdown_row_h * 3.0f, window_h - top - 8.0f);
    const float h = std::min(content_h, avail);
    DropdownGeometry g;
    g.panel = D2D1::RectF(pill.left, top, pill.left + dropdown_width, top + h);
    g.max_scroll = std::max(0.0f, content_h - h);
    g.scroll = std::clamp(scroll, 0.0f, g.max_scroll);
    if (g.max_scroll > 0.0f) {
        g.track = D2D1::RectF(
            g.panel.right - 9.0f, g.panel.top + 6.0f, g.panel.right - 3.0f, g.panel.bottom - 6.0f);
        const float track_h = g.track.bottom - g.track.top;
        const float thumb_h = std::max(24.0f, track_h * (h / content_h));
        const float thumb_y = g.track.top + (track_h - thumb_h) * (g.scroll / g.max_scroll);
        g.thumb = D2D1::RectF(g.track.left, thumb_y, g.track.right, thumb_y + thumb_h);
    }
    return g;
}

float dropdown_scroll_for(const OverlayUiState& ui) noexcept {
    return (ui.open_top_menu >= 0 && ui.dropdown_scroll_menu == ui.open_top_menu)
               ? ui.dropdown_scroll
               : 0.0f;
}

int hit_test_top_menu(float x, float y, float menu_top, float menu_reveal) noexcept {
    if (menu_reveal < 0.25f || y < menu_top || y >= menu_top + menubar_height) {
        return -1;
    }
    for (int i = 0; i < top_menu_count; ++i) {
        const D2D1_RECT_F r = top_menu_pill_rect(i, menu_top);
        if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) {
            return i;
        }
    }
    return -1;
}

int hit_test_dropdown_entry(const DropdownGeometry& geo,
                            const std::vector<DropdownEntry>& entries,
                            float x,
                            float y) noexcept {
    const D2D1_RECT_F& panel = geo.panel;
    if (entries.empty() || x < panel.left || x >= panel.right || y < panel.top ||
        y >= panel.bottom || hit_test_dropdown_scrollbar(geo, x, y)) {
        return -1;
    }
    const float rel_y = y - (panel.top + dropdown_pad_y) + geo.scroll;
    if (rel_y < 0.0f) {
        return -1;
    }
    const int idx = static_cast<int>(rel_y / dropdown_row_h);
    if (idx < 0 || static_cast<std::size_t>(idx) >= entries.size()) {
        return -1;
    }
    if (entries[static_cast<std::size_t>(idx)].separator ||
        !entries[static_cast<std::size_t>(idx)].enabled) {
        return -1;
    }
    return idx;
}

bool hit_test_dropdown_scrollbar(const DropdownGeometry& geo, float x, float y) noexcept {
    return geo.max_scroll > 0.0f && x >= geo.track.left - 4.0f && x < geo.panel.right &&
           y >= geo.track.top && y < geo.track.bottom;
}

namespace {

// A Settings dropdown list opens below its row, or above it when it would leave the window.
D2D1_RECT_F dropdown_below_or_above(const D2D1_RECT_F& row,
                                    const D2D1_RECT_F& card,
                                    float list_h,
                                    float window_h) noexcept {
    const bool above = row.bottom + 2.0f + list_h > window_h - 8.0f &&
                       row.top - 2.0f - list_h >= titlebar_height + 4.0f;
    const float top = above ? row.top - 2.0f - list_h : row.bottom + 2.0f;
    return D2D1::RectF(card.left + 160.0f, top, card.right - 18.0f, top + list_h);
}

} // namespace

SettingsLayout settings_layout(float window_w, float window_h, float scroll_px) {
    SettingsLayout lay;
    float content_h = -(settings_row_pitch - settings_row_h); // no gap below the last row
    for (const SettingsSection& sec : settings_sections()) {
        content_h += settings_section_h + static_cast<float>(sec.rows.size()) * settings_row_pitch;
    }
    const float full_h = settings_header_h + content_h + settings_bottom_pad;
    const float h =
        std::max(settings_header_h + 80.0f, std::min(full_h, window_h - titlebar_height - 24.0f));
    const float w = 480.0f;
    const float left = (window_w - w) * 0.5f;
    const float top = std::max(titlebar_height + 12.0f, (window_h - h) * 0.5f);
    lay.card = D2D1::RectF(left, top, left + w, top + h);
    lay.viewport =
        D2D1::RectF(left, top + settings_header_h, left + w, top + h - settings_bottom_pad + 4.0f);
    lay.max_scroll = std::max(0.0f, content_h - (h - settings_header_h - settings_bottom_pad));
    lay.scroll = std::clamp(scroll_px, 0.0f, lay.max_scroll);
    float y = lay.viewport.top - lay.scroll;
    for (const SettingsSection& sec : settings_sections()) {
        lay.section_labels.emplace_back(
            sec.title, D2D1::RectF(left + 24.0f, y, left + w - 24.0f, y + settings_section_h));
        y += settings_section_h;
        for (SettingsRow row : sec.rows) {
            lay.rows[static_cast<std::size_t>(row)] =
                D2D1::RectF(left + 18.0f, y, left + w - 18.0f, y + settings_row_h);
            y += settings_row_pitch;
        }
    }
    return lay;
}

D2D1_RECT_F settings_palette_list_rect(float window_w, float window_h, float content_scroll) {
    const SettingsLayout lay = settings_layout(window_w, window_h, content_scroll);
    const D2D1_RECT_F row = lay.rows[static_cast<std::size_t>(SettingsRow::palette)];
    return dropdown_below_or_above(
        row, lay.card, palette_dropdown_visible_rows * palette_dropdown_row_h + 8.0f, window_h);
}

D2D1_RECT_F settings_font_list_rect(float window_w, float window_h, float content_scroll) {
    const SettingsLayout lay = settings_layout(window_w, window_h, content_scroll);
    const D2D1_RECT_F row = lay.rows[static_cast<std::size_t>(SettingsRow::font_preset)];
    return dropdown_below_or_above(
        row, lay.card, font_dropdown_visible_rows * palette_dropdown_row_h + 8.0f, window_h);
}

float max_font_dropdown_scroll() noexcept {
    const float total_h = static_cast<float>(font_dropdown_order().size()) * palette_dropdown_row_h;
    const float vis_h = font_dropdown_visible_rows * palette_dropdown_row_h;
    return std::max(0.0f, total_h - vis_h);
}

int hit_test_font_dropdown(
    float window_w, float window_h, float content_scroll, float scroll_px, float x, float y) {
    const D2D1_RECT_F list = settings_font_list_rect(window_w, window_h, content_scroll);
    if (x < list.left || x > list.right - 12.0f || y < list.top + 4.0f || y > list.bottom - 4.0f) {
        return -1;
    }
    const float rel_y = (y - (list.top + 4.0f)) + scroll_px;
    const int idx = static_cast<int>(std::floor(rel_y / palette_dropdown_row_h));
    if (idx < 0 || static_cast<std::size_t>(idx) >= font_dropdown_order().size()) {
        return -1;
    }
    return idx;
}

bool hit_test_font_scrollbar(
    float window_w, float window_h, float content_scroll, float x, float y) {
    const D2D1_RECT_F list = settings_font_list_rect(window_w, window_h, content_scroll);
    return x >= list.right - 14.0f && x <= list.right && y >= list.top && y <= list.bottom;
}

FontPreset font_preset_from_dropdown_index(int index) noexcept {
    if (index < 0 || static_cast<std::size_t>(index) >= font_dropdown_order().size()) {
        return FontPreset::modern;
    }
    return font_dropdown_order()[static_cast<std::size_t>(index)];
}

int hit_test_about_modal(const AboutLayout& layout, float x, float y) noexcept {
    const D2D1_RECT_F& card = layout.card;
    if (x < card.left || x > card.right || y < card.top || y > card.bottom) {
        return -2;
    }
    const float cx = card.right - 23.0f;
    const float cy = card.top + 23.0f;
    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 13.0f * 13.0f) {
        return 0;
    }
    return -1;
}

D2D1_RECT_F message_modal_rect(float window_w, float window_h) noexcept {
    const float w = 420.0f;
    const float h = 200.0f;
    const float left = (window_w - w) * 0.5f;
    const float top = std::max(titlebar_height + 12.0f, (window_h - h) * 0.5f);
    return D2D1::RectF(left, top, left + w, top + h);
}

D2D1_RECT_F message_modal_ok_rect(const D2D1_RECT_F& card) noexcept {
    return D2D1::RectF(
        card.right - 118.0f, card.bottom - 50.0f, card.right - 22.0f, card.bottom - 18.0f);
}

int hit_test_message_modal(float window_w, float window_h, float x, float y) noexcept {
    const D2D1_RECT_F card = message_modal_rect(window_w, window_h);
    if (x < card.left || x > card.right || y < card.top || y > card.bottom) {
        return -2;
    }
    const float cx = card.right - 23.0f;
    const float cy = card.top + 23.0f;
    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 13.0f * 13.0f) {
        return 0;
    }
    const D2D1_RECT_F ok = message_modal_ok_rect(card);
    if (x >= ok.left && x <= ok.right && y >= ok.top && y <= ok.bottom) {
        return 1;
    }
    return -1;
}

void overlay_resources_reset() noexcept {
    OverlayResourceCache& cache = overlay_cache();
    cache.brushes.clear();
    cache.formats.clear();
    cache.target = nullptr;
    cache.factory = nullptr;
}

float max_palette_dropdown_scroll() noexcept {
    const float total_h = static_cast<float>(palettes().size()) * palette_dropdown_row_h;
    const float vis_h = palette_dropdown_visible_rows * palette_dropdown_row_h;
    return std::max(0.0f, total_h - vis_h);
}

bool hit_test_palette_scrollbar(
    float window_w, float window_h, float content_scroll, float x, float y) {
    const D2D1_RECT_F list = settings_palette_list_rect(window_w, window_h, content_scroll);
    return x >= list.right - 16.0f && x <= list.right && y >= list.top && y <= list.bottom;
}

int hit_test_palette_dropdown(
    float window_w, float window_h, float content_scroll, float scroll_px, float x, float y) {
    const D2D1_RECT_F list = settings_palette_list_rect(window_w, window_h, content_scroll);
    if (x < list.left || x > list.right - 16.0f || y < list.top + 4.0f || y > list.bottom - 4.0f) {
        return -1;
    }
    const float rel_y = (y - (list.top + 4.0f)) + scroll_px;
    const int idx = static_cast<int>(std::floor(rel_y / palette_dropdown_row_h));
    if (idx < 0 || static_cast<std::size_t>(idx) >= palettes().size()) {
        return -1;
    }
    return idx;
}

bool settings_row_disabled_for_ansi(int row) noexcept {
    return row == 0 || row == 1 || row == 4;
}

int hit_test_settings_modal(
    float window_w, float window_h, float content_scroll, float x, float y) {
    const SettingsLayout lay = settings_layout(window_w, window_h, content_scroll);
    const D2D1_RECT_F& card = lay.card;
    if (x < card.left || x > card.right || y < card.top || y > card.bottom) {
        return -2;
    }
    const float cx = card.right - 23.0f;
    const float cy = card.top + 23.0f;
    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 13.0f * 13.0f) {
        return 0;
    }
    if (y < lay.viewport.top || y > lay.viewport.bottom) {
        return -1; // rows scrolled under the title or the bottom edge are not clickable
    }
    for (std::size_t id = 0; id < lay.rows.size(); ++id) {
        const D2D1_RECT_F& r = lay.rows[id];
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
            return static_cast<int>(id) + 1;
        }
    }
    return -1;
}

int hit_test_track_info_modal(const TrackInfoLayout& layout, float x, float y) noexcept {
    const D2D1_RECT_F& card = layout.card;
    if (x < card.left || x > card.right || y < card.top || y > card.bottom) {
        return -2;
    }
    const float cx = card.right - 23.0f;
    const float cy = card.top + 23.0f;
    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 13.0f * 13.0f) {
        return 0;
    }
    const D2D1_RECT_F& url_box = layout.url_box;
    if (x >= url_box.left && x <= url_box.right && y >= url_box.top && y <= url_box.bottom) {
        return 2; // Interactive URL input box
    }
    const D2D1_RECT_F& copy = layout.copy_button;
    if (x >= copy.left && x <= copy.right && y >= copy.top && y <= copy.bottom) {
        return 1; // Copy button
    }
    return -1;
}

std::size_t track_info_url_char_index(IDWriteFactory* wf,
                                      const D2D1_RECT_F& url_box,
                                      float scroll_px,
                                      const std::wstring& url,
                                      float x) noexcept {
    if (url.empty()) {
        return 0;
    }
    const D2D1_RECT_F& box = url_box;
    const float rel_x = (x - box.left) + scroll_px;
    if (rel_x <= 0.0f) {
        return 0;
    }
    IDWriteTextFormat* fmt = make_ui_format(wf, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    if (fmt == nullptr) {
        return std::min(url.size(), static_cast<std::size_t>(rel_x / 6.2f));
    }
    ComPtr<IDWriteTextLayout> layout;
    std::size_t result = 0;
    if (SUCCEEDED(wf->CreateTextLayout(url.c_str(),
                                       static_cast<UINT32>(url.size()),
                                       fmt,
                                       10000.0f,
                                       box.bottom - box.top,
                                       layout.put())) &&
        layout) {
        BOOL is_trailing = FALSE;
        BOOL is_inside = FALSE;
        DWRITE_HIT_TEST_METRICS metrics = {};
        if (SUCCEEDED(layout->HitTestPoint(
                rel_x, (box.bottom - box.top) * 0.5f, &is_trailing, &is_inside, &metrics))) {
            result = static_cast<std::size_t>(metrics.textPosition) + (is_trailing ? 1U : 0U);
        }
    }
    return std::min(result, url.size());
}

float track_info_url_text_width(IDWriteFactory* wf, const std::wstring& url) noexcept {
    if (wf == nullptr || url.empty()) {
        return 0.0f;
    }
    IDWriteTextFormat* fmt = make_ui_format(wf, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    if (fmt == nullptr) {
        return static_cast<float>(url.size()) * 6.5f;
    }
    ComPtr<IDWriteTextLayout> layout;
    float w = 0.0f;
    if (SUCCEEDED(wf->CreateTextLayout(
            url.c_str(), static_cast<UINT32>(url.size()), fmt, 10000.0f, 32.0f, layout.put())) &&
        layout) {
        DWRITE_TEXT_METRICS m = {};
        if (SUCCEEDED(layout->GetMetrics(&m))) {
            w = m.widthIncludingTrailingWhitespace;
        }
    }
    return w;
}

D2D1_RECT_F network_consent_modal_rect(float window_w, float window_h) noexcept {
    const float w = 440.0f;
    const float h = 210.0f;
    const float left = (window_w - w) * 0.5f;
    const float top = (window_h - h) * 0.5f;
    return D2D1::RectF(left, top, left + w, top + h);
}

D2D1_RECT_F playlist_drop_modal_rect(float window_w, float window_h) noexcept {
    const float w = 440.0f;
    const float h = 190.0f;
    const float left = (window_w - w) * 0.5f;
    const float top = (window_h - h) * 0.5f;
    return D2D1::RectF(left, top, left + w, top + h);
}

D2D1_RECT_F playlist_drop_button_rect(const D2D1_RECT_F& card, int index) noexcept {
    constexpr float margin = 20.0f;
    constexpr float gap = 10.0f;
    const float bw = ((card.right - card.left) - 2.0f * margin - 2.0f * gap) / 3.0f;
    const float x0 = card.left + margin + static_cast<float>(index - 1) * (bw + gap);
    return D2D1::RectF(x0, card.bottom - 48.0f, x0 + bw, card.bottom - 16.0f);
}

int hit_test_playlist_drop_modal(float window_w, float window_h, float x, float y) noexcept {
    const D2D1_RECT_F card = playlist_drop_modal_rect(window_w, window_h);
    if (x < card.left || x > card.right || y < card.top || y > card.bottom) {
        return -2;
    }
    const float cx = card.right - 23.0f;
    const float cy = card.top + 23.0f;
    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 13.0f * 13.0f) {
        return 0;
    }
    for (int i = 1; i <= 3; ++i) {
        const D2D1_RECT_F b = playlist_drop_button_rect(card, i);
        if (x >= b.left && x <= b.right && y >= b.top && y <= b.bottom) {
            return i;
        }
    }
    return -1;
}

int hit_test_network_consent_modal(float window_w, float window_h, float x, float y) noexcept {
    const D2D1_RECT_F card = network_consent_modal_rect(window_w, window_h);
    if (x < card.left || x > card.right || y < card.top || y > card.bottom) {
        return -2;
    }
    const float cx = card.right - 23.0f;
    const float cy = card.top + 23.0f;
    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 13.0f * 13.0f) {
        return 0;
    }
    const float btn_y0 = card.bottom - 48.0f;
    const float btn_y1 = card.bottom - 16.0f;
    if (y >= btn_y0 && y <= btn_y1) {
        if (x >= card.left + 20.0f && x <= card.left + 145.0f) {
            return 1; // Allow Once
        }
        if (x >= card.left + 155.0f && x <= card.left + 295.0f) {
            return 2; // Always Allow
        }
        if (x >= card.left + 305.0f && x <= card.right - 20.0f) {
            return 3; // Skip
        }
    }
    return -1;
}

namespace {
constexpr std::uint32_t blocked_marker_rgb = 0xE5484D;

bool has_subtune_selector(const OverlayUiState& ui) noexcept {
    return ui.subtune_count > 1;
}

// Measured width of the right-hand status info, updated each frame by the overlay draw.
float& status_right_info_width() noexcept {
    static float width = 240.0f;
    return width;
}

// "mm:ss / mm:ss" centred on the playback bar: the theme's text colour over the empty part and
// a dark colour over the accent fill (dark text on the light-blue accent reads best), switching
// exactly at the fill edge.
void draw_seek_bar_time(ID2D1RenderTarget* target,
                        IDWriteFactory* wf,
                        const ThemeColors& theme,
                        const OverlayUiState& ui,
                        const D2D1_RECT_F& bar,
                        float ratio) {
    IDWriteTextFormat* fmt =
        make_ui_format(wf, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    const std::wstring text = playback_bar_time(ui);
    const float fill_x = bar.left + (bar.right - bar.left) * ratio;
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        target->PushAxisAlignedClip(D2D1::RectF(fill_x, bar.top, bar.right, bar.bottom),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
        draw_text_str(target, fmt, tb, text, bar);
        target->PopAxisAlignedClip();
    }
    if (fill_x > bar.left) {
        if (ID2D1SolidColorBrush* fb = make_brush(target, 0x0E0E14, 1.0f)) {
            target->PushAxisAlignedClip(D2D1::RectF(bar.left, bar.top, fill_x, bar.bottom),
                                        D2D1_ANTIALIAS_MODE_ALIASED);
            draw_text_str(target, fmt, fb, text, bar);
            target->PopAxisAlignedClip();
        }
    }
}

// Palette and zoom shown at the right of the status bar.
// Palette (or, for ANSI art, its size in cells) and zoom.
std::wstring status_right_info(const Settings& settings, const OverlayUiState& ui) {
    const std::wstring colors =
        ui.ansi_document ? ui.ansi_size_text : utf8_to_wide(settings.palette_name);
    return L"|  " + colors + L"  |  " + std::to_wstring(settings.zoom_percent) + L"%";
}

// Width of `text` in `fmt`; the previous width when DirectWrite is unavailable.
float measure_text_width(IDWriteFactory* wf, IDWriteTextFormat* fmt, const std::wstring& text) {
    ComPtr<IDWriteTextLayout> layout;
    DWRITE_TEXT_METRICS metrics{};
    if (wf == nullptr || fmt == nullptr ||
        FAILED(wf->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt, 10000.0f, 40.0f, layout.put())) ||
        !layout || FAILED(layout->GetMetrics(&metrics))) {
        return status_right_info_width();
    }
    return std::ceil(metrics.widthIncludingTrailingWhitespace);
}
} // namespace

std::wstring playback_bar_time(const OverlayUiState& ui) {
    const int duration = ui.track_duration_sec;
    int elapsed = ui.track_elapsed_sec;
    if (ui.seek_bar_dragging && duration > 0) {
        elapsed = static_cast<int>(std::lround(std::clamp(ui.seek_preview_ratio, 0.0f, 1.0f) *
                                               static_cast<float>(duration)));
    }
    if (duration > 0) {
        elapsed = std::min(elapsed, duration);
    }
    return format_mm_ss(elapsed) + L" / " + (duration > 0 ? format_mm_ss(duration) : L"--:--");
}

std::wstring status_left_info(const OverlayUiState& ui) {
    // The time is shown on the playback bar, where a scrolling title cannot hide it.
    if (!ui.status_notice.empty()) {
        return ui.status_notice;
    }
    if (ui.playback_playing) {
        return L"▶ " + ui.track_title;
    }
    if (ui.playback_loading) {
        return L"⏳ " + ui.track_title;
    }
    if (!ui.track_title.empty() && ui.track_title.rfind(L"Failed to load:", 0) == 0) {
        return L"⚠ " + ui.track_title;
    }
    return L"⏸ Audio Idle (Press M to play)";
}

D2D1_RECT_F
status_volume_slider_rect(float window_w, float window_h, float status_reveal) noexcept {
    const float top = window_h - status_reveal * statusbar_height;
    const float cy = top + statusbar_height * 0.5f;
    const StatusLayout l = layout_status_bar(window_w);
    return D2D1::RectF(l.slider_left, cy - 3.0f, l.slider_right, cy + 3.0f);
}

bool hit_test_status_volume_slider(
    float window_w, float window_h, float status_reveal, float x, float y) noexcept {
    if (status_reveal < 0.35f || !layout_status_bar(window_w).show_slider) {
        return false;
    }
    const D2D1_RECT_F r = status_volume_slider_rect(window_w, window_h, status_reveal);
    return x >= (r.left - 8.0f) && x <= (r.right + 8.0f) && y >= (r.top - 9.0f) &&
           y <= (r.bottom + 9.0f);
}

int map_status_volume_slider(float window_w, float x) noexcept {
    const StatusLayout l = layout_status_bar(window_w);
    const float right = l.slider_right;
    const float left = std::min(l.slider_left, right - 1.0f);
    const float ratio = std::clamp((x - left) / (right - left), 0.0f, 1.0f);
    return static_cast<int>(std::round(ratio * 100.0f));
}

bool hit_test_menu_pin_button(float window_w, float menu_reveal, float x, float y) noexcept {
    if (menu_reveal < 0.35f) {
        return false;
    }
    const float menu_top = (titlebar_height + 1.0f) - (1.0f - menu_reveal) * menubar_height;
    const float cx = window_w - 18.0f;
    const float cy = menu_top + menubar_height * 0.5f;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= 11.0f * 11.0f;
}

bool hit_test_menu_playlist_button(float window_w, float menu_reveal, float x, float y) noexcept {
    if (menu_reveal < 0.35f) {
        return false;
    }
    const float menu_top = (titlebar_height + 1.0f) - (1.0f - menu_reveal) * menubar_height;
    const float cx = window_w - 44.0f;
    const float cy = menu_top + menubar_height * 0.5f;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= 11.0f * 11.0f;
}

int hit_test_status_subtune_button(
    float window_w, float window_h, const OverlayUiState& ui, float x, float y) noexcept {
    if (ui.status_reveal < 0.35f || !has_subtune_selector(ui)) {
        return -1;
    }
    const StatusLayout layout = layout_status_bar(window_w);
    const float cy = window_h - ui.status_reveal * statusbar_height + statusbar_height * 0.5f;
    for (int i = 0; i < 2; ++i) {
        const float cx = (i == 0) ? layout.subtune_prev_x : layout.subtune_next_x;
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 10.0f * 10.0f) {
            return i;
        }
    }
    return -1;
}

int hit_test_status_audio_button(
    float window_w, float window_h, const OverlayUiState& ui, float x, float y) noexcept {
    const float status_reveal = ui.status_reveal;
    if (status_reveal < 0.35f) {
        return -1;
    }
    const float top = window_h - status_reveal * statusbar_height;
    const float cy = top + statusbar_height * 0.5f;
    const float start_x = layout_status_bar(window_w).audio_start_x;
    for (int i = 0; i < status_audio_btn_count; ++i) {
        const float cx = start_x + static_cast<float>(i) * status_audio_btn_spacing;
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 10.0f * 10.0f) {
            return i;
        }
    }
    return -1;
}

bool hit_test_status_pin_button(
    float window_w, float window_h, float status_reveal, float x, float y) noexcept {
    if (status_reveal < 0.35f) {
        return false;
    }
    const float top = window_h - status_reveal * statusbar_height;
    const float cx = window_w - 18.0f;
    const float cy = top + statusbar_height * 0.5f;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= 11.0f * 11.0f;
}

D2D1_RECT_F playlist_panel_rect(float window_w, float top_offset, float bottom_limit) noexcept {
    return D2D1::RectF(
        std::max(0.0f, window_w - playlist_panel_width), top_offset, window_w, bottom_limit);
}

D2D1_RECT_F playlist_seek_bar_rect(float window_w, float top_offset, float bottom_limit) noexcept {
    const D2D1_RECT_F panel = playlist_panel_rect(window_w, top_offset, bottom_limit);
    const float cy = panel.top + playlist_header_h * 0.5f;
    return D2D1::RectF(panel.left + 84.0f, cy - 10.0f, panel.right - 14.0f, cy + 10.0f);
}

bool hit_test_playlist_seek_bar(
    float window_w, float top_offset, float bottom_limit, float x, float y) noexcept {
    const D2D1_RECT_F r = playlist_seek_bar_rect(window_w, top_offset, bottom_limit);
    return x >= (r.left - 4.0f) && x <= (r.right + 4.0f) && y >= (r.top - 3.0f) &&
           y <= (r.bottom + 3.0f);
}

float map_playlist_seek_ratio(float window_w,
                              float top_offset,
                              float bottom_limit,
                              float x) noexcept {
    const D2D1_RECT_F r = playlist_seek_bar_rect(window_w, top_offset, bottom_limit);
    const float w = std::max(1.0f, r.right - r.left);
    return std::clamp((x - r.left) / w, 0.0f, 1.0f);
}

float max_playlist_scroll(std::size_t item_count, float top_offset, float bottom_limit) noexcept {
    const float list_h = std::max(0.0f, (bottom_limit - top_offset) - playlist_header_h - 8.0f);
    const float total_h = static_cast<float>(item_count) * playlist_row_height;
    return std::max(0.0f, total_h - list_h);
}

bool step_playlist_scrollbar(OverlayUiState& ui, float dt) noexcept {
    const float target =
        (ui.playlist_scrollbar_hovered || ui.playlist_scrollbar_dragging) ? 1.0f : 0.0f;
    const float delta = target - ui.playlist_scrollbar_active;
    if (std::fabs(delta) <= 0.005f) {
        const bool changed = ui.playlist_scrollbar_active != target;
        ui.playlist_scrollbar_active = target;
        return changed;
    }
    ui.playlist_scrollbar_active += delta * rate_lerp(0.25f, dt);
    return true;
}

bool hit_test_playlist_scrollbar(
    float window_w, float top_offset, float bottom_limit, float x, float y) noexcept {
    const D2D1_RECT_F panel = playlist_panel_rect(window_w, top_offset, bottom_limit);
    return x >= panel.right - 14.0f && x <= panel.right && y >= panel.top + playlist_header_h &&
           y <= panel.bottom;
}

int hit_test_playlist_row(float window_w,
                          float top_offset,
                          float bottom_limit,
                          float scroll_px,
                          std::size_t item_count,
                          float x,
                          float y) noexcept {
    const D2D1_RECT_F panel = playlist_panel_rect(window_w, top_offset, bottom_limit);
    const float list_top = panel.top + playlist_header_h + 4.0f;
    if (x < panel.left || x > panel.right - 14.0f || y < list_top || y > panel.bottom - 4.0f) {
        return -1;
    }
    const float rel_y = (y - list_top) + scroll_px;
    const int idx = static_cast<int>(std::floor(rel_y / playlist_row_height));
    if (idx < 0 || static_cast<std::size_t>(idx) >= item_count) {
        return -1;
    }
    return idx;
}

int hit_test_playlist_block_marker(float window_w,
                                   float top_offset,
                                   float bottom_limit,
                                   float scroll_px,
                                   const std::vector<PlaylistEntryInfo>& items,
                                   float x,
                                   float y) noexcept {
    const D2D1_RECT_F panel = playlist_panel_rect(window_w, top_offset, bottom_limit);
    const float list_top = panel.top + playlist_header_h + 4.0f;
    const float list_bot = panel.bottom - 4.0f;
    if (y < list_top || y > list_bot) {
        return -1;
    }
    // The marker replaces the track-information icon, which blocked rows never show.
    const float cx = panel.right - 26.0f;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].block_reason == EntryBlockReason::none) {
            continue;
        }
        const float ry = list_top + static_cast<float>(i) * playlist_row_height - scroll_px;
        const float cy = ry + playlist_row_height * 0.5f;
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= 10.0f * 10.0f) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool hit_test_playlist_info_button(float window_w,
                                   float top_offset,
                                   float bottom_limit,
                                   float scroll_px,
                                   std::size_t active_index,
                                   const std::vector<PlaylistEntryInfo>& items,
                                   float x,
                                   float y) noexcept {
    if (active_index >= items.size() ||
        items[active_index].block_reason != EntryBlockReason::none) {
        return false;
    }
    const D2D1_RECT_F panel = playlist_panel_rect(window_w, top_offset, bottom_limit);
    const float list_top = panel.top + playlist_header_h + 4.0f;
    const float ry = list_top + static_cast<float>(active_index) * playlist_row_height - scroll_px;
    if (ry + playlist_row_height < list_top || ry > panel.bottom - 4.0f) {
        return false;
    }
    const float cx = panel.right - 26.0f;
    const float cy = ry + playlist_row_height * 0.5f;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= 10.0f * 10.0f;
}

namespace {

void draw_menu_bar_layer(ID2D1RenderTarget* target,
                         IDWriteTextFormat* fmt,
                         const ThemeColors& theme,
                         const Settings& settings,
                         const OverlayUiState& ui,
                         float window_w) {
    if (ui.menu_reveal <= 0.02f || ui.screensaver_active) {
        return;
    }
    const float visible_h = ui.menu_reveal * menubar_height;
    const float menu_top = (titlebar_height + 1.0f) - (1.0f - ui.menu_reveal) * menubar_height;
    const D2D1_RECT_F clip_rect =
        D2D1::RectF(0.0f, titlebar_height + 1.0f, window_w, titlebar_height + 1.0f + visible_h);
    const D2D1_RECT_F bar_rect = D2D1::RectF(0.0f, menu_top, window_w, menu_top + menubar_height);

    target->PushAxisAlignedClip(clip_rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.96f)) {
        target->FillRectangle(bar_rect, bg);
    }
    if (ID2D1SolidColorBrush* div = make_brush(target, theme.divider, 1.0f)) {
        target->DrawLine(D2D1::Point2F(0.0f, bar_rect.bottom),
                         D2D1::Point2F(window_w, bar_rect.bottom),
                         div,
                         1.0f);
    }

    if (fmt != nullptr && ui.menu_reveal > 0.15f) {
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        for (int i = 0; i < top_menu_count; ++i) {
            const D2D1_RECT_F pill = top_menu_pill_rect(i, menu_top);
            const bool modal_lit =
                (i == 4 && ui.settings_modal_open) || (i == 5 && ui.about_modal_open);
            const bool active = (ui.open_top_menu == i) || (ui.hovered_top_menu == i) || modal_lit;
            if (active) {
                if (ID2D1SolidColorBrush* hb = make_brush(
                        target,
                        ((ui.open_top_menu == i) || modal_lit) ? theme.accent : theme.overlayBase,
                        ((ui.open_top_menu == i) || modal_lit) ? 0.25f : 0.12f)) {
                    target->FillRoundedRectangle(D2D1::RoundedRect(pill, 6.0f, 6.0f), hb);
                }
            }
            if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, ui.menu_reveal)) {
                draw_text_str(target, fmt, tb, top_menu_labels[static_cast<std::size_t>(i)], pill);
            }
        }
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);

        const float cy = menu_top + menubar_height * 0.5f;

        // Playlist Panel toggle button (left of Menu Pin thumbtack)
        {
            const float pl_cx = window_w - 44.0f;
            const bool pl_open = settings.playlist_panel_open;
            if (pl_open || ui.playlist_btn_hovered) {
                if (ID2D1SolidColorBrush* cb =
                        make_brush(target,
                                   pl_open ? theme.accent : theme.overlayBase,
                                   pl_open ? (ui.playlist_btn_hovered ? 0.36f : 0.24f) : 0.14f)) {
                    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pl_cx, cy), 10.0f, 10.0f), cb);
                }
            }
            const std::uint32_t pl_col =
                pl_open ? theme.accent
                        : (ui.playlist_btn_hovered ? theme.btnIconHover : theme.btnIcon);
            if (ID2D1SolidColorBrush* br = make_brush(target, pl_col, 1.0f)) {
                target->DrawLine(D2D1::Point2F(pl_cx - 4.5f, cy - 3.6f),
                                 D2D1::Point2F(pl_cx + 4.5f, cy - 3.6f),
                                 br,
                                 1.5f);
                target->DrawLine(
                    D2D1::Point2F(pl_cx - 4.5f, cy), D2D1::Point2F(pl_cx + 4.5f, cy), br, 1.5f);
                target->DrawLine(D2D1::Point2F(pl_cx - 4.5f, cy + 3.6f),
                                 D2D1::Point2F(pl_cx + 1.5f, cy + 3.6f),
                                 br,
                                 1.5f);
            }
        }

        draw_thumbtack_button(
            target, theme, window_w - 18.0f, cy, settings.pin_menu_bar, ui.menu_pin_hovered);
    }
    target->PopAxisAlignedClip();
}

void draw_subtune_selector(ID2D1RenderTarget* target,
                           IDWriteTextFormat* fmt,
                           const ThemeColors& theme,
                           const OverlayUiState& ui,
                           const StatusLayout& layout,
                           float cy) {
    const float prev_cx = layout.subtune_prev_x;
    const float next_cx = layout.subtune_next_x;
    for (int i = 0; i < 2; ++i) {
        const float cx = (i == 0) ? prev_cx : next_cx;
        const bool hov = (ui.hovered_subtune_btn == i);
        if (hov) {
            if (ID2D1SolidColorBrush* hb = make_brush(target, theme.overlayBase, 0.14f)) {
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 9.0f, 9.0f), hb);
            }
        }
        if (ID2D1SolidColorBrush* br =
                make_brush(target, hov ? theme.btnIconHover : theme.btnIcon)) {
            const float dir = (i == 0) ? -1.0f : 1.0f; // arrow tip points outwards
            target->DrawLine(D2D1::Point2F(cx - 2.0f * dir, cy - 4.0f),
                             D2D1::Point2F(cx + 2.4f * dir, cy),
                             br,
                             1.6f);
            target->DrawLine(D2D1::Point2F(cx + 2.4f * dir, cy),
                             D2D1::Point2F(cx - 2.0f * dir, cy + 4.0f),
                             br,
                             1.6f);
        }
    }
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 0.92f)) {
        if (fmt != nullptr) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text_str(target,
                          fmt,
                          tb,
                          std::to_wstring(ui.subtune_index + 1) + L" / " +
                              std::to_wstring(ui.subtune_count),
                          D2D1::RectF(prev_cx + 10.0f, cy - 10.0f, next_cx - 10.0f, cy + 10.0f));
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }
}

// Right-hand info, right-aligned and clipped where the volume group covers it; the covered edge
// fades out over 12 px so the text slides under the group instead of being cut.
void draw_status_right_info(ID2D1RenderTarget* target,
                            IDWriteTextFormat* fmt,
                            ID2D1SolidColorBrush* text_brush,
                            const ThemeColors& theme,
                            const StatusLayout& layout,
                            const std::wstring& info,
                            float top,
                            float bottom) {
    const D2D1_RECT_F clip =
        D2D1::RectF(layout.right_info_left, top, layout.right_info_right, bottom);
    // The layout box always spans the full text, so the text never re-wraps or jumps.
    const D2D1_RECT_F box =
        D2D1::RectF(std::min(clip.left, clip.right - status_right_info_width()) - 4.0f,
                    top,
                    clip.right,
                    bottom);
    target->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    draw_text_str(target, fmt, text_brush, info, box);
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    constexpr int fade_steps = 6;
    for (int i = 0; i < fade_steps; ++i) {
        const float alpha = 0.95f * (1.0f - static_cast<float>(i) / fade_steps);
        if (ID2D1SolidColorBrush* fade = make_brush(target, theme.titleBg, alpha)) {
            const float x = clip.left + static_cast<float>(i) * 2.0f;
            target->FillRectangle(D2D1::RectF(x, top + 1.0f, x + 2.0f, bottom), fade);
        }
    }
    target->PopAxisAlignedClip();
}

// Volume slider of the status bar: track, fill and knob.
void draw_status_volume_slider(ID2D1RenderTarget* target,
                               const ThemeColors& theme,
                               const OverlayUiState& ui,
                               const StatusLayout& layout,
                               const D2D1_RECT_F& slider_track,
                               float cy) {
    const float vol_ratio = std::clamp(static_cast<float>(ui.volume_percent) / 100.0f, 0.0f, 1.0f);
    const float fill_x = slider_track.left + (slider_track.right - slider_track.left) * vol_ratio;

    // When collapsed, only "Vol: NN%" is drawn (below).
    ID2D1SolidColorBrush* tr_bg =
        layout.show_slider ? make_brush(target, theme.overlayBase, 0.20f) : nullptr;
    if (tr_bg != nullptr) {
        target->FillRoundedRectangle(D2D1::RoundedRect(slider_track, 3.0f, 3.0f), tr_bg);
    }
    if (layout.show_slider && vol_ratio > 0.0f) {
        if (ID2D1SolidColorBrush* tr_fill = make_brush(target, theme.accent, 0.95f)) {
            const D2D1_RECT_F fill_rect =
                D2D1::RectF(slider_track.left, slider_track.top, fill_x, slider_track.bottom);
            target->FillRoundedRectangle(D2D1::RoundedRect(fill_rect, 3.0f, 3.0f), tr_fill);
        }
    }
    const bool slider_active = ui.volume_slider_hovered || ui.volume_slider_dragging;
    const float knob_r = slider_active ? 6.0f : 4.5f;
    if (ID2D1SolidColorBrush* knob =
            layout.show_slider ? make_brush(target, slider_active ? 0xFFFFFF : theme.accent, 1.0f)
                               : nullptr) {
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fill_x, cy), knob_r, knob_r), knob);
    }
}

// Icon of status-bar button `k` centred at (cx, cy): -1 open playlist (+), 0 previous,
// 1 play, 2 pause, 3 stop, 4 next, 5 shuffle or sequential.
void draw_transport_icon(
    ID2D1RenderTarget* target, ID2D1SolidColorBrush* br, int k, float cx, float cy, bool shuffle) {
    if (k < 0) { // Open playlist: +
        target->DrawLine(D2D1::Point2F(cx - 4.0f, cy), D2D1::Point2F(cx + 4.0f, cy), br, 1.5f);
        target->DrawLine(D2D1::Point2F(cx, cy - 4.0f), D2D1::Point2F(cx, cy + 4.0f), br, 1.5f);
    } else if (k == 0) { // Previous: |<
        target->DrawLine(
            D2D1::Point2F(cx - 3.6f, cy - 3.6f), D2D1::Point2F(cx - 3.6f, cy + 3.6f), br, 1.5f);
        target->DrawLine(
            D2D1::Point2F(cx + 3.2f, cy - 3.6f), D2D1::Point2F(cx - 1.8f, cy), br, 1.5f);
        target->DrawLine(
            D2D1::Point2F(cx - 1.8f, cy), D2D1::Point2F(cx + 3.2f, cy + 3.6f), br, 1.5f);
        target->DrawLine(
            D2D1::Point2F(cx + 3.2f, cy - 3.6f), D2D1::Point2F(cx + 3.2f, cy + 3.6f), br, 1.3f);
    } else if (k == 1) { // Play: >
        target->DrawLine(
            D2D1::Point2F(cx - 2.8f, cy - 3.8f), D2D1::Point2F(cx + 3.6f, cy), br, 1.5f);
        target->DrawLine(
            D2D1::Point2F(cx + 3.6f, cy), D2D1::Point2F(cx - 2.8f, cy + 3.8f), br, 1.5f);
        target->DrawLine(
            D2D1::Point2F(cx - 2.8f, cy - 3.8f), D2D1::Point2F(cx - 2.8f, cy + 3.8f), br, 1.5f);
    } else if (k == 2) { // Pause: ||
        target->DrawLine(
            D2D1::Point2F(cx - 2.2f, cy - 3.6f), D2D1::Point2F(cx - 2.2f, cy + 3.6f), br, 1.7f);
        target->DrawLine(
            D2D1::Point2F(cx + 2.2f, cy - 3.6f), D2D1::Point2F(cx + 2.2f, cy + 3.6f), br, 1.7f);
    } else if (k == 3) { // Stop: []
        target->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 3.3f, cy - 3.3f, cx + 3.3f, cy + 3.3f), 1.0f, 1.0f),
            br);
    } else if (k == 4) { // Next: >|
        target->DrawLine(
            D2D1::Point2F(cx - 3.2f, cy - 3.6f), D2D1::Point2F(cx + 1.8f, cy), br, 1.5f);
        target->DrawLine(
            D2D1::Point2F(cx + 1.8f, cy), D2D1::Point2F(cx - 3.2f, cy + 3.6f), br, 1.5f);
        target->DrawLine(
            D2D1::Point2F(cx - 3.2f, cy - 3.6f), D2D1::Point2F(cx - 3.2f, cy + 3.6f), br, 1.3f);
        target->DrawLine(
            D2D1::Point2F(cx + 3.6f, cy - 3.6f), D2D1::Point2F(cx + 3.6f, cy + 3.6f), br, 1.5f);
    } else if (k == 5) { // Shuffle vs Sequential
        if (shuffle) {
            target->DrawLine(
                D2D1::Point2F(cx - 4.0f, cy - 2.8f), D2D1::Point2F(cx + 4.0f, cy + 2.8f), br, 1.3f);
            target->DrawLine(
                D2D1::Point2F(cx - 4.0f, cy + 2.8f), D2D1::Point2F(cx + 4.0f, cy - 2.8f), br, 1.3f);
            target->DrawLine(
                D2D1::Point2F(cx + 1.8f, cy - 2.8f), D2D1::Point2F(cx + 4.0f, cy - 2.8f), br, 1.3f);
            target->DrawLine(
                D2D1::Point2F(cx + 1.8f, cy + 2.8f), D2D1::Point2F(cx + 4.0f, cy + 2.8f), br, 1.3f);
        } else {
            target->DrawLine(
                D2D1::Point2F(cx - 4.0f, cy - 2.4f), D2D1::Point2F(cx + 4.0f, cy - 2.4f), br, 1.3f);
            target->DrawLine(
                D2D1::Point2F(cx - 4.0f, cy + 2.4f), D2D1::Point2F(cx + 4.0f, cy + 2.4f), br, 1.3f);
            target->DrawLine(
                D2D1::Point2F(cx + 2.0f, cy - 4.2f), D2D1::Point2F(cx + 4.0f, cy - 2.4f), br, 1.2f);
            target->DrawLine(
                D2D1::Point2F(cx + 2.0f, cy + 4.2f), D2D1::Point2F(cx + 4.0f, cy + 2.4f), br, 1.2f);
        }
    }
}

// Centre playback controls of the status bar: + (open playlist), previous, play, pause,
// stop, next and shuffle / sequential, each with its hover or active highlight.
void draw_status_transport(ID2D1RenderTarget* target,
                           const ThemeColors& theme,
                           const Settings& settings,
                           const OverlayUiState& ui,
                           float audio_start_x,
                           float cy) {
    for (int b = 0; b < status_audio_btn_count; ++b) {
        const float cx = audio_start_x + static_cast<float>(b) * status_audio_btn_spacing;
        const bool hov = (ui.hovered_audio_btn == b);
        const int k = b - 1; // 0 = Previous; -1 = the "+" button before it
        const bool lit = (k == 1 && ui.playback_playing) || (k == 2 && !ui.playback_playing) ||
                         (k == 5 && settings.shuffle_mode);
        if (hov || lit) {
            if (ID2D1SolidColorBrush* cb = make_brush(target,
                                                      lit ? theme.accent : theme.overlayBase,
                                                      lit ? (hov ? 0.34f : 0.20f) : 0.14f)) {
                target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 9.0f, 9.0f), cb);
            }
        }
        const std::uint32_t ic_rgb =
            lit ? theme.accent : (hov ? theme.btnIconHover : theme.btnIcon);
        if (ID2D1SolidColorBrush* br = make_brush(target, ic_rgb, 1.0f)) {
            draw_transport_icon(target, br, k, cx, cy, settings.shuffle_mode);
        }
    }
}

void draw_status_bar_layer(ID2D1RenderTarget* target,
                           IDWriteTextFormat* fmt,
                           const ThemeColors& theme,
                           const Settings& settings,
                           const OverlayUiState& ui,
                           float window_w,
                           float window_h) {
    if (ui.status_reveal <= 0.01f || ui.screensaver_active) {
        return;
    }
    const float top = window_h - ui.status_reveal * statusbar_height;
    const D2D1_RECT_F bar = D2D1::RectF(0.0f, top, window_w, top + statusbar_height);

    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.95f)) {
        target->FillRectangle(bar, bg);
    }
    if (ID2D1SolidColorBrush* div = make_brush(target, theme.divider, 1.0f)) {
        target->DrawLine(D2D1::Point2F(0.0f, top), D2D1::Point2F(window_w, top), div, 1.0f);
    }

    const std::wstring left_info = status_left_info(ui);
    const std::wstring right_info = status_right_info(settings, ui);

    const D2D1_RECT_F slider_track =
        status_volume_slider_rect(window_w, window_h, ui.status_reveal);
    const float cy = (slider_track.top + slider_track.bottom) * 0.5f;
    const StatusLayout layout = layout_status_bar(window_w);

    draw_status_volume_slider(target, theme, ui, layout, slider_track, cy);
    draw_status_transport(target, theme, settings, ui, layout.audio_start_x, cy);
    const float left_text_right = layout.title_right;

    if (has_subtune_selector(ui)) {
        draw_subtune_selector(target, fmt, theme, ui, layout, cy);
    }

    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 0.88f)) {
        if (left_text_right > 24.0f) {
            target->PushAxisAlignedClip(D2D1::RectF(12.0f, top, left_text_right, bar.bottom),
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            // Ping-pong marquee offset (0 when the text fits).
            const float shift = std::max(0.0f, ui.title_scroll_px);
            draw_text_str(target,
                          fmt,
                          tb,
                          left_info,
                          D2D1::RectF(14.0f - shift, top, left_text_right + 4000.0f, bar.bottom));
            target->PopAxisAlignedClip();
        }
        if (fmt != nullptr) {
            draw_text_str(
                target,
                fmt,
                tb,
                L"Vol:",
                D2D1::RectF(
                    layout.vol_label_left, top, layout.vol_label_right + 10.0f, bar.bottom));
            draw_text_str(
                target,
                fmt,
                tb,
                std::to_wstring(ui.volume_percent) + L"%",
                D2D1::RectF(layout.percent_left, top, layout.percent_left + 40.0f, bar.bottom));
            if (layout.show_right_info) {
                draw_status_right_info(target, fmt, tb, theme, layout, right_info, top, bar.bottom);
            }
        }
    }
    draw_thumbtack_button(target,
                          theme,
                          window_w - 18.0f,
                          top + statusbar_height * 0.5f,
                          settings.pin_status_bar,
                          ui.status_pin_hovered);
}

void draw_search_bar_layer(ID2D1RenderTarget* target,
                           IDWriteTextFormat* fmt,
                           const ThemeColors& theme,
                           const OverlayUiState& ui,
                           const std::wstring& query,
                           std::size_t match_index,
                           std::size_t match_total,
                           float window_w) {
    if (!ui.search_visible || ui.screensaver_active) {
        return;
    }
    const float top = titlebar_height + 1.0f + ui.menu_reveal * menubar_height + 8.0f;
    const float w = 340.0f;
    const D2D1_RECT_F card =
        D2D1::RectF(window_w - w - 22.0f, top, window_w - 22.0f, top + searchbar_height);

    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.97f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 8.0f, 8.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.accent, 0.9f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 8.0f, 8.0f), bdr, 1.2f);
    }

    const std::wstring label = L"Find: " + query + L"|";
    const std::wstring count_str =
        query.empty()
            ? L"Type to search"
            : (match_total == 0
                   ? L"0/0"
                   : (std::to_wstring(match_index + 1) + L"/" + std::to_wstring(match_total)));

    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(target,
                      fmt,
                      tb,
                      label,
                      D2D1::RectF(card.left + 12.0f, card.top, card.right - 84.0f, card.bottom));
        if (fmt != nullptr) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            draw_text_str(
                target,
                fmt,
                tb,
                count_str,
                D2D1::RectF(card.right - 82.0f, card.top, card.right - 12.0f, card.bottom));
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }
}

namespace {

void draw_dropdown_row(ID2D1RenderTarget* target,
                       IDWriteTextFormat* fmt,
                       const ThemeColors& theme,
                       const DropdownEntry& e,
                       const D2D1_RECT_F& row_rect,
                       bool hovered) {
    if (e.separator) {
        if (ID2D1SolidColorBrush* div = make_brush(target, theme.divider, 1.0f)) {
            const float cy = (row_rect.top + row_rect.bottom) * 0.5f;
            target->DrawLine(D2D1::Point2F(row_rect.left + 6.0f, cy),
                             D2D1::Point2F(row_rect.right - 6.0f, cy),
                             div,
                             1.0f);
        }
        return;
    }
    if (hovered && e.enabled) {
        if (ID2D1SolidColorBrush* hb = make_brush(target, theme.accent, 0.25f)) {
            target->FillRoundedRectangle(D2D1::RoundedRect(row_rect, 5.0f, 5.0f), hb);
        }
    }
    ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, e.enabled ? 1.0f : 0.45f);
    if (tb == nullptr) {
        return;
    }
    const std::wstring prefix = e.checked ? L"✓ " : L"    ";
    draw_text_str(
        target,
        fmt,
        tb,
        prefix + e.label,
        D2D1::RectF(row_rect.left + 8.0f, row_rect.top, row_rect.right - 70.0f, row_rect.bottom));
    if (!e.shortcut.empty() && fmt != nullptr) {
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        draw_text_str(
            target,
            fmt,
            tb,
            e.shortcut,
            D2D1::RectF(
                row_rect.right - 74.0f, row_rect.top, row_rect.right - 10.0f, row_rect.bottom));
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
}

void draw_dropdown_scrollbar(ID2D1RenderTarget* target,
                             const ThemeColors& theme,
                             const DropdownGeometry& geo,
                             bool dragging) {
    if (geo.max_scroll <= 0.0f) {
        return;
    }
    if (ID2D1SolidColorBrush* track = make_brush(target, theme.overlayBase, 0.10f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(geo.track, 3.0f, 3.0f), track);
    }
    if (ID2D1SolidColorBrush* thumb =
            make_brush(target, theme.overlayBase, dragging ? 0.65f : 0.38f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(geo.thumb, 3.0f, 3.0f), thumb);
    }
}

} // namespace

void draw_dropdown_layer(ID2D1RenderTarget* target,
                         IDWriteTextFormat* fmt,
                         const ThemeColors& theme,
                         const Settings& settings,
                         const OverlayUiState& ui,
                         float window_h) {
    if (ui.open_top_menu < 0 || ui.menu_reveal < 0.5f || ui.screensaver_active) {
        return;
    }
    const auto entries = build_top_menu_entries(ui.open_top_menu, settings, ui);
    const float menu_bottom = (titlebar_height + 1.0f) + ui.menu_reveal * menubar_height;
    const DropdownGeometry geo = dropdown_geometry(
        ui.open_top_menu, menu_bottom, entries.size(), window_h, dropdown_scroll_for(ui));
    const D2D1_RECT_F& panel = geo.panel;

    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.98f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(panel, 8.0f, 8.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.border, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(panel, 8.0f, 8.0f), bdr, 1.0f);
    }
    target->PushAxisAlignedClip(
        D2D1::RectF(panel.left, panel.top + 2.0f, panel.right, panel.bottom - 2.0f),
        D2D1_ANTIALIAS_MODE_ALIASED);
    const float right_pad = geo.max_scroll > 0.0f ? 14.0f : 6.0f;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const float ry =
            panel.top + dropdown_pad_y + static_cast<float>(i) * dropdown_row_h - geo.scroll;
        if (ry + dropdown_row_h < panel.top || ry > panel.bottom) {
            continue;
        }
        const D2D1_RECT_F row_rect =
            D2D1::RectF(panel.left + 6.0f, ry, panel.right - right_pad, ry + dropdown_row_h);
        draw_dropdown_row(target,
                          fmt,
                          theme,
                          entries[i],
                          row_rect,
                          static_cast<int>(i) == ui.hovered_dropdown_item);
    }
    target->PopAxisAlignedClip();
    draw_dropdown_scrollbar(target, theme, geo, ui.dropdown_scrollbar_dragging);
}

const wchar_t* font_preset_label(FontPreset font) noexcept {
    return font_label(font);
}

void draw_palette_dropdown_list(ID2D1RenderTarget* target,
                                IDWriteTextFormat* fmt,
                                const ThemeColors& theme,
                                const Settings& settings,
                                const OverlayUiState& ui,
                                float window_w,
                                float window_h) {
    if (!ui.palette_dropdown_open) {
        return;
    }
    const D2D1_RECT_F list = settings_palette_list_rect(window_w, window_h, ui.settings_scroll_px);
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.bg, 0.99f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(list, 8.0f, 8.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.accent, 0.9f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(list, 8.0f, 8.0f), bdr, 1.2f);
    }

    const D2D1_RECT_F clip =
        D2D1::RectF(list.left + 2.0f, list.top + 4.0f, list.right - 2.0f, list.bottom - 4.0f);
    target->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const auto& table = palettes();
    for (std::size_t i = 0; i < table.size(); ++i) {
        const float ry = list.top + 4.0f + static_cast<float>(i) * palette_dropdown_row_h -
                         ui.palette_dropdown_scroll;
        if (ry + palette_dropdown_row_h < clip.top || ry > clip.bottom) {
            continue;
        }
        const D2D1_RECT_F row =
            D2D1::RectF(list.left + 6.0f, ry, list.right - 16.0f, ry + palette_dropdown_row_h);
        const bool selected = (table[i].name == settings.palette_name);
        const bool hovered = (static_cast<int>(i) == ui.hovered_palette_item);
        if (selected || hovered) {
            if (ID2D1SolidColorBrush* hb =
                    make_brush(target, theme.accent, selected ? 0.28f : 0.16f)) {
                target->FillRoundedRectangle(D2D1::RoundedRect(row, 4.0f, 4.0f), hb);
            }
        }
        draw_palette_swatches(
            target, theme, table[i].name, row.right - 4.0f, (row.top + row.bottom) * 0.5f);
        if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
            const std::wstring prefix = selected ? L"✓ " : L"   ";
            draw_text_str(target,
                          fmt,
                          tb,
                          prefix + utf8_to_wide(table[i].name),
                          D2D1::RectF(row.left + 6.0f, row.top, row.right - 42.0f, row.bottom));
        }
    }
    target->PopAxisAlignedClip();

    // Custom scrollbar inside palette dropdown
    const float track_top = list.top + 6.0f;
    const float track_h = (list.bottom - list.top) - 12.0f;
    const float max_s = max_palette_dropdown_scroll();
    const float ratio = (palette_dropdown_visible_rows / static_cast<float>(table.size()));
    const float thumb_h = std::max(24.0f, track_h * ratio);
    const float thumb_y =
        track_top +
        (max_s > 0.0f ? (ui.palette_dropdown_scroll / max_s) * (track_h - thumb_h) : 0.0f);

    if (ID2D1SolidColorBrush* sb =
            make_brush(target, theme.overlayBase, ui.palette_scrollbar_dragging ? 0.65f : 0.38f)) {
        const D2D1_RECT_F tr =
            D2D1::RectF(list.right - 10.0f, thumb_y, list.right - 4.0f, thumb_y + thumb_h);
        target->FillRoundedRectangle(D2D1::RoundedRect(tr, 3.0f, 3.0f), sb);
    }
}

void draw_font_dropdown_list(ID2D1RenderTarget* target,
                             IDWriteTextFormat* fmt,
                             const ThemeColors& theme,
                             const Settings& settings,
                             const OverlayUiState& ui,
                             float window_w,
                             float window_h) {
    if (!ui.font_dropdown_open) {
        return;
    }
    const D2D1_RECT_F list = settings_font_list_rect(window_w, window_h, ui.settings_scroll_px);
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.995f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(list, 8.0f, 8.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.border, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(list, 8.0f, 8.0f), bdr, 1.2f);
    }

    target->PushAxisAlignedClip(
        D2D1::RectF(list.left + 2.0f, list.top + 4.0f, list.right - 2.0f, list.bottom - 4.0f),
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    for (std::size_t i = 0; i < font_dropdown_order().size(); ++i) {
        const float y = (list.top + 4.0f) + static_cast<float>(i) * palette_dropdown_row_h -
                        ui.font_dropdown_scroll;
        if (y + palette_dropdown_row_h < list.top || y > list.bottom) {
            continue;
        }
        const D2D1_RECT_F row =
            D2D1::RectF(list.left + 5.0f, y, list.right - 14.0f, y + palette_dropdown_row_h);
        const FontPreset fp = font_dropdown_order()[i];
        const bool selected = (settings.font == fp);
        const bool hovered = (ui.hovered_font_item == static_cast<int>(i));
        if (hovered || selected) {
            if (ID2D1SolidColorBrush* hb =
                    make_brush(target, theme.accent, hovered ? 0.28f : 0.16f)) {
                target->FillRoundedRectangle(D2D1::RoundedRect(row, 5.0f, 5.0f), hb);
            }
        }
        if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
            draw_text_str(target,
                          fmt,
                          tb,
                          font_preset_label(fp),
                          D2D1::RectF(row.left + 10.0f, row.top, row.right - 10.0f, row.bottom));
        }
    }
    target->PopAxisAlignedClip();

    // Custom scrollbar inside font dropdown
    const float track_top = list.top + 6.0f;
    const float track_h = (list.bottom - list.top) - 12.0f;
    const float max_s = max_font_dropdown_scroll();
    const float ratio =
        (font_dropdown_visible_rows / static_cast<float>(font_dropdown_order().size()));
    const float thumb_h = std::max(24.0f, track_h * ratio);
    const float thumb_y =
        track_top + (max_s > 0.0f ? (ui.font_dropdown_scroll / max_s) * (track_h - thumb_h) : 0.0f);

    if (ID2D1SolidColorBrush* sb =
            make_brush(target, theme.overlayBase, ui.font_scrollbar_dragging ? 0.65f : 0.38f)) {
        const D2D1_RECT_F tr =
            D2D1::RectF(list.right - 10.0f, thumb_y, list.right - 4.0f, thumb_y + thumb_h);
        target->FillRoundedRectangle(D2D1::RoundedRect(tr, 3.0f, 3.0f), sb);
    }
}

void draw_about_body(ID2D1RenderTarget* target,
                     const ThemeColors& theme,
                     const AboutLayout& lay,
                     float scroll) {
    const float top = lay.viewport.top - std::clamp(scroll, 0.0f, lay.max_scroll);
    target->PushAxisAlignedClip(lay.viewport, D2D1_ANTIALIAS_MODE_ALIASED);
    for (const AboutLayout::Block& block : lay.blocks) {
        ID2D1SolidColorBrush* brush =
            make_brush(target, theme.titleText, block.heading ? 1.0f : 0.86f);
        if (brush != nullptr && block.layout) {
            target->DrawTextLayout(
                D2D1::Point2F(lay.card.left + 22.0f, top + block.y), block.layout.get(), brush);
        }
    }
    target->PopAxisAlignedClip();
    if (lay.max_scroll > 0.0f) { // thin scrollbar, as in Settings
        const float track_h = (lay.viewport.bottom - lay.viewport.top) - 4.0f;
        const float thumb_h = std::max(24.0f, track_h * track_h / (track_h + lay.max_scroll));
        const float t = std::clamp(scroll, 0.0f, lay.max_scroll) / lay.max_scroll;
        const float y0 = lay.viewport.top + 2.0f + (track_h - thumb_h) * t;
        const float x = lay.card.right - 8.0f;
        if (ID2D1SolidColorBrush* b = make_brush(target, theme.titleText, 0.35f)) {
            target->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x - 2.0f, y0, x + 2.0f, y0 + thumb_h), 2.0f, 2.0f),
                b);
        }
    }
}

void draw_about_modal_layer(ID2D1RenderTarget* target,
                            IDWriteFactory* wf,
                            IDWriteTextFormat* fmt,
                            const ThemeColors& theme,
                            const OverlayUiState& ui,
                            float window_w,
                            float window_h) {
    if (!ui.about_modal_open) {
        return;
    }
    if (ID2D1SolidColorBrush* dim = make_brush(target, 0x000000, 0.45f)) {
        target->FillRectangle(D2D1::RectF(0.0f, titlebar_height, window_w, window_h), dim);
    }
    const AboutLayout& lay = about_layout(wf, window_w, window_h);
    const D2D1_RECT_F& card = lay.card;
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.99f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.border, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bdr, 1.2f);
    }
    IDWriteTextFormat* title_fmt = make_ui_format(wf, 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(
            target,
            title_fmt ? title_fmt : fmt,
            tb,
            std::wstring(PMNFO_WIDE(PMNFO_PRODUCT_NAME)) + L"  v" +
                PMNFO_WIDE(PMNFO_VERSION_STRING),
            D2D1::RectF(card.left + 22.0f, card.top + 16.0f, card.right - 50.0f, card.top + 44.0f));
    }
    draw_about_body(target, theme, lay, ui.about_scroll_px);
    draw_modal_close_button(target, theme, card, ui.hovered_modal_control == 0);
}

void draw_blocked_marker(ID2D1RenderTarget* target, D2D1_POINT_2F center, bool hovered);

void draw_message_ok_button(ID2D1RenderTarget* target,
                            IDWriteTextFormat* fmt,
                            const ThemeColors& theme,
                            const D2D1_RECT_F& card,
                            bool hovered) {
    const D2D1_RECT_F ok = message_modal_ok_rect(card);
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.accent, hovered ? 0.45f : 0.25f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(ok, 6.0f, 6.0f), bg);
    }
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        if (fmt != nullptr) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text_str(target, fmt, tb, L"OK", ok);
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }
}

void draw_message_modal_text(ID2D1RenderTarget* target,
                             IDWriteFactory* wf,
                             IDWriteTextFormat* fmt,
                             const ThemeColors& theme,
                             const OverlayUiState& ui,
                             const D2D1_RECT_F& card) {
    IDWriteTextFormat* title_fmt = make_ui_format(wf, 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* head_fmt = make_ui_format(wf, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* body_fmt =
        make_ui_format(wf, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    const float l = card.left + 22.0f;
    const float r = card.right - 22.0f;
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(
            target,
            title_fmt ? title_fmt : fmt,
            tb,
            ui.message_title,
            D2D1::RectF(l + 26.0f, card.top + 16.0f, card.right - 50.0f, card.top + 44.0f));
        draw_text_str(target,
                      head_fmt ? head_fmt : fmt,
                      tb,
                      ui.message_heading,
                      D2D1::RectF(l, card.top + 56.0f, r, card.top + 78.0f));
    }
    if (ID2D1SolidColorBrush* bb = make_brush(target, theme.btnIcon, 0.95f)) {
        draw_text_str(target,
                      body_fmt ? body_fmt : fmt,
                      bb,
                      ui.message_body,
                      D2D1::RectF(l, card.top + 84.0f, r, card.bottom - 58.0f));
    }
}

void draw_message_modal_layer(ID2D1RenderTarget* target,
                              IDWriteFactory* wf,
                              IDWriteTextFormat* fmt,
                              const ThemeColors& theme,
                              const OverlayUiState& ui,
                              float window_w,
                              float window_h) {
    if (!ui.message_modal_open) {
        return;
    }
    if (ID2D1SolidColorBrush* dim = make_brush(target, 0x000000, 0.45f)) {
        target->FillRectangle(D2D1::RectF(0.0f, titlebar_height, window_w, window_h), dim);
    }
    const D2D1_RECT_F card = message_modal_rect(window_w, window_h);
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.99f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.border, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bdr, 1.2f);
    }
    draw_blocked_marker(target, D2D1::Point2F(card.left + 31.0f, card.top + 30.0f), false);
    draw_message_modal_text(target, wf, fmt, theme, ui, card);
    draw_message_ok_button(target, fmt, theme, card, ui.hovered_modal_control == 1);
    draw_modal_close_button(target, theme, card, ui.hovered_modal_control == 0);
}

struct SettingsRowTexts {
    std::array<std::wstring, settings_row_total> labels;
    std::array<std::wstring, settings_row_total> values;
};

// Label and value of every Settings row, indexed by SettingsRow id.
SettingsRowTexts settings_row_texts(const Settings& settings, const OverlayUiState& ui) {
    const bool online = settings.playlist_source == PlaylistSource::online_url;
    const std::wstring active_pl_path =
        online
            ? (settings.online_playlist_url.empty() ? L"(Not set)" : settings.online_playlist_url)
            : (settings.local_playlist_path.empty() ? L"(None selected)"
                                                    : short_filename(settings.local_playlist_path));
    SettingsRowTexts t;
    t.labels = {L"Palette",
                L"Font Preset",
                L"Font Size",
                L"Pixel-Perfect Mode",
                L"Invert Palette",
                L"Auto-Scroll Speed",
                L"Minimize Button",
                L"Floating Dropzone (64×64)",
                L"Playlist Source",
                online ? L"Online Playlist URL (Paste)" : L"Playlist / Music File (Browse\u2026)",
                L"Online Music Playback",
                L"Show Quick Help on Start",
                L"SID Song Lengths (HVSC)",
                L"ANSI Shade Patterns"};
    t.values = {utf8_to_wide(settings.palette_name) + (ui.palette_dropdown_open ? L"  ▴" : L"  ▾"),
                std::wstring(font_preset_label(settings.font)) +
                    (ui.font_dropdown_open ? L"  ▴" : L"  ▾"),
                font_size_label(settings.zoom_percent),
                settings.pixel_perfect ? L"On" : L"Off",
                settings.inverted ? L"On" : L"Off",
                scroll_speed_label(settings.scroll_speed),
                settings.minimize_to_tray ? L"System Tray" : L"Windows Taskbar",
                settings.floating_dropzone ? L"Enabled (When in Tray)" : L"Disabled",
                online ? L"Online Playlist (URL)" : L"Local Playlist / File",
                active_pl_path,
                online_consent_label(settings.online_music_consent),
                settings.show_quick_help ? L"On" : L"Off",
                ui.song_lengths_text,
                ansi_shade_label(settings.ansi_shade_mode)};
    return t;
}

void draw_settings_section_labels(ID2D1RenderTarget* target,
                                  IDWriteFactory* wf,
                                  const ThemeColors& theme,
                                  const SettingsLayout& lay) {
    IDWriteTextFormat* label_fmt = make_ui_format(wf, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    ID2D1SolidColorBrush* brush = make_brush(target, theme.titleText, 0.55f);
    if (label_fmt == nullptr || brush == nullptr) {
        return;
    }
    for (const auto& [title, rect] : lay.section_labels) {
        draw_text_str(target,
                      label_fmt,
                      brush,
                      title,
                      D2D1::RectF(rect.left, rect.top + 4.0f, rect.right, rect.bottom));
    }
}

void draw_settings_row(ID2D1RenderTarget* target,
                       IDWriteTextFormat* fmt,
                       const ThemeColors& theme,
                       const Settings& settings,
                       const OverlayUiState& ui,
                       int id,
                       const D2D1_RECT_F& row,
                       const std::wstring& label,
                       const std::wstring& value) {
    const auto palette_id = static_cast<int>(SettingsRow::palette);
    const bool hov = (ui.hovered_modal_control == id + 1) ||
                     (id == palette_id && ui.palette_dropdown_open) ||
                     (id == static_cast<int>(SettingsRow::font_preset) && ui.font_dropdown_open);
    if (ID2D1SolidColorBrush* rbg =
            make_brush(target, hov ? theme.accent : theme.overlayBase, hov ? 0.22f : 0.07f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), rbg);
    }
    if (id == palette_id) {
        draw_palette_swatches(
            target, theme, settings.palette_name, row.right - 8.0f, (row.top + row.bottom) * 0.5f);
    }
    const bool dimmed = ui.ansi_document && settings_row_disabled_for_ansi(id);
    ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, dimmed ? 0.45f : 1.0f);
    if (tb == nullptr || fmt == nullptr) {
        return;
    }
    draw_text_str(target,
                  fmt,
                  tb,
                  label,
                  D2D1::RectF(row.left + 12.0f, row.top, row.left + 210.0f, row.bottom));
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    const float right_pad = (id == palette_id) ? 46.0f : 12.0f;
    draw_text_str(target,
                  fmt,
                  tb,
                  value,
                  D2D1::RectF(row.left + 200.0f, row.top, row.right - right_pad, row.bottom));
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
}

// Thin scrollbar on the card's right edge when the rows do not fit.
void draw_settings_scrollbar(ID2D1RenderTarget* target,
                             const ThemeColors& theme,
                             const SettingsLayout& lay) {
    if (lay.max_scroll <= 0.0f) {
        return;
    }
    const float track_top = lay.viewport.top + 2.0f;
    const float track_h = (lay.viewport.bottom - lay.viewport.top) - 4.0f;
    const float content_h = track_h + lay.max_scroll;
    const float thumb_h = std::max(24.0f, track_h * track_h / content_h);
    const float thumb_top = track_top + (track_h - thumb_h) * (lay.scroll / lay.max_scroll);
    const float x = lay.card.right - 8.0f;
    if (ID2D1SolidColorBrush* b = make_brush(target, theme.titleText, 0.35f)) {
        target->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(x - 2.0f, thumb_top, x + 2.0f, thumb_top + thumb_h), 2.0f, 2.0f),
            b);
    }
}

void draw_settings_modal_layer(ID2D1RenderTarget* target,
                               IDWriteFactory* wf,
                               IDWriteTextFormat* fmt,
                               const ThemeColors& theme,
                               const Settings& settings,
                               const OverlayUiState& ui,
                               float window_w,
                               float window_h) {
    if (!ui.settings_modal_open) {
        return;
    }
    if (ID2D1SolidColorBrush* dim = make_brush(target, 0x000000, 0.45f)) {
        target->FillRectangle(D2D1::RectF(0.0f, titlebar_height, window_w, window_h), dim);
    }

    const SettingsLayout lay = settings_layout(window_w, window_h, ui.settings_scroll_px);
    const D2D1_RECT_F& card = lay.card;
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.99f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.border, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bdr, 1.2f);
    }
    IDWriteTextFormat* title_fmt = make_ui_format(wf, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(
            target,
            title_fmt ? title_fmt : fmt,
            tb,
            L"pmNFO Settings",
            D2D1::RectF(card.left + 20.0f, card.top + 12.0f, card.right - 48.0f, card.top + 42.0f));
    }
    draw_modal_close_button(target, theme, card, ui.hovered_modal_control == 0);

    target->PushAxisAlignedClip(lay.viewport, D2D1_ANTIALIAS_MODE_ALIASED);
    draw_settings_section_labels(target, wf, theme, lay);
    const SettingsRowTexts texts = settings_row_texts(settings, ui);
    for (std::size_t id = 0; id < lay.rows.size(); ++id) {
        draw_settings_row(target,
                          fmt,
                          theme,
                          settings,
                          ui,
                          static_cast<int>(id),
                          lay.rows[id],
                          texts.labels[id],
                          texts.values[id]);
    }
    target->PopAxisAlignedClip();
    draw_settings_scrollbar(target, theme, lay);

    draw_palette_dropdown_list(target, fmt, theme, settings, ui, window_w, window_h);
    draw_font_dropdown_list(target, fmt, theme, settings, ui, window_w, window_h);
}

// URL / path box of Track Information: the selection and the scrolled text. An exact
// DirectWrite layout measures the selection, so it never overshoots the text.
void draw_track_info_url(ID2D1RenderTarget* target,
                         IDWriteFactory* wf,
                         IDWriteTextFormat* fmt,
                         const ThemeColors& theme,
                         const OverlayUiState& ui,
                         const D2D1_RECT_F& url_box) {
    target->PushAxisAlignedClip(
        D2D1::RectF(url_box.left, url_box.top, url_box.right, url_box.bottom),
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    ComPtr<IDWriteTextLayout> url_layout_owner;
    if (wf != nullptr && fmt != nullptr && !ui.track_url.empty()) {
        wf->CreateTextLayout(ui.track_url.c_str(),
                             static_cast<UINT32>(ui.track_url.size()),
                             fmt,
                             10000.0f,
                             url_box.bottom - url_box.top,
                             url_layout_owner.put());
    }
    IDWriteTextLayout* url_layout = url_layout_owner.get();

    if (ui.url_sel_start != ui.url_sel_end && url_layout != nullptr) {
        const std::size_t s0 = std::min(ui.url_sel_start, ui.url_sel_end);
        const std::size_t s1 =
            std::min(std::max(ui.url_sel_start, ui.url_sel_end), ui.track_url.size());
        if (s1 > s0) {
            DWRITE_HIT_TEST_METRICS htm = {};
            UINT32 actual_count = 0;
            const HRESULT hr = url_layout->HitTestTextRange(static_cast<UINT32>(s0),
                                                            static_cast<UINT32>(s1 - s0),
                                                            url_box.left - ui.url_scroll_px,
                                                            url_box.top,
                                                            &htm,
                                                            1,
                                                            &actual_count);
            if (SUCCEEDED(hr) && actual_count > 0) {
                if (ID2D1SolidColorBrush* sel = make_brush(target, theme.accent, 0.38f)) {
                    target->FillRectangle(D2D1::RectF(htm.left,
                                                      url_box.top + 3.0f,
                                                      htm.left + htm.width,
                                                      url_box.bottom - 3.0f),
                                          sel);
                }
            }
        }
    }
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        if (url_layout != nullptr) {
            target->DrawTextLayout(
                D2D1::Point2F(url_box.left - ui.url_scroll_px, url_box.top), url_layout, tb);
        } else {
            const float text_x = url_box.left - ui.url_scroll_px;
            const float text_w = std::max(400.0f, static_cast<float>(ui.track_url.size()) * 14.0f);
            draw_text_str(target,
                          fmt,
                          tb,
                          ui.track_url,
                          D2D1::RectF(text_x, url_box.top, text_x + text_w, url_box.bottom));
        }
    }
    target->PopAxisAlignedClip();
}

void draw_track_info_modal_layer(ID2D1RenderTarget* target,
                                 IDWriteFactory* wf,
                                 IDWriteTextFormat* fmt,
                                 const ThemeColors& theme,
                                 const OverlayUiState& ui,
                                 float window_w,
                                 float window_h) {
    if (!ui.track_info_modal_open) {
        return;
    }
    if (ID2D1SolidColorBrush* dim = make_brush(target, 0x000000, 0.45f)) {
        target->FillRectangle(D2D1::RectF(0.0f, titlebar_height, window_w, window_h), dim);
    }
    const TrackInfoLayout& layout = track_info_layout(wf, ui, window_w, window_h);
    const D2D1_RECT_F card = layout.card;
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.99f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.border, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bdr, 1.2f);
    }
    IDWriteTextFormat* title_fmt = make_ui_format(wf, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(
            target,
            title_fmt ? title_fmt : fmt,
            tb,
            L"Track Information",
            D2D1::RectF(card.left + 20.0f, card.top + 12.0f, card.right - 48.0f, card.top + 42.0f));
        const wchar_t* labels[TrackInfoLayout::row_count] = {
            L"Title:", L"Artist:", L"Album:", L"Format:", L"File:"};
        target->PushAxisAlignedClip(card, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (int i = 0; i < TrackInfoLayout::row_count; ++i) {
            if (!layout.present[i]) {
                continue;
            }
            draw_text_str(target, fmt, tb, labels[i], layout.labels[i]);
            if (layout.values[i]) {
                target->DrawTextLayout(layout.value_origin[i], layout.values[i].get(), tb);
            }
        }
        target->PopAxisAlignedClip();
        draw_text_str(target, fmt, tb, L"Source:", layout.source_label);
    }

    draw_track_info_url(target, wf, fmt, theme, ui, layout.url_box);

    const D2D1_RECT_F copy_btn = layout.copy_button;
    const bool copy_hov = (ui.hovered_modal_control == 1);
    if (ID2D1SolidColorBrush* cbg = make_brush(target, theme.accent, copy_hov ? 0.35f : 0.20f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(copy_btn, 6.0f, 6.0f), cbg);
    }
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        if (fmt != nullptr) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            draw_text_str(target, fmt, tb, L"Copy Track URL / Path to Clipboard", copy_btn);
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }

    draw_modal_close_button(target, theme, card, ui.hovered_modal_control == 0);
}

void draw_network_consent_modal_layer(ID2D1RenderTarget* target,
                                      IDWriteFactory* wf,
                                      IDWriteTextFormat* fmt,
                                      const ThemeColors& theme,
                                      const OverlayUiState& ui,
                                      float window_w,
                                      float window_h) {
    if (!ui.network_consent_modal_open) {
        return;
    }
    if (ID2D1SolidColorBrush* dim = make_brush(target, 0x000000, 0.50f)) {
        target->FillRectangle(D2D1::RectF(0.0f, titlebar_height, window_w, window_h), dim);
    }
    const D2D1_RECT_F card = network_consent_modal_rect(window_w, window_h);
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.99f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.accent, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bdr, 1.2f);
    }
    IDWriteTextFormat* title_fmt = make_ui_format(wf, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(
            target,
            title_fmt ? title_fmt : fmt,
            tb,
            L"Online Music Stream Consent",
            D2D1::RectF(card.left + 20.0f, card.top + 12.0f, card.right - 48.0f, card.top + 42.0f));
        draw_text_str(
            target,
            fmt,
            tb,
            L"Allow pmNFO to connect to the internet to stream this online track?",
            D2D1::RectF(card.left + 20.0f, card.top + 58.0f, card.right - 20.0f, card.top + 84.0f));
        const std::wstring target_line = ui.pending_consent_label.empty()
                                             ? L"External HTTP/HTTPS audio resource"
                                             : ui.pending_consent_label;
        draw_text_str(
            target,
            fmt,
            tb,
            target_line,
            D2D1::RectF(
                card.left + 20.0f, card.top + 86.0f, card.right - 20.0f, card.top + 112.0f));
    }

    const float by0 = card.bottom - 48.0f;
    const float by1 = card.bottom - 16.0f;
    const std::array<D2D1_RECT_F, 3> btns = {
        D2D1::RectF(card.left + 20.0f, by0, card.left + 145.0f, by1),
        D2D1::RectF(card.left + 155.0f, by0, card.left + 295.0f, by1),
        D2D1::RectF(card.left + 305.0f, by0, card.right - 20.0f, by1)};
    const std::array<const wchar_t*, 3> btexts = {L"Allow Once", L"Always Allow", L"Skip"};

    for (int i = 0; i < 3; ++i) {
        const bool hov = (ui.hovered_modal_control == i + 1);
        if (ID2D1SolidColorBrush* bbg = make_brush(
                target, (i < 2) ? theme.accent : theme.overlayBase, hov ? 0.38f : 0.18f)) {
            target->FillRoundedRectangle(
                D2D1::RoundedRect(btns[static_cast<std::size_t>(i)], 6.0f, 6.0f), bbg);
        }
        if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
            if (fmt != nullptr) {
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                draw_text_str(target,
                              fmt,
                              tb,
                              btexts[static_cast<std::size_t>(i)],
                              btns[static_cast<std::size_t>(i)]);
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        }
    }

    draw_modal_close_button(target, theme, card, ui.hovered_modal_control == 0);
}

// Open Playlist card: same dim layer, card, border, title, buttons and close button as the
// consent card; the default button (Enter) has an accent outline.
void draw_playlist_drop_modal_layer(ID2D1RenderTarget* target,
                                    IDWriteFactory* wf,
                                    IDWriteTextFormat* fmt,
                                    const ThemeColors& theme,
                                    const OverlayUiState& ui,
                                    float window_w,
                                    float window_h) {
    if (!ui.playlist_drop_modal_open) {
        return;
    }
    if (ID2D1SolidColorBrush* dim = make_brush(target, 0x000000, 0.50f)) {
        target->FillRectangle(D2D1::RectF(0.0f, titlebar_height, window_w, window_h), dim);
    }
    const D2D1_RECT_F card = playlist_drop_modal_rect(window_w, window_h);
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.99f)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bg);
    }
    if (ID2D1SolidColorBrush* bdr = make_brush(target, theme.accent, 1.0f)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(card, 12.0f, 12.0f), bdr, 1.2f);
    }
    IDWriteTextFormat* title_fmt = make_ui_format(wf, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(
            target,
            title_fmt ? title_fmt : fmt,
            tb,
            L"Open Playlist",
            D2D1::RectF(card.left + 20.0f, card.top + 12.0f, card.right - 48.0f, card.top + 42.0f));
        draw_text_str(
            target,
            fmt,
            tb,
            L"Load this playlist into the player, or open it as a text document?",
            D2D1::RectF(card.left + 20.0f, card.top + 58.0f, card.right - 20.0f, card.top + 84.0f));
        draw_text_trimmed(
            target,
            wf,
            fmt,
            tb,
            ui.playlist_drop_label,
            D2D1::RectF(
                card.left + 20.0f, card.top + 88.0f, card.right - 20.0f, card.top + 112.0f));
    }

    const std::array<const wchar_t*, 3> btexts = {L"Load Playlist", L"Open as Text", L"Cancel"};
    for (int i = 1; i <= 3; ++i) {
        const D2D1_RECT_F btn = playlist_drop_button_rect(card, i);
        const bool hov = (ui.hovered_modal_control == i);
        if (ID2D1SolidColorBrush* bbg = make_brush(
                target, (i < 3) ? theme.accent : theme.overlayBase, hov ? 0.38f : 0.18f)) {
            target->FillRoundedRectangle(D2D1::RoundedRect(btn, 6.0f, 6.0f), bbg);
        }
        if (i == ui.playlist_drop_default) {
            if (ID2D1SolidColorBrush* ring = make_brush(target, theme.accent, 1.0f)) {
                target->DrawRoundedRectangle(D2D1::RoundedRect(btn, 6.0f, 6.0f), ring, 1.2f);
            }
        }
        if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
            if (fmt != nullptr) {
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                draw_text_str(target, fmt, tb, btexts[static_cast<std::size_t>(i - 1)], btn);
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        }
    }

    draw_modal_close_button(target, theme, card, ui.hovered_modal_control == 0);
}

// Red counterpart of the track-information icon: same 8 px radius circle with an "X" glyph.
// Clickable: it reveals the failure reason; a hover ring signals that.
void draw_blocked_marker(ID2D1RenderTarget* target, D2D1_POINT_2F center, bool hovered) {
    if (hovered) {
        if (ID2D1SolidColorBrush* ring = make_brush(target, blocked_marker_rgb, 0.35f)) {
            target->FillEllipse(D2D1::Ellipse(center, 11.0f, 11.0f), ring);
        }
    }
    if (ID2D1SolidColorBrush* fill =
            make_brush(target, blocked_marker_rgb, hovered ? 1.0f : 0.88f)) {
        target->FillEllipse(D2D1::Ellipse(center, 8.0f, 8.0f), fill);
    }
    if (ID2D1SolidColorBrush* glyph = make_brush(target, 0xFFFFFF, 0.95f)) {
        constexpr float arm = 3.2f;
        target->DrawLine(D2D1::Point2F(center.x - arm, center.y - arm),
                         D2D1::Point2F(center.x + arm, center.y + arm),
                         glyph,
                         1.5f);
        target->DrawLine(D2D1::Point2F(center.x - arm, center.y + arm),
                         D2D1::Point2F(center.x + arm, center.y - arm),
                         glyph,
                         1.5f);
    }
}

struct RowTextBoxes {
    D2D1_RECT_F title{};
    D2D1_RECT_F artist{};
    bool has_artist = false;
};

// Title and artist boxes of a playlist row: left of the duration and the icon slot.
RowTextBoxes playlist_row_text_boxes(const D2D1_RECT_F& row,
                                     const PlaylistEntryInfo& item,
                                     bool is_current) noexcept {
    const bool blocked = (item.block_reason != EntryBlockReason::none);
    const bool show_meta = (!item.is_remote) || is_current;
    const bool has_duration = show_meta && item.duration_sec > 0;
    const float icon_edge = row.right - 26.0f;
    const float dur_right = (is_current || blocked) ? icon_edge : (row.right - 8.0f);
    const float title_right =
        has_duration ? (dur_right - 40.0f)
                     : ((is_current || blocked) ? (icon_edge - 2.0f) : (row.right - 8.0f));
    RowTextBoxes out;
    out.has_artist = show_meta && !item.artist.empty();
    out.title = D2D1::RectF(
        row.left + 10.0f, row.top + 2.0f, title_right, row.top + (out.has_artist ? 20.0f : 34.0f));
    out.artist = D2D1::RectF(row.left + 10.0f, row.top + 19.0f, title_right, row.bottom - 2.0f);
    return out;
}

// Natural width of `text` in `fmt`, cached (the playlist asks for every hovered row).
float cached_text_width(IDWriteFactory* wf, IDWriteTextFormat* fmt, const std::wstring& text) {
    static std::unordered_map<std::wstring, float> widths;
    if (widths.size() > 4096) {
        widths.clear();
    }
    const std::wstring key = std::to_wstring(reinterpret_cast<std::uintptr_t>(fmt)) + L"|" + text;
    auto it = widths.find(key);
    if (it != widths.end()) {
        return it->second;
    }
    const float w = measure_text_width(wf, fmt, text);
    widths.emplace(key, w);
    return w;
}

// Track position / seek bar in the playlist header, with the time text.
void draw_playlist_seek_bar(ID2D1RenderTarget* target,
                            IDWriteFactory* wf,
                            const ThemeColors& theme,
                            const OverlayUiState& ui,
                            const D2D1_RECT_F& srect) {
    const bool s_active = ui.seek_bar_hovered || ui.seek_bar_dragging;
    const float ratio = std::clamp(
        ui.seek_bar_dragging ? ui.seek_preview_ratio : ui.track_progress_ratio, 0.0f, 1.0f);
    if (ID2D1SolidColorBrush* tr_bg =
            make_brush(target, theme.overlayBase, s_active ? 0.28f : 0.18f)) {
        target->FillRectangle(srect, tr_bg);
    }
    if (ratio > 0.0f) {
        const float fill_x = srect.left + (srect.right - srect.left) * ratio;
        if (ID2D1SolidColorBrush* tr_fill =
                make_brush(target, theme.accent, s_active ? 1.0f : 0.85f)) {
            target->FillRectangle(D2D1::RectF(srect.left, srect.top, fill_x, srect.bottom),
                                  tr_fill);
        }
    }
    if (ID2D1SolidColorBrush* sbdr =
            make_brush(target, s_active ? theme.accent : theme.divider, s_active ? 0.9f : 0.8f)) {
        target->DrawRectangle(srect, sbdr, 1.0f);
    }
    draw_seek_bar_time(target, wf, theme, ui, srect, ratio);
}

// One playlist row at `ry`: highlight, title, length, information icon or unplayable
// marker, and artist.
void draw_playlist_row(ID2D1RenderTarget* target,
                       IDWriteFactory* wf,
                       IDWriteTextFormat* fmt,
                       IDWriteTextFormat* sub_fmt,
                       const ThemeColors& theme,
                       const OverlayUiState& ui,
                       const D2D1_RECT_F& panel,
                       std::size_t i,
                       float ry) {
    const D2D1_RECT_F row = D2D1::RectF(
        panel.left + 6.0f, ry + 2.0f, panel.right - 14.0f, ry + playlist_row_height - 2.0f);
    const bool is_current = (i == ui.active_playlist_index);
    const bool active = (is_current && ui.playback_playing);
    const bool hovered = (static_cast<int>(i) == ui.hovered_playlist_row);

    if (active || is_current || hovered) {
        if (ID2D1SolidColorBrush* hb =
                make_brush(target, theme.accent, active ? 0.28f : (is_current ? 0.18f : 0.14f))) {
            target->FillRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), hb);
        }
    }
    if (active || is_current) {
        if (ID2D1SolidColorBrush* bar = make_brush(target, theme.accent, active ? 1.0f : 0.55f)) {
            target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(row.left + 2.0f,
                                                                       row.top + 6.0f,
                                                                       row.left + 5.0f,
                                                                       row.bottom - 6.0f),
                                                           1.5f,
                                                           1.5f),
                                         bar);
        }
    }

    const auto& item = ui.playlist_items[i];
    const bool blocked = (item.block_reason != EntryBlockReason::none);
    const bool show_meta = (!item.is_remote) || is_current;
    const std::wstring dur_str =
        (show_meta && item.duration_sec > 0) ? format_mm_ss(item.duration_sec) : L"";
    // A blocked row shows the red marker in the track-information icon slot instead.
    const float marker_cx = panel.right - 26.0f;
    const float icon_edge = row.right - 26.0f;
    const float dur_right = (is_current || blocked) ? icon_edge : (row.right - 8.0f);
    const RowTextBoxes boxes = playlist_row_text_boxes(row, item, is_current);
    const float title_alpha = blocked ? 0.55f : (is_current ? 1.0f : 0.90f);

    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, title_alpha)) {
        draw_text_trimmed(target, wf, fmt, tb, item.display_title, boxes.title);
        if (!dur_str.empty() && fmt != nullptr) {
            if (sub_fmt != nullptr) {
                sub_fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            } else {
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            draw_text_str(
                target,
                sub_fmt ? sub_fmt : fmt,
                tb,
                dur_str,
                D2D1::RectF(dur_right - 42.0f, row.top + 2.0f, dur_right, row.bottom - 2.0f));
            if (sub_fmt != nullptr) {
                sub_fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            } else {
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        }
    }
    if (is_current && !blocked) {
        const float icx = panel.right - 26.0f;
        const float icy = ry + playlist_row_height * 0.5f;
        const bool ihov = ui.playlist_info_hovered;
        if (ID2D1SolidColorBrush* ibg =
                make_brush(target, ihov ? theme.accent : theme.overlayBase, ihov ? 0.34f : 0.16f)) {
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(icx, icy), 8.0f, 8.0f), ibg);
        }
        if (ID2D1SolidColorBrush* ibr =
                make_brush(target, ihov ? theme.accent : theme.btnIcon, 0.95f)) {
            // Frameless crisp vector "i" glyph (dot + stem) matching toolbar icon style
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(icx, icy - 3.0f), 1.1f, 1.1f), ibr);
            target->DrawLine(
                D2D1::Point2F(icx, icy - 0.5f), D2D1::Point2F(icx, icy + 3.8f), ibr, 1.5f);
        }
    }
    if (blocked) {
        draw_blocked_marker(target,
                            D2D1::Point2F(marker_cx, ry + playlist_row_height * 0.5f),
                            static_cast<int>(i) == ui.hovered_block_marker);
    }
    if (boxes.has_artist && sub_fmt != nullptr) {
        if (ID2D1SolidColorBrush* sb = make_brush(target, theme.btnIcon, 0.85f)) {
            draw_text_trimmed(target, wf, sub_fmt, sb, item.artist, boxes.artist);
        }
    }
}

// Scrollbar of the playlist list (only when the list overflows).
void draw_playlist_scrollbar(ID2D1RenderTarget* target,
                             const ThemeColors& theme,
                             const OverlayUiState& ui,
                             const D2D1_RECT_F& panel,
                             float top_off,
                             float bot_lim,
                             float list_top,
                             float list_bot) {
    const float max_s = max_playlist_scroll(ui.playlist_items.size(), top_off, bot_lim);
    if (max_s > 0.0f) {
        const float tr_top = list_top + 2.0f;
        const float tr_h = std::max(1.0f, (list_bot - list_top) - 4.0f);
        const float vis_ratio =
            tr_h /
            std::max(1.0f, static_cast<float>(ui.playlist_items.size()) * playlist_row_height);
        const float thumb_h = std::clamp(tr_h * vis_ratio, 26.0f, tr_h);
        const float thumb_y = tr_top + (ui.playlist_scroll_px / max_s) * (tr_h - thumb_h);
        // Thin at rest; hover and drag widen it (drag is the most opaque).
        const float active = std::clamp(ui.playlist_scrollbar_active, 0.0f, 1.0f);
        const float full_alpha = ui.playlist_scrollbar_dragging ? 0.72f : 0.62f;
        if (ID2D1SolidColorBrush* sb =
                make_brush(target, theme.overlayBase, 0.40f + (full_alpha - 0.40f) * active)) {
            const float w_bar = 5.0f + 3.0f * active;
            target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(panel.right - 4.0f - w_bar,
                                                                       thumb_y,
                                                                       panel.right - 4.0f,
                                                                       thumb_y + thumb_h),
                                                           w_bar * 0.5f,
                                                           w_bar * 0.5f),
                                         sb);
        }
    }
}

void draw_playlist_panel_layer(ID2D1RenderTarget* target,
                               IDWriteFactory* wf,
                               IDWriteTextFormat* fmt,
                               const ThemeColors& theme,
                               const Settings& settings,
                               const OverlayUiState& ui,
                               float window_w,
                               float window_h) {
    if (!settings.playlist_panel_open || ui.screensaver_active) {
        return;
    }
    const float top_off = titlebar_height + 1.0f + (settings.pin_menu_bar ? menubar_height : 0.0f);
    const float bot_lim = window_h - (settings.pin_status_bar ? statusbar_height : 0.0f);
    const D2D1_RECT_F panel = playlist_panel_rect(window_w, top_off, bot_lim);

    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.98f)) {
        target->FillRectangle(panel, bg);
    }
    if (ID2D1SolidColorBrush* div = make_brush(target, theme.divider, 1.0f)) {
        target->DrawLine(D2D1::Point2F(panel.left, panel.top),
                         D2D1::Point2F(panel.left, panel.bottom),
                         div,
                         1.0f);
        target->DrawLine(D2D1::Point2F(panel.left, panel.top + playlist_header_h),
                         D2D1::Point2F(panel.right, panel.top + playlist_header_h),
                         div,
                         1.0f);
    }

    IDWriteTextFormat* hdr_fmt = make_ui_format(wf, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    IDWriteTextFormat* sub_fmt = make_ui_format(wf, 11.0f, DWRITE_FONT_WEIGHT_NORMAL);
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        draw_text_str(
            target,
            hdr_fmt ? hdr_fmt : fmt,
            tb,
            L"Playlist",
            D2D1::RectF(
                panel.left + 12.0f, panel.top, panel.left + 72.0f, panel.top + playlist_header_h));
    }

    // Rectangular track position / seek bar to the right of "Playlist" header with proportional gap
    draw_playlist_seek_bar(
        target, wf, theme, ui, playlist_seek_bar_rect(window_w, top_off, bot_lim));

    const float list_top = panel.top + playlist_header_h + 4.0f;
    const float list_bot = panel.bottom - 4.0f;
    target->PushAxisAlignedClip(
        D2D1::RectF(panel.left + 2.0f, list_top, panel.right - 2.0f, list_bot),
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (ui.playlist_items.empty()) {
        if (ID2D1SolidColorBrush* eb = make_brush(target, theme.btnIcon, 0.85f)) {
            if (fmt != nullptr) {
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                draw_text_str(target,
                              fmt,
                              eb,
                              ui.playlist_loading
                                  ? L"Loading playlist\u2026"
                                  : L"No playlist loaded.\nSelect a playlist or music file in "
                                    L"Settings.",
                              D2D1::RectF(panel.left + 18.0f,
                                          list_top + 24.0f,
                                          panel.right - 18.0f,
                                          list_top + 96.0f));
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        }
    }

    for (std::size_t i = 0; i < ui.playlist_items.size(); ++i) {
        const float ry =
            list_top + static_cast<float>(i) * playlist_row_height - ui.playlist_scroll_px;
        if (ry + playlist_row_height < list_top || ry > list_bot) {
            continue;
        }
        draw_playlist_row(target, wf, fmt, sub_fmt, theme, ui, panel, i, ry);
    }
    target->PopAxisAlignedClip();

    draw_playlist_scrollbar(target, theme, ui, panel, top_off, bot_lim, list_top, list_bot);
}

} // namespace

namespace {

constexpr float tooltip_max_text_w = 480.0f - 16.0f;
constexpr float tooltip_pad = 8.0f;

struct TextBlock {
    ComPtr<IDWriteTextLayout> layout;
    float w = 0.0f;
    float h = 0.0f;
};

TextBlock wrapped_block(IDWriteFactory* wf, IDWriteTextFormat* fmt, const std::wstring& text) {
    TextBlock b;
    DWRITE_TEXT_METRICS m{};
    if (wf == nullptr || fmt == nullptr || text.empty() ||
        FAILED(wf->CreateTextLayout(text.c_str(),
                                    static_cast<UINT32>(text.size()),
                                    fmt,
                                    tooltip_max_text_w,
                                    2000.0f,
                                    b.layout.put())) ||
        !b.layout || FAILED(b.layout->GetMetrics(&m))) {
        b.layout = ComPtr<IDWriteTextLayout>();
        return b;
    }
    b.w = std::ceil(m.widthIncludingTrailingWhitespace);
    b.h = std::ceil(m.height);
    return b;
}

// Box of the tooltip: right of and below the pointer, flipped to the other side when it would
// leave the window, then kept 8 px inside it.
D2D1_RECT_F tooltip_box(float px, float py, float w, float h, float window_w, float window_h) {
    float x = px + 16.0f;
    float y = py + 16.0f;
    if (x + w > window_w - 8.0f) {
        x = px - 16.0f - w;
    }
    if (y + h > window_h - 8.0f) {
        y = py - 16.0f - h;
    }
    x = std::clamp(x, 8.0f, std::max(8.0f, window_w - 8.0f - w));
    y = std::clamp(y, 8.0f, std::max(8.0f, window_h - 8.0f - h));
    return D2D1::RectF(x, y, x + w, y + h);
}

void draw_playlist_tooltip_layer(ID2D1RenderTarget* target,
                                 IDWriteFactory* wf,
                                 const ThemeColors& theme,
                                 const Settings& settings,
                                 const OverlayUiState& ui,
                                 float window_w,
                                 float window_h) {
    if (!ui.tooltip_visible || !settings.playlist_panel_open || any_modal_open(ui) ||
        ui.tooltip_row < 0 ||
        static_cast<std::size_t>(ui.tooltip_row) >= ui.playlist_items.size()) {
        return;
    }
    const PlaylistEntryInfo& item = ui.playlist_items[static_cast<std::size_t>(ui.tooltip_row)];
    const TextBlock title = wrapped_block(
        wf,
        make_ui_format(wf, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true),
        item.display_title);
    const TextBlock artist = wrapped_block(
        wf,
        make_ui_format(wf, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true),
        item.artist);
    if (!title.layout) {
        return;
    }
    const float gap = artist.layout ? 4.0f : 0.0f;
    const float w = std::max(title.w, artist.w) + 2.0f * tooltip_pad;
    const float h = title.h + gap + artist.h + 2.0f * tooltip_pad;
    const D2D1_RECT_F box = tooltip_box(ui.tooltip_x, ui.tooltip_y, w, h, window_w, window_h);
    const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(box, 6.0f, 6.0f);
    if (ID2D1SolidColorBrush* bg = make_brush(target, theme.titleBg, 0.96f)) {
        target->FillRoundedRectangle(rounded, bg);
    }
    if (ID2D1SolidColorBrush* border = make_brush(target, theme.accent, 0.9f)) {
        target->DrawRoundedRectangle(rounded, border, 1.0f);
    }
    const D2D1_POINT_2F origin = D2D1::Point2F(box.left + tooltip_pad, box.top + tooltip_pad);
    if (ID2D1SolidColorBrush* tb = make_brush(target, theme.titleText, 1.0f)) {
        target->DrawTextLayout(origin, title.layout.get(), tb);
    }
    if (artist.layout) {
        if (ID2D1SolidColorBrush* sb = make_brush(target, theme.btnIcon, 0.95f)) {
            target->DrawTextLayout(
                D2D1::Point2F(origin.x, origin.y + title.h + gap), artist.layout.get(), sb);
        }
    }
}

} // namespace

namespace {

constexpr float info_pad = 20.0f;
constexpr float info_min_w = 460.0f;
constexpr float info_row_h = 26.0f;
constexpr UINT32 info_max_lines = 3;

struct WrappedValue {
    ComPtr<IDWriteTextLayout> layout;
    float line_h = 17.0f;
    float height = 17.0f;
};

// `text` laid out at `width`, wrapped at word boundaries (inside a word only when it is longer
// than a line). Returns nothing when the layout cannot be created.
ComPtr<IDWriteTextLayout>
wrapped_layout(IDWriteFactory* wf, IDWriteTextFormat* fmt, const std::wstring& text, float width) {
    ComPtr<IDWriteTextLayout> layout;
    if (wf == nullptr || fmt == nullptr ||
        FAILED(wf->CreateTextLayout(text.c_str(),
                                    static_cast<UINT32>(text.size()),
                                    fmt,
                                    std::max(1.0f, width),
                                    100000.0f,
                                    layout.put())) ||
        !layout) {
        return ComPtr<IDWriteTextLayout>();
    }
    if (FAILED(layout->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK))) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    return layout;
}

std::vector<DWRITE_LINE_METRICS> line_metrics(IDWriteTextLayout* layout) {
    UINT32 count = 0;
    layout->GetLineMetrics(nullptr, 0, &count);
    std::vector<DWRITE_LINE_METRICS> lines(count);
    if (count == 0 || FAILED(layout->GetLineMetrics(lines.data(), count, &count))) {
        lines.clear();
    }
    return lines;
}

// `text` wrapped at `width` and cut to at most 3 lines: when it needs more, the longest prefix
// that still fits in 3 lines together with a trailing ellipsis is kept (found by bisection, so
// the result does not depend on how DirectWrite trims multi-line overflow).
WrappedValue
wrapped_value(IDWriteFactory* wf, IDWriteTextFormat* fmt, const std::wstring& text, float width) {
    WrappedValue v;
    const std::wstring shown = text.empty() ? std::wstring(L" ") : text;
    v.layout = wrapped_layout(wf, fmt, shown, width);
    if (!v.layout) {
        return v;
    }
    std::vector<DWRITE_LINE_METRICS> lines = line_metrics(v.layout.get());
    if (lines.size() > info_max_lines) {
        std::size_t lo = 0;
        std::size_t hi = shown.size();
        while (lo < hi) {
            const std::size_t mid = (lo + hi + 1) / 2;
            ComPtr<IDWriteTextLayout> probe =
                wrapped_layout(wf, fmt, shown.substr(0, mid) + L"\u2026", width);
            if (probe && line_metrics(probe.get()).size() <= info_max_lines) {
                lo = mid;
            } else {
                hi = mid - 1;
            }
        }
        std::wstring cut = shown.substr(0, lo);
        while (!cut.empty() && cut.back() == L' ') {
            cut.pop_back();
        }
        v.layout = wrapped_layout(wf, fmt, cut + L"\u2026", width);
        lines = v.layout ? line_metrics(v.layout.get()) : std::vector<DWRITE_LINE_METRICS>();
    }
    if (lines.empty()) {
        return v;
    }
    v.line_h = lines[0].height;
    v.height = 0.0f;
    for (std::size_t i = 0; i < std::min<std::size_t>(lines.size(), info_max_lines); ++i) {
        v.height += lines[i].height;
    }
    return v;
}

void offset_rect(D2D1_RECT_F& r, float dx, float dy) noexcept {
    r.left += dx;
    r.right += dx;
    r.top += dy;
    r.bottom += dy;
}

// Card width: the label column plus the widest value, 460 px up to the window width - 48 px.
float track_info_card_width(IDWriteFactory* wf,
                            const std::wstring* const* values,
                            int count,
                            float label_col,
                            float window_w) {
    IDWriteTextFormat* fmt = make_ui_format(wf, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    float need = 0.0f;
    for (int i = 0; i < count; ++i) {
        need = std::max(need, wf != nullptr ? cached_text_width(wf, fmt, *values[i]) : 0.0f);
    }
    const float max_w = std::max(240.0f, window_w - 48.0f);
    return std::min(max_w, std::max(info_min_w, 2.0f * info_pad + label_col + need + 4.0f));
}

TrackInfoLayout build_track_info_layout(IDWriteFactory* wf,
                                        const OverlayUiState& ui,
                                        float window_w,
                                        float window_h) {
    TrackInfoLayout out;
    IDWriteTextFormat* fmt = make_ui_format(wf, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* wrap_fmt =
        make_ui_format(wf, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    float label_w = 42.0f;
    for (const wchar_t* name :
         {L"Title:", L"Artist:", L"Album:", L"Format:", L"Source:", L"File:"}) {
        label_w = std::max(label_w, wf != nullptr ? cached_text_width(wf, fmt, name) : 0.0f);
    }
    const float label_col = std::ceil(label_w) + 12.0f;
    const std::wstring* values[TrackInfoLayout::row_count] = {
        &ui.track_title, &ui.track_artist, &ui.track_album, &ui.track_format, &ui.track_member};
    const float card_w =
        track_info_card_width(wf, values, TrackInfoLayout::row_count, label_col, window_w);
    out.value_x = info_pad + label_col;
    out.has_member = !ui.track_member.empty();
    float y = 54.0f;
    auto add_row = [&](int i) {
        WrappedValue v = wrapped_value(wf, wrap_fmt, *values[i], card_w - out.value_x - info_pad);
        const float inset = std::max(0.0f, (info_row_h - v.line_h) * 0.5f);
        out.labels[i] = D2D1::RectF(info_pad, y, out.value_x, y + info_row_h);
        out.value_origin[i] = D2D1::Point2F(out.value_x, y + inset);
        out.values[i] = std::move(v.layout);
        out.present[i] = true;
        y += std::max(28.0f, v.height + 2.0f * inset + 2.0f);
    };
    // Title, Artist, Album (with an album tag), Format; File comes below Source.
    for (int i = 0; i < 4; ++i) {
        if (i != 2 || !ui.track_album.empty()) {
            add_row(i);
        }
    }
    out.source_label = D2D1::RectF(info_pad, y, out.value_x, y + 28.0f);
    out.url_box = D2D1::RectF(out.value_x, y, card_w - info_pad, y + 28.0f);
    y += 28.0f;
    if (out.has_member) {
        add_row(4);
    }
    y += 36.0f;
    out.copy_button = D2D1::RectF(info_pad, y, card_w - info_pad, y + 32.0f);
    const float card_h = std::min(y + 32.0f + 16.0f, std::max(160.0f, window_h - 48.0f));
    const float left = std::floor((window_w - card_w) * 0.5f);
    const float top = std::floor((window_h - card_h) * 0.5f);
    out.card = D2D1::RectF(left, top, left + card_w, top + card_h);
    for (D2D1_RECT_F& r : out.labels) {
        offset_rect(r, left, top);
    }
    for (D2D1_RECT_F* r : {&out.source_label, &out.url_box, &out.copy_button}) {
        offset_rect(*r, left, top);
    }
    for (D2D1_POINT_2F& p : out.value_origin) {
        p.x += left;
        p.y += top;
    }
    out.value_x += left;
    return out;
}

} // namespace

const TrackInfoLayout&
track_info_layout(IDWriteFactory* wf, const OverlayUiState& ui, float window_w, float window_h) {
    static TrackInfoLayout cached;
    static std::wstring cached_key;
    static const IDWriteFactory* cached_factory = nullptr; // identity only
    const std::wstring key = ui.track_title + L'\x1F' + ui.track_artist + L'\x1F' + ui.track_album +
                             L'\x1F' + ui.track_format + L'\x1F' + ui.track_member + L'\x1F' +
                             std::to_wstring(std::lround(window_w)) + L'x' +
                             std::to_wstring(std::lround(window_h));
    if (key != cached_key || wf != cached_factory || !cached.values[0]) {
        cached = build_track_info_layout(wf, ui, window_w, window_h);
        cached_key = key;
        cached_factory = wf;
    }
    return cached;
}

bool any_modal_open(const OverlayUiState& ui) noexcept {
    return ui.settings_modal_open || ui.about_modal_open || ui.track_info_modal_open ||
           ui.network_consent_modal_open || ui.message_modal_open || ui.playlist_drop_modal_open;
}

bool playlist_row_truncated(IDWriteFactory* write_factory,
                            const OverlayUiState& ui,
                            std::size_t row,
                            float window_w,
                            float top_offset,
                            float bottom_limit) {
    if (row >= ui.playlist_items.size()) {
        return false;
    }
    const D2D1_RECT_F panel = playlist_panel_rect(window_w, top_offset, bottom_limit);
    const D2D1_RECT_F row_rect =
        D2D1::RectF(panel.left + 6.0f, 0.0f, panel.right - 14.0f, playlist_row_height - 4.0f);
    const PlaylistEntryInfo& item = ui.playlist_items[row];
    const RowTextBoxes boxes =
        playlist_row_text_boxes(row_rect, item, row == ui.active_playlist_index);
    IDWriteTextFormat* title_fmt = make_ui_format(write_factory, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    IDWriteTextFormat* sub_fmt = make_ui_format(write_factory, 11.0f, DWRITE_FONT_WEIGHT_NORMAL);
    const bool title_cut = cached_text_width(write_factory, title_fmt, item.display_title) >
                           boxes.title.right - boxes.title.left;
    const bool artist_cut =
        boxes.has_artist && cached_text_width(write_factory, sub_fmt, item.artist) >
                                boxes.artist.right - boxes.artist.left;
    return title_cut || artist_cut;
}

void draw_overlay_bars_and_modals(ID2D1RenderTarget* target,
                                  IDWriteFactory* write_factory,
                                  const ThemeColors& theme,
                                  const Settings& settings,
                                  const OverlayUiState& ui,
                                  const std::wstring& search_query,
                                  std::size_t match_index,
                                  std::size_t match_total,
                                  float window_w,
                                  float window_h) {
    if (target == nullptr) {
        return;
    }
    // Animated alpha values create new cache keys; prune at frame start when no pointer from
    // the previous frame is alive any more.
    if (overlay_cache().brushes.size() > 1024) {
        overlay_cache().brushes.clear();
    }
    IDWriteTextFormat* fmt = make_ui_format(write_factory, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    status_right_info_width() =
        cached_text_width(write_factory, fmt, status_right_info(settings, ui));

    draw_playlist_panel_layer(target, write_factory, fmt, theme, settings, ui, window_w, window_h);
    draw_menu_bar_layer(target, fmt, theme, settings, ui, window_w);
    draw_status_bar_layer(target, fmt, theme, settings, ui, window_w, window_h);
    draw_search_bar_layer(target, fmt, theme, ui, search_query, match_index, match_total, window_w);
    draw_dropdown_layer(target, fmt, theme, settings, ui, window_h);
    draw_settings_modal_layer(target, write_factory, fmt, theme, settings, ui, window_w, window_h);
    draw_about_modal_layer(target, write_factory, fmt, theme, ui, window_w, window_h);
    draw_track_info_modal_layer(target, write_factory, fmt, theme, ui, window_w, window_h);
    draw_network_consent_modal_layer(target, write_factory, fmt, theme, ui, window_w, window_h);
    draw_playlist_drop_modal_layer(target, write_factory, fmt, theme, ui, window_w, window_h);
    draw_message_modal_layer(target, write_factory, fmt, theme, ui, window_w, window_h);
    draw_playlist_tooltip_layer(target, write_factory, theme, settings, ui, window_w, window_h);
}

namespace {

struct AboutText {
    const wchar_t* text;
    bool heading;
};

// The About text: the tagline, then the sections in alphabetical order.
constexpr std::array<AboutText, 11> about_texts = {{
    {L"The Definitive NFO Viewer - a native Windows viewer for NFO, ASCII and ANSI art "
     L"with a built-in retro music player.",
     false},
    {L"Author", true},
    {L"prasmike", false},
    {L"Documents", true},
    {L"NFO, DIZ, TXT and ASC files in CP437 with 12 fonts (including the VGA and Amiga Topaz "
     L"bitmap fonts), palettes, zoom and pixel-perfect mode. ANSI art with SAUCE records and "
     L"iCE colours. Search, text selection and copy, and full-document PNG export (Ctrl+E).",
     false},
    {L"Effects", true},
    {L"22 effects: Auto Scroll, combinable effects such as CRT Scanlines, Phosphor Bloom, Copper "
     L"Bars, VHS Glitch and Playing With Water, and colouring effects such as Summer Flames, "
     L"Ocean Waves and Matrix Flow. Screensaver Mode (F11).",
     false},
    {L"Music", true},
    {L"Tracker modules via libopenmpt (MOD, XM, S3M, IT, MPTM, MO3 and many more). C64 SID with "
     L"HVSC song lengths. NSF, NSFE, GBS, SAP, KSS, HES, AY, SPC, VGM, VGZ and GYM with "
     L"loop-detected lengths. MP3, OGG, FLAC and WAV with ID3v2, Lyrics3, Vorbis comment and RIFF "
     L"tags. ZIP and gzip archives; M3U, M3U8 and PLS playlists. Online sources play only with "
     L"your consent.",
     false},
    {L"Shortcuts", true},
    {L"Shortcuts are shown next to every menu item (Alt opens the menu bar).", false},
}};

constexpr float about_title_h = 52.0f; // title row above the scrolling body
constexpr float about_pad = 22.0f;

} // namespace

const AboutLayout& about_layout(IDWriteFactory* wf, float window_w, float window_h) {
    static AboutLayout cached;
    static const IDWriteFactory* cached_wf = nullptr;
    static float cached_w = -1.0f;
    static float cached_h = -1.0f;
    if (wf == cached_wf && window_w == cached_w && window_h == cached_h) {
        return cached;
    }
    cached = AboutLayout{};
    cached_wf = wf;
    cached_w = window_w;
    cached_h = window_h;
    const float w = std::min(560.0f, std::max(320.0f, window_w - 48.0f));
    const float text_w = w - 2.0f * about_pad;
    // Wrapped (top-aligned) formats: a single-line format centres its text vertically in the
    // layout box, which is 100000 px tall here.
    IDWriteTextFormat* heading_fmt = make_ui_format(
        wf, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    IDWriteTextFormat* body_fmt =
        make_ui_format(wf, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    float y = 0.0f;
    for (const AboutText& t : about_texts) {
        AboutLayout::Block block;
        block.heading = t.heading;
        y += t.heading ? 10.0f : 0.0f; // a gap above every heading
        block.layout = wrapped_layout(wf, t.heading ? heading_fmt : body_fmt, t.text, text_w);
        block.y = y;
        DWRITE_TEXT_METRICS tm{};
        const float h =
            (block.layout && SUCCEEDED(block.layout->GetMetrics(&tm))) ? tm.height : 17.0f;
        y += h + (t.heading ? 2.0f : 4.0f);
        cached.blocks.push_back(std::move(block));
    }
    const float content_h = y;
    const float full_h = about_title_h + content_h + about_pad;
    const float h = std::min(full_h, window_h - titlebar_height - 24.0f);
    const float left = (window_w - w) * 0.5f;
    const float top = std::max(titlebar_height + 12.0f, (window_h - h) * 0.5f);
    cached.card = D2D1::RectF(left, top, left + w, top + h);
    cached.viewport = D2D1::RectF(left, top + about_title_h, left + w, top + h - about_pad * 0.5f);
    cached.max_scroll = std::max(0.0f, content_h - (cached.viewport.bottom - cached.viewport.top));
    return cached;
}

} // namespace pmnfo
