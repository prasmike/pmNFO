#pragma once

namespace pmnfo {

// Frame-rate independent smoothing factor: an animation that moves the fraction `k` of the
// remaining distance per 60 Hz frame moves 1 - (1 - k)^(dt * 60) of it in `dt` seconds, so it
// takes the same time at any display refresh rate (dt <= 0 gives 0).
float rate_lerp(float k, float dt) noexcept;

} // namespace pmnfo
