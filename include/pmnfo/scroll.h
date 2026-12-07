#pragma once

namespace pmnfo {

struct ScrollModel {
    float offset_px = 0.0f;
    float velocity_px_per_second = 0.0f;
};

ScrollModel add_scroll_impulse(ScrollModel state, float delta_px) noexcept;

} // namespace pmnfo
