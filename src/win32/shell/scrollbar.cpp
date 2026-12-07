#include "pmnfo/shell/scrollbar.h"

#include "pmnfo/rate_lerp.h"

#include "pmnfo/shell/com_ptr.h"

#include <algorithm>
#include <cmath>

namespace pmnfo {
namespace {

constexpr float min_thickness = 5.0f;
constexpr float max_thickness = 11.0f;
constexpr float idle_alpha = 0.42f;
constexpr float hover_alpha = 0.72f;
constexpr float drag_alpha = 0.88f;
constexpr float hover_track_alpha = 0.14f;
constexpr float lerp_factor = 0.25f; // per 60 Hz frame (rate_lerp)
constexpr float epsilon = 0.005f;

std::uint32_t contrasting_bar_rgb(std::uint32_t content_bg_rgb) noexcept {
    const int r = static_cast<int>((content_bg_rgb >> 16) & 0xFF);
    const int g = static_cast<int>((content_bg_rgb >> 8) & 0xFF);
    const int b = static_cast<int>(content_bg_rgb & 0xFF);
    const int luma = r * 299 + g * 587 + b * 114;
    return (luma < 128000) ? 0xE6EBF2 : 0x20222A;
}

} // namespace

bool update_scrollbar_animation(ScrollbarState& state, float dt) noexcept {
    const float k = rate_lerp(lerp_factor, dt);
    const bool active = state.hovered || state.dragging;
    const float target_width = active ? max_thickness : min_thickness;
    const float target_alpha =
        state.dragging ? drag_alpha : (state.hovered ? hover_alpha : idle_alpha);
    const float target_track = active ? hover_track_alpha : 0.0f;

    state.current_width += (target_width - state.current_width) * k;
    state.current_alpha += (target_alpha - state.current_alpha) * k;
    state.track_alpha += (target_track - state.track_alpha) * k;

    const bool changed = std::fabs(target_width - state.current_width) > epsilon ||
                         std::fabs(target_alpha - state.current_alpha) > epsilon ||
                         std::fabs(target_track - state.track_alpha) > epsilon;
    if (!changed) {
        state.current_width = target_width;
        state.current_alpha = target_alpha;
        state.track_alpha = target_track;
    }
    return changed;
}

void update_scrollbar_geometry(ScrollbarState& state,
                               float content_height,
                               float viewport_height,
                               float scroll_offset,
                               float track_top,
                               float track_height) noexcept {
    if (content_height <= viewport_height || viewport_height <= 0.0f || track_height <= 0.0f) {
        state.thumb_height = 0.0f;
        state.thumb_y = track_top;
        return;
    }

    const float ratio = viewport_height / content_height;
    state.thumb_height = std::clamp(track_height * ratio, scrollbar_min_thumb_height, track_height);

    const float max_scroll = std::max(1.0f, content_height - viewport_height);
    const float scroll_ratio = std::clamp(scroll_offset / max_scroll, 0.0f, 1.0f);
    const float usable_track = std::max(0.0f, track_height - state.thumb_height);
    state.thumb_y = track_top + usable_track * scroll_ratio;
}

float map_scrollbar_drag(const ScrollbarState& state,
                         int mouse_y,
                         float content_height,
                         float viewport_height,
                         float track_height) noexcept {
    const float max_scroll = std::max(0.0f, content_height - viewport_height);
    const float usable_track = std::max(1.0f, track_height - state.thumb_height);
    const float delta_y = static_cast<float>(mouse_y - state.drag_start_y);
    const float scroll_delta = (delta_y / usable_track) * max_scroll;
    return std::clamp(state.drag_start_scroll + scroll_delta, 0.0f, max_scroll);
}

void draw_scrollbar(ID2D1RenderTarget* target,
                    std::uint32_t content_bg_rgb,
                    const ScrollbarState& state,
                    float window_width,
                    float track_top,
                    float track_height) {
    if (target == nullptr || state.thumb_height <= 0.0f || track_height <= 0.0f) {
        return;
    }

    const std::uint32_t bar_rgb = contrasting_bar_rgb(content_bg_rgb);
    const float right = window_width - scrollbar_right_margin;
    const float left = right - state.current_width;
    const float radius = state.current_width * 0.5f;

    if (state.track_alpha > epsilon) {
        ComPtr<ID2D1SolidColorBrush> track_brush;
        if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(bar_rgb, state.track_alpha),
                                                    track_brush.put())) &&
            track_brush) {
            const D2D1_ROUNDED_RECT track_rect = D2D1::RoundedRect(
                D2D1::RectF(left, track_top, right, track_top + track_height), radius, radius);
            target->FillRoundedRectangle(track_rect, track_brush.get());
        }
    }

    ComPtr<ID2D1SolidColorBrush> thumb_brush;
    if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(bar_rgb, state.current_alpha),
                                                thumb_brush.put())) &&
        thumb_brush) {
        const D2D1_ROUNDED_RECT thumb_rect = D2D1::RoundedRect(
            D2D1::RectF(left, state.thumb_y, right, state.thumb_y + state.thumb_height),
            radius,
            radius);
        target->FillRoundedRectangle(thumb_rect, thumb_brush.get());
    }
}

