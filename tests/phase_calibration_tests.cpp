#include "pmnfo/phase_calibration.h"
#include "test_support.h"

#include <cstdint>
#include <vector>

namespace {

using Image = std::vector<std::uint8_t>;

// A fake render identified by `id` (equal ids: identical renders).
Image img(int id) {
    return Image(4U, static_cast<std::uint8_t>(id));
}

// Renders at offsets 0..31 where offset k shows class `cls(k)`; class -1 means "one pixel
// right" (the shifted render, id 99).
template <typename F> std::vector<Image> renders(F cls) {
    std::vector<Image> out;
    for (int k = 0; k < pmnfo::calibration_offsets; ++k) {
        const int c = cls(k);
        out.push_back(img(c < 0 ? 99 : c));
    }
    return out;
}

} // namespace

void run_phase_calibration_tests() {
    const Image shifted = img(99);
    // Whole-pixel positions with nearest rounding: offsets below 1/2 render like 0, the rest like
    // one pixel right.
    const auto one =
        pmnfo::classify_phases(renders([](int k) { return k < 16 ? 0 : -1; }), shifted);
    TEST_ASSERT(one && one->classes == 1 && one->next_pixel[16] == 1U && one->next_pixel[15] == 0U);
    int phase = -1;
    int step = -1;
    pmnfo::phase_for_fraction(*one, 0.40f, phase, step);
    TEST_ASSERT(phase == 0 && step == 0);
    pmnfo::phase_for_fraction(*one, 0.60f, phase, step);
    TEST_ASSERT(phase == 0 && step == 1);
    // Just below the boundary at 1/2 stays on this pixel (the sample at 15/32 decides).
    pmnfo::phase_for_fraction(*one, 0.49f, phase, step);
    TEST_ASSERT(phase == 0 && step == 0);
    pmnfo::phase_for_fraction(*one, 0.50f, phase, step);
    TEST_ASSERT(phase == 0 && step == 1);
    TEST_ASSERT(pmnfo::class_offset(*one, 0) == 0.0f);

    // Eighth-pixel steps, nearest rounding: classes centred on k = 0, 4, 8 and so on (boundaries
    // at 2, 6, 10 and so on), the last half class wrapping to the next pixel.
    const auto eighth_near =
        pmnfo::classify_phases(renders([](int k) { return k >= 30 ? -1 : (k + 2) / 4; }), shifted);
    TEST_ASSERT(eighth_near && eighth_near->classes == 8);
    TEST_ASSERT(eighth_near->first_offset[1] == 2U && eighth_near->first_offset[7] == 26U);
    TEST_ASSERT(eighth_near->last_offset[1] == 5U && eighth_near->last_offset[7] == 29U);
    // Class 1 spans 2..5: rasterised at 3.5 / 32 px (its middle), class 0 at 0.
    TEST_ASSERT(pmnfo::class_offset(*eighth_near, 1) == 3.5f / 32.0f);
    TEST_ASSERT(pmnfo::class_offset(*eighth_near, 0) == 0.0f);
    pmnfo::phase_for_fraction(*eighth_near, 1.9f / 32.0f, phase, step); // below 2/32: class 0
    TEST_ASSERT(phase == 0 && step == 0);
    pmnfo::phase_for_fraction(*eighth_near, 0.25f, phase, step); // k = 8 -> class 2
    TEST_ASSERT(phase == 2 && step == 0);
    pmnfo::phase_for_fraction(*eighth_near, 0.97f, phase, step); // k = 31 -> next pixel
    TEST_ASSERT(phase == 0 && step == 1);

    // Eighth-pixel steps, floor rounding: classes start at 0, 4, 8 and so on, and nothing wraps.
    const auto eighth_floor = pmnfo::classify_phases(renders([](int k) { return k / 4; }), shifted);
    TEST_ASSERT(eighth_floor && eighth_floor->classes == 8 && eighth_floor->first_offset[3] == 12U);
    pmnfo::phase_for_fraction(*eighth_floor, 0.30f, phase, step); // k = 10 -> class 2
    TEST_ASSERT(phase == 2 && step == 0);

    // A class that comes back after another one is not a quantisation: no table.
    TEST_ASSERT(!pmnfo::classify_phases(renders([](int k) { return k < 8 ? 0 : (k < 16 ? 1 : 0); }),
                                        shifted));
    // A new class after the wrap: no table.
    TEST_ASSERT(!pmnfo::classify_phases(
        renders([](int k) { return k < 10 ? 0 : (k < 20 ? -1 : 2); }), shifted));
    // Offsets that never move the render, or bad input: no table.
    TEST_ASSERT(!pmnfo::classify_phases(renders([](int) { return -1; }), shifted));
    TEST_ASSERT(!pmnfo::classify_phases(std::vector<Image>(3U, img(0)), shifted));
}
