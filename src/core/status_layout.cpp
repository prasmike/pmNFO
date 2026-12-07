#include "pmnfo/status_layout.h"

#include <algorithm>

namespace pmnfo {

namespace {

constexpr float last_button_offset =
    static_cast<float>(status_audio_btn_count - 1) * status_audio_btn_spacing;
// From the first button centre to the selector's arrow centres and to "Vol:".
constexpr float prev_offset = last_button_offset + 2.0f * status_button_radius + status_unit_gap;
constexpr float next_offset = prev_offset + subtune_arrow_span;
constexpr float vol_offset = next_offset + status_button_radius + status_unit_gap;
// Smallest first-button centre that still leaves the minimum title room on the left.
constexpr float min_audio_start = 14.0f + status_min_title_width + 16.0f;
constexpr float full_slider_part = status_vol_slider_width + 6.0f;
constexpr float min_visible_slider = 12.0f; // narrower sliders are not drawn

// Block width from the first button centre to the percentage's right edge.
float block_span(float slider_part) noexcept {
    return vol_offset + status_vol_label_width + 6.0f + slider_part + status_percent_width;
}

} // namespace

StatusLayout layout_status_bar(float window_w) noexcept {
    const float right_end = window_w - status_pin_reserve;
    StatusLayout l;
    // Slider part that still leaves the title its minimum room with the block at the pin.
    const float room = right_end - (min_audio_start + block_span(0.0f));
    const float slider_part = std::clamp(room, 0.0f, full_slider_part);
    // The transport and the selector together are centred on the window.
    const float centred = window_w * 0.5f - next_offset * 0.5f;
    const float at_pin = right_end - block_span(slider_part);
    l.audio_start_x = std::max(24.0f, std::min(centred, at_pin));
    l.title_right = l.audio_start_x - 16.0f;
    l.subtune_prev_x = l.audio_start_x + prev_offset;
    l.subtune_next_x = l.audio_start_x + next_offset;
    l.vol_label_left = l.audio_start_x + vol_offset;
    l.vol_label_right = l.vol_label_left + status_vol_label_width;
    l.slider_left = l.vol_label_right + 6.0f;
    l.slider_right = l.slider_left + std::max(0.0f, slider_part - 6.0f);
    l.show_slider = l.slider_right - l.slider_left >= min_visible_slider;
    l.percent_left = l.slider_left + slider_part;
    const float group_right = l.percent_left + status_percent_width;
    l.right_info_left = group_right + 4.0f;
    l.right_info_right = right_end;
    l.show_right_info = l.right_info_right - l.right_info_left > 8.0f;
    return l;
}

} // namespace pmnfo
