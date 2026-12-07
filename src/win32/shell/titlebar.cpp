#include "pmnfo/shell/titlebar.h"

#include "pmnfo/shell/com_ptr.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <string>

namespace pmnfo {
namespace {

constexpr float accent_left = 12.0f;
constexpr float accent_top = 13.0f;
constexpr float accent_size = 12.0f;
constexpr float accent_radius = 3.0f;
constexpr float title_left = 32.0f;
constexpr float title_font_size = 13.0f;

ComPtr<IDWriteTextFormat> create_title_format(IDWriteFactory* factory) {
    ComPtr<IDWriteTextFormat> format;
    const HRESULT hr = factory->CreateTextFormat(L"Segoe UI",
                                                 nullptr,
                                                 DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                 DWRITE_FONT_STYLE_NORMAL,
                                                 DWRITE_FONT_STRETCH_NORMAL,
                                                 title_font_size,
                                                 L"en-us",
                                                 format.put());
    if (FAILED(hr) || !format) {
        return nullptr;
    }
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return format;
}

ComPtr<ID2D1SolidColorBrush>
create_brush(ID2D1RenderTarget* target, std::uint32_t rgb, float alpha) {
    ComPtr<ID2D1SolidColorBrush> brush;
    const HRESULT hr = target->CreateSolidColorBrush(to_d2d_color(rgb, alpha), brush.put());
    if (FAILED(hr)) {
        return nullptr;
    }
    return brush;
}

void draw_centered_line(ID2D1RenderTarget* target,
                        ID2D1SolidColorBrush* brush,
                        const D2D1_RECT_F& rect,
                        float dx1,
                        float dy1,
                        float dx2,
                        float dy2,
                        float stroke) {
    const float cx = (rect.left + rect.right) / 2.0f;
    const float cy = (rect.top + rect.bottom) / 2.0f;
    target->DrawLine(
        D2D1::Point2F(cx + dx1, cy + dy1), D2D1::Point2F(cx + dx2, cy + dy2), brush, stroke);
}

void draw_close_icon(ID2D1RenderTarget* target,
                     ID2D1SolidColorBrush* brush,
                     const D2D1_RECT_F& rect) {
    const float stroke = 1.0f;
    draw_centered_line(target, brush, rect, -5.0f, -5.0f, 5.0f, 5.0f, stroke);
    draw_centered_line(target, brush, rect, 5.0f, -5.0f, -5.0f, 5.0f, stroke);
}

void draw_maximize_icon(ID2D1RenderTarget* target,
                        ID2D1SolidColorBrush* brush,
                        const D2D1_RECT_F& rect,
                        bool is_maximized) {
    const float stroke = 1.0f;
    const float cx = (rect.left + rect.right) / 2.0f;
    const float cy = (rect.top + rect.bottom) / 2.0f;

    if (!is_maximized) {
        target->DrawRectangle(
            D2D1::RectF(cx - 5.0f, cy - 5.0f, cx + 5.0f, cy + 5.0f), brush, stroke);
        return;
    }

    target->DrawRectangle(D2D1::RectF(cx - 2.0f, cy - 5.0f, cx + 4.0f, cy + 1.0f), brush, stroke);
    target->DrawRectangle(D2D1::RectF(cx - 4.0f, cy - 3.0f, cx + 2.0f, cy + 5.0f), brush, stroke);
}

void draw_minimize_icon(ID2D1RenderTarget* target,
                        ID2D1SolidColorBrush* brush,
                        const D2D1_RECT_F& rect) {
    draw_centered_line(target, brush, rect, -4.0f, 0.0f, 4.0f, 0.0f, 1.0f);
}

void draw_sun_icon(ID2D1RenderTarget* target,
                   ID2D1SolidColorBrush* brush,
                   const D2D1_RECT_F& rect) {
    const float cx = (rect.left + rect.right) / 2.0f;
    const float cy = (rect.top + rect.bottom) / 2.0f;
    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.2f, 3.2f), brush);
    for (int i = 0; i < 8; ++i) {
        const float angle = static_cast<float>(i) * 3.14159265f / 4.0f;
        const float inner = 4.8f;
        const float outer = 6.5f;
        target->DrawLine(D2D1::Point2F(cx + std::cos(angle) * inner, cy + std::sin(angle) * inner),
                         D2D1::Point2F(cx + std::cos(angle) * outer, cy + std::sin(angle) * outer),
                         brush,
                         1.0f);
    }
}

