#pragma once

#include "pmnfo/shell/theme.h"

#include <d2d1.h>
#include <dwrite.h>

namespace pmnfo {

constexpr float titlebar_height = 38.0f;
constexpr float button_size = 24.0f;
constexpr float button_margin_right = 12.0f;
constexpr float button_spacing = 8.0f;
constexpr float button_zone_width =
    button_size * 4.0f + button_spacing * 3.0f + button_margin_right;
constexpr float caption_client_zone_width = 148.0f;

enum class TitlebarButtonId { minimize = 1, maximize = 2, close = 3, theme = 4 };

struct TitlebarButton {
    TitlebarButtonId id = TitlebarButtonId::close;
    D2D1_RECT_F rect = {};
};

struct TitlebarMetrics {
    TitlebarButton buttons[4];
};

TitlebarMetrics calculate_titlebar_metrics(float window_width) noexcept;

int hit_test_titlebar_button(const TitlebarMetrics& metrics, float x, float y) noexcept;

void draw_titlebar(ID2D1RenderTarget* target,
                   ID2D1Factory* factory,
                   IDWriteFactory* write_factory,
                   const ThemeColors& colors,
                   const wchar_t* title,
                   bool is_maximized,
                   bool is_dark,
                   int hovered_button,
                   int pressed_button);

} // namespace pmnfo
