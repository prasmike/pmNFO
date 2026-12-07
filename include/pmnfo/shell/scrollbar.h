#pragma once

#include "pmnfo/shell/theme.h"

#include <d2d1.h>

namespace pmnfo {

constexpr float scrollbar_hover_zone_width = 18.0f;
constexpr float scrollbar_right_margin = 4.0f;
constexpr float scrollbar_min_thumb_height = 28.0f;

struct ScrollbarState {
    float thumb_y = 0.0f;
    float thumb_height = 0.0f;
    float current_width = 4.0f;
    float current_alpha = 0.28f;
    float track_alpha = 0.0f;
    bool dragging = false;
    bool hovered = false;
    int drag_start_y = 0;
    float drag_start_scroll = 0.0f;
};

struct HScrollbarState {
    float thumb_x = 0.0f;
    float thumb_width = 0.0f;
    float current_height = 4.0f;
    float current_alpha = 0.28f;
    float track_alpha = 0.0f;
    bool dragging = false;
    bool hovered = false;
    int drag_start_x = 0;
    float drag_start_scroll = 0.0f;
};

// Advances the hover / drag animation by `dt` seconds (same speed at any refresh rate).
bool update_scrollbar_animation(ScrollbarState& state, float dt) noexcept;
void update_scrollbar_geometry(ScrollbarState& state,
                               float content_height,
                               float viewport_height,
                               float scroll_offset,
                               float track_top,
                               float track_height) noexcept;
float map_scrollbar_drag(const ScrollbarState& state,
                         int mouse_y,
                         float content_height,
                         float viewport_height,
                         float track_height) noexcept;
void draw_scrollbar(ID2D1RenderTarget* target,
                    std::uint32_t content_bg_rgb,
                    const ScrollbarState& state,
                    float window_width,
                    float track_top,
                    float track_height);

bool update_hscrollbar_animation(HScrollbarState& state, float dt) noexcept;
void update_hscrollbar_geometry(HScrollbarState& state,
                                float content_width,
                                float viewport_width,
                                float scroll_x,
                                float track_left,
                                float track_width) noexcept;
float map_hscrollbar_drag(const HScrollbarState& state,
                          int mouse_x,
                          float content_width,
                          float viewport_width,
                          float track_width) noexcept;
void draw_hscrollbar(ID2D1RenderTarget* target,
                     std::uint32_t content_bg_rgb,
                     const HScrollbarState& state,
                     float bottom_y,
                     float track_left,
                     float track_width);

} // namespace pmnfo
