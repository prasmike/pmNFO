#include "pmnfo/marquee.h"

#include <cmath>

namespace pmnfo {

float marquee_offset(float overflow_px,
                     float elapsed_sec,
                     float speed_px_per_sec,
                     float pause_sec) noexcept {
    if (!(overflow_px > 0.0f) || !(speed_px_per_sec > 0.0f) || !(elapsed_sec >= 0.0f)) {
        return 0.0f;
    }
    const float pause = pause_sec > 0.0f ? pause_sec : 0.0f;
    const float travel = overflow_px / speed_px_per_sec;
    const float period = 2.0f * (pause + travel);
    float t = std::fmod(elapsed_sec, period);
    if (t < pause) {
        return 0.0f;
    }
    t -= pause;
    if (t < travel) {
        return t * speed_px_per_sec;
    }
    t -= travel;
    if (t < pause) {
        return overflow_px;
    }
    t -= pause;
    return overflow_px - t * speed_px_per_sec;
}

} // namespace pmnfo
