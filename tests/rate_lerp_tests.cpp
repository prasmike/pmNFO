#include "pmnfo/rate_lerp.h"
#include "test_support.h"

#include <cmath>

namespace {

// Steps a value from 0 towards 1 for `seconds` at `hz` frames per second.
float reveal_after(float seconds, float hz) {
    const float dt = 1.0f / hz;
    float v = 0.0f;
    for (int i = 0; i < static_cast<int>(std::lround(seconds * hz)); ++i) {
        v += (1.0f - v) * pmnfo::rate_lerp(0.25f, dt);
    }
    return v;
}

} // namespace

void run_rate_lerp_tests() {
    // At 60 Hz the factor is the per-frame factor itself.
    TEST_ASSERT(std::fabs(pmnfo::rate_lerp(0.25f, 1.0f / 60.0f) - 0.25f) < 1e-5f);
    TEST_ASSERT(pmnfo::rate_lerp(0.25f, 0.0f) == 0.0f);
    TEST_ASSERT(pmnfo::rate_lerp(0.25f, -1.0f) == 0.0f);
    // The same animation time gives the same progress at 60, 144 and 240 Hz.
    const float at60 = reveal_after(0.25f, 60.0f);
    TEST_ASSERT(std::fabs(at60 - reveal_after(0.25f, 144.0f)) < 0.01f);
    TEST_ASSERT(std::fabs(at60 - reveal_after(0.25f, 240.0f)) < 0.01f);
    TEST_ASSERT(at60 > 0.9f && at60 < 1.0f);
}
