#include "pmnfo/rate_lerp.h"

#include <algorithm>
#include <cmath>

namespace pmnfo {

float rate_lerp(float k, float dt) noexcept {
    if (dt <= 0.0f) {
        return 0.0f;
    }
    const float kk = std::clamp(k, 0.0f, 1.0f);
    return 1.0f - std::pow(1.0f - kk, dt * 60.0f);
}

} // namespace pmnfo