ComPtr<ID2D1PathGeometry>
create_moon_geometry(ID2D1Factory* factory, float cx, float cy, float radius) {
    ComPtr<ID2D1PathGeometry> geometry;
    if (FAILED(factory->CreatePathGeometry(geometry.put()))) {
        return nullptr;
    }

    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geometry->Open(sink.put()))) {
        return nullptr;
    }

    const float offset = radius * 0.5f;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    sink->BeginFigure(D2D1::Point2F(cx, cy - radius), D2D1_FIGURE_BEGIN_FILLED);

    D2D1_ARC_SEGMENT outer_arc;
    outer_arc.point = D2D1::Point2F(cx, cy + radius);
    outer_arc.size = D2D1::SizeF(radius, radius);
    outer_arc.rotationAngle = 0.0f;
    outer_arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
    outer_arc.arcSize = D2D1_ARC_SIZE_SMALL;
    sink->AddArc(outer_arc);

    D2D1_ARC_SEGMENT inner_arc;
    inner_arc.point = D2D1::Point2F(cx - offset, cy - radius * 0.55f);
    inner_arc.size = D2D1::SizeF(radius * 0.75f, radius * 0.75f);
    inner_arc.rotationAngle = 0.0f;
    inner_arc.sweepDirection = D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
    inner_arc.arcSize = D2D1_ARC_SIZE_SMALL;
    sink->AddArc(inner_arc);

    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    return geometry;
}

void draw_moon_icon(ID2D1RenderTarget* target,
                    ID2D1Factory* factory,
                    ID2D1SolidColorBrush* brush,
                    const D2D1_RECT_F& rect) {
    const float cx = (rect.left + rect.right) / 2.0f;
    const float cy = (rect.top + rect.bottom) / 2.0f;
    const ComPtr<ID2D1PathGeometry> moon = create_moon_geometry(factory, cx, cy, 6.0f);
    if (moon) {
        target->FillGeometry(moon.get(), brush);
    }
}

void draw_theme_icon(ID2D1RenderTarget* target,
                     ID2D1Factory* factory,
                     ID2D1SolidColorBrush* brush,
                     const D2D1_RECT_F& rect,
                     bool is_dark) {
    if (is_dark) {
        draw_sun_icon(target, brush, rect);
    } else {
        draw_moon_icon(target, factory, brush, rect);
    }
}

void draw_button_icon(ID2D1RenderTarget* target,
                      ID2D1Factory* factory,
                      ID2D1SolidColorBrush* brush,
                      const TitlebarButton& button,
                      bool is_maximized,
                      bool is_dark) {
    switch (button.id) {
    case TitlebarButtonId::close:
        draw_close_icon(target, brush, button.rect);
        break;
    case TitlebarButtonId::maximize:
        draw_maximize_icon(target, brush, button.rect, is_maximized);
        break;
    case TitlebarButtonId::minimize:
        draw_minimize_icon(target, brush, button.rect);
        break;
    case TitlebarButtonId::theme:
        draw_theme_icon(target, factory, brush, button.rect, is_dark);
        break;
    }
}

} // namespace

TitlebarMetrics calculate_titlebar_metrics(float window_width) noexcept {
    TitlebarMetrics metrics{};
    float right = window_width - button_margin_right;

    auto add_button = [&](TitlebarButtonId id) {
        const float left = right - button_size;
        const float top = (titlebar_height - button_size) / 2.0f;
        metrics.buttons[static_cast<int>(id) - 1] = {id, {left, top, right, top + button_size}};
        right = left - button_spacing;
    };

    add_button(TitlebarButtonId::close);
    add_button(TitlebarButtonId::maximize);
    add_button(TitlebarButtonId::minimize);
    add_button(TitlebarButtonId::theme);
    return metrics;
}

