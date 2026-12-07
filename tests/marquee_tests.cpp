#include "pmnfo/marquee.h"
#include "test_support.h"

#include <cmath>

namespace {

bool near(float a, float b) {
    return std::fabs(a - b) < 0.01f;
}

} // namespace

void run_marquee_tests() {
    // 300 px overflow at 30 px/s: pause 1.5 s, 10 s forward, pause 1.5 s, 10 s back (23 s).
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 0.0f), 0.0f));
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 1.4f), 0.0f));
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 6.5f), 150.0f));
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 11.5f), 300.0f));
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 12.9f), 300.0f)); // pause at the end
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 18.0f), 150.0f)); // on the way back
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 23.0f), 0.0f));   // back at the start
    TEST_ASSERT(near(pmnfo::marquee_offset(300.0f, 29.5f), 150.0f)); // second cycle
    // Never jumps: consecutive 10 ms samples differ by at most one step.
    float prev = 0.0f;
    for (int i = 0; i < 5000; ++i) {
        const float v = pmnfo::marquee_offset(300.0f, static_cast<float>(i) * 0.01f);
        TEST_ASSERT(v >= 0.0f && v <= 300.0f);
        TEST_ASSERT(std::fabs(v - prev) <= 0.31f);
        prev = v;
    }
    // Text that fits does not move.
    TEST_ASSERT(pmnfo::marquee_offset(0.0f, 7.0f) == 0.0f);
    TEST_ASSERT(pmnfo::marquee_offset(-5.0f, 7.0f) == 0.0f);
}
