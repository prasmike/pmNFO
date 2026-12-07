#pragma once

namespace pmnfo {

// Status bar geometry shared by drawing and hit-testing.
constexpr float status_vol_slider_width = 64.0f;
constexpr int status_audio_btn_count = 7; // + | Prev | Play | Pause | Stop | Next | Shuffle
constexpr float status_audio_btn_spacing = 22.0f;
// Subtune selector "<  3 / 12  >" between the transport buttons and the volume group.
constexpr float subtune_arrow_span = 78.0f;     // prev arrow center to next arrow center
constexpr float status_button_radius = 9.0f;    // transport buttons and selector arrows
constexpr float status_unit_gap = 22.0f;        // empty gap between transport, selector and volume
constexpr float status_vol_label_width = 26.0f; // "Vol:"
constexpr float status_pin_reserve = 34.0f;     // thumbtack button at the right edge
constexpr float status_percent_width = 42.0f;   // "100%"
constexpr float status_min_title_width = 120.0f;

// Horizontal layout of the status bar. Three units form one block with equal empty gaps between
// them: the transport buttons, the subtune selector (its slot is reserved even when no selector
// is shown) and the volume group. The block is centred and moves left as a whole when it reaches
// the pin button. The right-hand info (palette, zoom) stays right-aligned and is covered
// progressively by the block; on narrow windows the slider shrinks continuously so the title
// keeps its minimum room.
struct StatusLayout {
    float audio_start_x = 0.0f;  // centre of the first transport button
    float subtune_prev_x = 0.0f; // centre of the selector's "previous" arrow
    float subtune_next_x = 0.0f; // centre of the selector's "next" arrow
    float vol_label_left = 0.0f; // "Vol:" starts here
    float title_right = 0.0f;    // right edge of the track-info text area
    bool show_right_info = true;
    bool show_slider = true;
    float slider_left = 0.0f;
    float slider_right = 0.0f;
    float vol_label_right = 0.0f; // "Vol:" ends here
    float percent_left = 0.0f;
    float right_info_left = 0.0f;  // the info is visible (clipped) from here
    float right_info_right = 0.0f; // to here, right-aligned
};

StatusLayout layout_status_bar(float window_w) noexcept;

} // namespace pmnfo
