#include "pmnfo/status_layout.h"
#include "test_support.h"

#include <cmath>

namespace {

constexpr float radius = pmnfo::status_button_radius;

// Empty gap between the last transport button and the selector's first arrow.
float gap_transport_selector(const pmnfo::StatusLayout& l) {
    const float last = l.audio_start_x + static_cast<float>(pmnfo::status_audio_btn_count - 1) *
                                             pmnfo::status_audio_btn_spacing;
    return (l.subtune_prev_x - radius) - (last + radius);
}

// Empty gap between the selector's last arrow and the "Vol:" label.
float gap_selector_volume(const pmnfo::StatusLayout& l) {
    return l.vol_label_left - (l.subtune_next_x + radius);
}

// Distance from the first transport button to the "Vol:" label: the units move as one block.
float transport_to_vol(const pmnfo::StatusLayout& l) {
    return l.vol_label_left - l.audio_start_x;
}

} // namespace

void run_status_layout_tests() {
    // "+" (open playlist) precedes Previous; all transport buttons share one centre spacing.
    static_assert(pmnfo::status_audio_btn_count == 7,
                  "+ | Prev | Play | Pause | Stop | Next | Shuffle");
    // Wide window: the transport is centred and the volume follows it, far from the info.
    const pmnfo::StatusLayout wide = pmnfo::layout_status_bar(1600.0f);
    TEST_ASSERT(wide.show_slider && wide.show_right_info);
    TEST_ASSERT(std::fabs(gap_transport_selector(wide) - pmnfo::status_unit_gap) < 0.01f);
    TEST_ASSERT(std::fabs(gap_selector_volume(wide) - pmnfo::status_unit_gap) < 0.01f);
    // The transport and selector are centred on the window.
    TEST_ASSERT(std::fabs((wide.audio_start_x - radius + wide.subtune_next_x + radius) * 0.5f -
                          800.0f) < 0.5f);
    const float gap = transport_to_vol(wide);
    // Narrowing 1 px at a time: the transport and the volume move together and continuously,
    // and the right-hand info is covered progressively.
    pmnfo::StatusLayout prev = wide;
    bool covered_partly = false;
    for (int w = 1599; w >= 560; --w) {
        const pmnfo::StatusLayout l = pmnfo::layout_status_bar(static_cast<float>(w));
        TEST_ASSERT(std::fabs(transport_to_vol(l) - gap) < 0.01f);
        TEST_ASSERT(std::fabs(gap_transport_selector(l) - gap_selector_volume(l)) < 0.01f);
        TEST_ASSERT(std::fabs(l.audio_start_x - prev.audio_start_x) <= 2.0f);
        TEST_ASSERT(std::fabs(l.percent_left - prev.percent_left) <= 2.0f);
        const float visible = l.right_info_right - l.right_info_left;
        covered_partly = covered_partly || (visible > 20.0f && visible < 130.0f);
        prev = l;
    }
    TEST_ASSERT(covered_partly);
    // Narrow window: the block sits against the pin, the transport still leaves the title its
    // minimum room, and the volume percentage fits before the pin button.
    const pmnfo::StatusLayout min = pmnfo::layout_status_bar(560.0f);
    TEST_ASSERT(min.audio_start_x >= 14.0f + pmnfo::status_min_title_width + 16.0f - 0.5f);
    TEST_ASSERT(min.percent_left + pmnfo::status_percent_width <=
                560.0f - pmnfo::status_pin_reserve + 0.5f);
    // Very narrow: the slider has shrunk away, the transport is still on screen.
    const pmnfo::StatusLayout tiny = pmnfo::layout_status_bar(480.0f);
    TEST_ASSERT(!tiny.show_slider && tiny.audio_start_x >= 24.0f);
}