bool update_hscrollbar_animation(HScrollbarState& state, float dt) noexcept {
    const float k = rate_lerp(lerp_factor, dt);
    const bool active = state.hovered || state.dragging;
    const float target_h = active ? max_thickness : min_thickness;
    const float target_alpha =
        state.dragging ? drag_alpha : (state.hovered ? hover_alpha : idle_alpha);
    const float target_track = active ? hover_track_alpha : 0.0f;

    state.current_height += (target_h - state.current_height) * k;
    state.current_alpha += (target_alpha - state.current_alpha) * k;
    state.track_alpha += (target_track - state.track_alpha) * k;

    const bool changed = std::fabs(target_h - state.current_height) > epsilon ||
                         std::fabs(target_alpha - state.current_alpha) > epsilon ||
                         std::fabs(target_track - state.track_alpha) > epsilon;
    if (!changed) {
        state.current_height = target_h;
        state.current_alpha = target_alpha;
        state.track_alpha = target_track;
    }
    return changed;
}

void update_hscrollbar_geometry(HScrollbarState& state,
                                float content_width,
                                float viewport_width,
                                float scroll_x,
                                float track_left,
                                float track_width) noexcept {
    if (content_width <= viewport_width + 1.0f || viewport_width <= 0.0f || track_width <= 0.0f) {
        state.thumb_width = 0.0f;
        state.thumb_x = track_left;
        return;
    }

    const float ratio = viewport_width / content_width;
    state.thumb_width = std::clamp(track_width * ratio, scrollbar_min_thumb_height, track_width);

    const float max_scroll = std::max(1.0f, content_width - viewport_width);
    const float scroll_ratio = std::clamp(scroll_x / max_scroll, 0.0f, 1.0f);
    const float usable_track = std::max(0.0f, track_width - state.thumb_width);
    state.thumb_x = track_left + usable_track * scroll_ratio;
}

float map_hscrollbar_drag(const HScrollbarState& state,
                          int mouse_x,
                          float content_width,
                          float viewport_width,
                          float track_width) noexcept {
    const float max_scroll = std::max(0.0f, content_width - viewport_width);
    const float usable_track = std::max(1.0f, track_width - state.thumb_width);
    const float delta_x = static_cast<float>(mouse_x - state.drag_start_x);
    const float scroll_delta = (delta_x / usable_track) * max_scroll;
    return std::clamp(state.drag_start_scroll + scroll_delta, 0.0f, max_scroll);
}

void draw_hscrollbar(ID2D1RenderTarget* target,
                     std::uint32_t content_bg_rgb,
                     const HScrollbarState& state,
                     float bottom_y,
                     float track_left,
                     float track_width) {
    if (target == nullptr || state.thumb_width <= 0.0f || track_width <= 0.0f) {
        return;
    }

    const std::uint32_t bar_rgb = contrasting_bar_rgb(content_bg_rgb);
    const float bottom = bottom_y - scrollbar_right_margin;
    const float top = bottom - state.current_height;
    const float radius = state.current_height * 0.5f;

    if (state.track_alpha > epsilon) {
        ComPtr<ID2D1SolidColorBrush> track_brush;
        if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(bar_rgb, state.track_alpha),
                                                    track_brush.put())) &&
            track_brush) {
            const D2D1_ROUNDED_RECT track_rect = D2D1::RoundedRect(
                D2D1::RectF(track_left, top, track_left + track_width, bottom), radius, radius);
            target->FillRoundedRectangle(track_rect, track_brush.get());
        }
    }

    ComPtr<ID2D1SolidColorBrush> thumb_brush;
    if (SUCCEEDED(target->CreateSolidColorBrush(to_d2d_color(bar_rgb, state.current_alpha),
                                                thumb_brush.put())) &&
        thumb_brush) {
        const D2D1_ROUNDED_RECT thumb_rect = D2D1::RoundedRect(
            D2D1::RectF(state.thumb_x, top, state.thumb_x + state.thumb_width, bottom),
            radius,
            radius);
        target->FillRoundedRectangle(thumb_rect, thumb_brush.get());
    }
}

} // namespace pmnfo