int hit_test_titlebar_button(const TitlebarMetrics& metrics, float x, float y) noexcept {
    const auto it = std::find_if(std::begin(metrics.buttons),
                                 std::end(metrics.buttons),
                                 [x, y](const TitlebarButton& button) {
                                     return x >= button.rect.left && x < button.rect.right &&
                                            y >= button.rect.top && y < button.rect.bottom;
                                 });
    return (it != std::end(metrics.buttons)) ? static_cast<int>(it->id) : -1;
}

void draw_titlebar(ID2D1RenderTarget* target,
                   ID2D1Factory* factory,
                   IDWriteFactory* write_factory,
                   const ThemeColors& colors,
                   const wchar_t* title,
                   bool is_maximized,
                   bool is_dark,
                   int hovered_button,
                   int pressed_button) {
    const float width = target->GetSize().width;
    const ComPtr<ID2D1SolidColorBrush> brush = create_brush(target, colors.titleBg, 1.0f);
    if (!brush) {
        return;
    }
    target->FillRectangle(D2D1::RectF(0.0f, 0.0f, width, titlebar_height), brush.get());

    const ComPtr<ID2D1SolidColorBrush> divider = create_brush(target, colors.divider, 1.0f);
    if (divider) {
        target->DrawLine(D2D1::Point2F(0.0f, titlebar_height),
                         D2D1::Point2F(width, titlebar_height),
                         divider.get(),
                         1.0f);
    }

    const ComPtr<ID2D1SolidColorBrush> accent = create_brush(target, colors.accent, 1.0f);
    if (accent) {
        const D2D1_ROUNDED_RECT badge = D2D1::RoundedRect(
            D2D1::RectF(
                accent_left, accent_top, accent_left + accent_size, accent_top + accent_size),
            accent_radius,
            accent_radius);
        target->FillRoundedRectangle(badge, accent.get());
    }

    const ComPtr<IDWriteTextFormat> format = create_title_format(write_factory);
    if (format) {
        const ComPtr<ID2D1SolidColorBrush> text_brush =
            create_brush(target, colors.titleText, 1.0f);
        if (text_brush) {
            const D2D1_RECT_F title_rect =
                D2D1::RectF(title_left, 0.0f, width - button_zone_width, titlebar_height);
            target->DrawText(title,
                             static_cast<UINT32>(std::wcslen(title)),
                             format.get(),
                             &title_rect,
                             text_brush.get(),
                             D2D1_DRAW_TEXT_OPTIONS_NONE,
                             DWRITE_MEASURING_MODE_NATURAL);
        }
    }

    const TitlebarMetrics metrics = calculate_titlebar_metrics(width);
    for (const auto& button : metrics.buttons) {
        const bool hovered = hovered_button == static_cast<int>(button.id);
        const bool pressed = pressed_button == static_cast<int>(button.id);
        if (hovered || pressed) {
            const std::uint32_t circle_color = (button.id == TitlebarButtonId::close)
                                                   ? colors.closeHoverCircle
                                                   : colors.btnHoverCircle;
            const ComPtr<ID2D1SolidColorBrush> hover = create_brush(
                target,
                circle_color,
                (button.id == TitlebarButtonId::close) ? 1.0f : (is_dark ? 0.14f : 0.08f));
            if (hover) {
                const float cx = (button.rect.left + button.rect.right) / 2.0f;
                const float cy = (button.rect.top + button.rect.bottom) / 2.0f;
                target->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(cx, cy), button_size / 2.0f, button_size / 2.0f),
                    hover.get());
            }
        }

        const ComPtr<ID2D1SolidColorBrush> icon =
            create_brush(target, (hovered || pressed) ? colors.btnIconHover : colors.btnIcon, 1.0f);
        if (icon) {
            draw_button_icon(target, factory, icon.get(), button, is_maximized, is_dark);
        }
    }
}

} // namespace pmnfo
