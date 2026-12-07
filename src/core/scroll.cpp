#include "pmnfo/scroll.h"

namespace pmnfo {

ScrollModel add_scroll_impulse(ScrollModel state, float delta_px) noexcept {
    state.velocity_px_per_second += delta_px;
    return state;
}

} // namespace pmnfo
