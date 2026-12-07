#include "pmnfo/water_sim.h"
#include "test_support.h"

#include <algorithm>
#include <cmath>

namespace {

float energy(const pmnfo::WaterSim& w) {
    float e = 0.0f;
    for (int r = 0; r < w.rows(); ++r) {
        for (int c = 0; c < w.cols(); ++c) {
            e += w.height_at(c, r) * w.height_at(c, r);
        }
    }
    return e;
}

// Outer edge of the upper wake arm in column `c`: the first row from the top (rows [0, r1))
// rising above a quarter of the column's highest crest.
int outer_edge(const pmnfo::WaterSim& w, int c, int r1) {
    float top = 0.0f;
    for (int r = 0; r < r1; ++r) {
        top = std::max(top, w.height_at(c, r));
    }
    for (int r = 0; r < r1; ++r) {
        if (w.height_at(c, r) > 0.25f * top) {
            return r;
        }
    }
    return r1;
}

float region_energy(const pmnfo::WaterSim& w, float x0, float x1, float y0, float y1) {
    float e = 0.0f;
    for (int r = 0; r < w.rows(); ++r) {
        for (int c = 0; c < w.cols(); ++c) {
            const float cx = static_cast<float>(c) * 8.0f + 4.0f;
            const float cy = static_cast<float>(r) * 8.0f + 4.0f;
            if (cx >= x0 && cx < x1 && cy >= y0 && cy < y1) {
                e += w.height_at(c, r) * w.height_at(c, r);
            }
        }
    }
    return e;
}

// A pointer moving faster than the waves leaves a boat-like V wake: almost nothing ahead of it,
// and two arms behind it that open wider with distance.
void test_boat_wake() {
    pmnfo::WaterSim w;
    w.resize(800.0f, 400.0f);
    float x = 100.0f;
    for (int i = 0; i < 60; ++i) {
        w.push(x, 200.0f, x + 6.0f, 200.0f); // 720 px/s along +x
        x += 6.0f;
        w.update(1.0f / 120.0f);
    }
    const float ahead = region_energy(w, x + 20.0f, x + 100.0f, 160.0f, 240.0f);
    const float behind = region_energy(w, x - 160.0f, x - 20.0f, 120.0f, 280.0f);
    TEST_ASSERT(behind > 0.0f && ahead < 0.25f * behind);
    // The upper arm's outer edge moves away from the path (row 24.5) as the distance grows.
    const int near_arm = outer_edge(w, static_cast<int>((x - 40.0f) / 8.0f), 24);
    const int far_arm = outer_edge(w, static_cast<int>((x - 120.0f) / 8.0f), 24);
    TEST_ASSERT(near_arm < 24 && far_arm < near_arm);
    // A narrow hull, not a ball: the water just ahead of the pointer rises far less than the
    // wake arms, and the path behind it sinks (water pushed aside).
    float arm = 0.0f;
    for (int r = 0; r < w.rows(); ++r) {
        for (int c = static_cast<int>((x - 140.0f) / 8.0f);
             c < static_cast<int>((x - 20.0f) / 8.0f);
             ++c) {
            arm = std::max(arm, w.height_at(c, r));
        }
    }
    for (float ahead_px = 4.0f; ahead_px <= 20.0f; ahead_px += 4.0f) {
        TEST_ASSERT(w.height_at(static_cast<int>((x + ahead_px) / 8.0f), 24) < 0.3f * arm);
    }
    TEST_ASSERT(w.height_at(static_cast<int>((x - 24.0f) / 8.0f), 24) < 0.0f);
    // Long waves: across the arm 120 px behind the tip, the outer crest and the next trough
    // towards the path are at least 32 px apart (half a wavelength of 64 px or more).
    const int c120 = static_cast<int>((x - 120.0f) / 8.0f);
    int crest = far_arm;
    while (crest + 1 < 25 && w.height_at(c120, crest + 1) > w.height_at(c120, crest)) {
        ++crest;
    }
    int trough = crest;
    while (trough + 1 < 25 && w.height_at(c120, trough + 1) < w.height_at(c120, trough)) {
        ++trough;
    }
    TEST_ASSERT((trough - crest) * 8 >= 32);
}

} // namespace

void run_water_sim_tests() {
    test_boat_wake();
    pmnfo::WaterSim w;
    w.resize(400.0f, 200.0f); // 50 x 25 cells of 8 px
    TEST_ASSERT_EQ(w.cols(), 50);
    TEST_ASSERT(!w.active());
    // A click without movement does not splash.
    w.push(200.0f, 100.0f, 200.0f, 100.0f);
    TEST_ASSERT(!w.active());
    w.push(200.0f, 96.0f, 200.0f, 104.0f); // vertical stroke on the x = 200 cell boundary
    TEST_ASSERT(w.active());
    TEST_ASSERT(w.height_at(25, 13) > 0.0f); // bow wave ahead of the downward stroke
    TEST_ASSERT(w.height_at(25, 11) < 0.0f); // trough behind it
    // A symmetric push stays symmetric while the waves spread.
    w.update(0.25f);
    TEST_ASSERT(std::fabs(w.height_at(20, 12) - w.height_at(29, 12)) < 1e-4f);
    TEST_ASSERT(std::fabs(w.height_at(20, 12)) > 1e-6f); // the ring has travelled 5 cells
    // Energy fades out and the surface settles to inactive and exactly flat.
    const float e0 = energy(w);
    for (int i = 0; i < 40; ++i) {
        w.update(0.05f);
    }
    TEST_ASSERT(energy(w) < e0);
    for (int i = 0; i < 400 && w.active(); ++i) {
        w.update(0.05f);
    }
    TEST_ASSERT(!w.active());
    TEST_ASSERT(energy(w) == 0.0f);
    float dx = 1.0f;
    float dy = 1.0f;
    w.sample(200.0f, 100.0f, dx, dy);
    TEST_ASSERT(dx == 0.0f && dy == 0.0f); // every glyph is back home
    // Waves reflect at the edges instead of leaking: a push near the left edge raises the
    // surface next to the wall after a while.
    w.push(6.0f, 90.0f, 6.0f, 110.0f);
    bool reached_wall = false;
    for (int i = 0; i < 20; ++i) {
        w.update(1.0f / 120.0f);
        reached_wall = reached_wall || std::fabs(w.height_at(0, 12)) > 1e-5f;
    }
    TEST_ASSERT(reached_wall);
    // Even a long, repeated stroke displaces glyphs by at most 5 whole pixels.
    for (int k = 0; k < 30; ++k) {
        w.push(20.0f, 60.0f + static_cast<float>(k), 380.0f, 140.0f - static_cast<float>(k));
    }
    w.update(0.05f);
    for (int r = 0; r < 200; r += 3) {
        for (int c = 0; c < 400; c += 3) {
            w.sample(static_cast<float>(c), static_cast<float>(r), dx, dy);
            TEST_ASSERT(std::fabs(dx) <= 5.0f && std::fabs(dy) <= 5.0f);
            TEST_ASSERT(dx == std::round(dx) && dy == std::round(dy));
        }
    }
    // A stroke clearly moves glyphs near it.
    pmnfo::WaterSim strong;
    strong.resize(400.0f, 200.0f);
    strong.push(100.0f, 100.0f, 300.0f, 100.0f);
    strong.update(0.1f);
    float max_shift = 0.0f;
    for (int r = 70; r < 130; r += 2) {
        for (int c = 80; c < 320; c += 4) {
            strong.sample(static_cast<float>(c), static_cast<float>(r), dx, dy);
            max_shift = std::max(max_shift, std::fabs(dy));
        }
    }
    TEST_ASSERT(max_shift >= 2.0f);
    // Faint residual waves (a tiny stroke far away in time) do not move glyphs at all.
    pmnfo::WaterSim faint;
    faint.resize(400.0f, 200.0f);
    faint.push(200.0f, 100.0f, 201.0f, 100.0f);
    faint.update(0.3f);
    bool any = false;
    for (int r = 0; r < 200; r += 4) {
        for (int c = 0; c < 400; c += 4) {
            faint.sample(static_cast<float>(c), static_cast<float>(r), dx, dy);
            any = any || dx != 0.0f || dy != 0.0f;
        }
    }
    TEST_ASSERT(!any);
    // Nothing happens before the first resize.
    pmnfo::WaterSim empty;
    empty.push(1.0f, 1.0f, 5.0f, 5.0f);
    TEST_ASSERT(!empty.active());
}
