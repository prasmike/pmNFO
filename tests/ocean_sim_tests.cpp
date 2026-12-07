#include "pmnfo/ocean_sim.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {

constexpr int rows = 40;
constexpr float step = 1.0f / pmnfo::OceanSim::step_hz;

float glyph_dy(const pmnfo::OceanSim& s, long line, long col) {
    const float x = static_cast<float>(col) * 8.0f + 4.0f;
    return pmnfo::ocean_glyph_offset(s, x, line, col).dy_rows;
}

// The front starts at the top and reaches the bottom line after about travel_s seconds.
void test_rolls_down() {
    pmnfo::OceanSim s;
    s.set_rows(rows);
    std::array<float, rows> first{};
    first.fill(-1.0f);
    for (int k = 1; k <= 720; ++k) {
        const float t = static_cast<float>(k) * step;
        s.advance_to(t);
        for (int i = 0; i < rows; ++i) {
            if (first[static_cast<std::size_t>(i)] < 0.0f && s.displacement(i) != 0.0f) {
                first[static_cast<std::size_t>(i)] = t;
            }
        }
    }
    TEST_ASSERT(first[0] >= 0.0f && first[0] < 0.25f);
    TEST_ASSERT(first[0] < first[10] && first[10] < first[20] && first[20] < first[39]);
    TEST_ASSERT(first[39] > 4.5f && first[39] < 5.2f);
}

// Lines run into the line below and bounce: after a contact the lower line is pushed down,
// and the upper line later swings back above its rest position.
void test_collisions_bounce() {
    pmnfo::OceanSim s;
    s.set_rows(rows);
    long seen = 0;
    int checked = 0;
    for (int k = 1; k <= 1080 && checked < 3; ++k) {
        s.advance_to(static_cast<float>(k) * step);
        if (s.contacts() == seen) {
            continue;
        }
        seen = s.contacts();
        for (int i = 0; i + 1 < rows && checked < 3; ++i) {
            if (s.displacement(i) - s.displacement(i + 1) < pmnfo::OceanSim::contact_rows - 1e-3f) {
                continue;
            }
            // Just after the hit the lower line moves down faster than the upper one.
            TEST_ASSERT(s.velocity(i + 1) > s.velocity(i));
            pmnfo::OceanSim probe = s;
            float upper_min = 0.0f;
            for (int j = 1; j <= 240; ++j) {
                probe.advance_to(static_cast<float>(k + j) * step);
                upper_min = std::min(upper_min, probe.displacement(i));
            }
            TEST_ASSERT(upper_min < -0.05f); // swings back above its rest position
            ++checked;
        }
    }
    TEST_ASSERT(checked == 3);
    s.advance_to(pmnfo::OceanSim::period_s);
    TEST_ASSERT(s.contacts() >= rows / 2); // most lines hit their neighbour in one wave
}

// Bounds over three waves: |d| <= 0.45 rows, neighbouring glyphs at the same x never more than
// 0.3 rows closer than at rest, characters visibly different, calm before each wave.
void test_limits_and_calm() {
    pmnfo::OceanSim s;
    s.set_rows(rows);
    float max_d = 0.0f;
    float max_rel = 0.0f;
    float max_char = 0.0f;
    for (int k = 1; k <= 3 * 1080; ++k) {
        const float t = static_cast<float>(k) * step;
        s.advance_to(t);
        const float phase = std::fmod(t, pmnfo::OceanSim::period_s);
        for (int i = 0; i < rows; ++i) {
            max_d = std::max(max_d, std::fabs(s.displacement(i)));
            for (long col = 0; col < 120; col += 3) {
                const float a = glyph_dy(s, i, col);
                if (i + 1 < rows) {
                    max_rel = std::max(max_rel, a - glyph_dy(s, i + 1, col));
                }
                max_char = std::max(max_char, std::fabs(a - glyph_dy(s, i, col + 1)));
                if (phase > 8.7f) {
                    TEST_ASSERT(a == 0.0f); // calm before the next wave
                }
            }
        }
    }
    TEST_ASSERT(max_d <= pmnfo::OceanSim::max_rows + 1e-6f && max_d >= 0.3f);
    TEST_ASSERT(max_rel <= 0.3f);
    TEST_ASSERT(max_char > 0.05f);
}

void test_determinism_and_reset() {
    pmnfo::OceanSim a;
    pmnfo::OceanSim b;
    a.set_rows(rows);
    b.set_rows(rows);
    a.advance_to(2.5f);
    for (int k = 1; k <= 300; ++k) {
        b.advance_to(static_cast<float>(k) * step);
    }
    for (int i = 0; i < rows; ++i) {
        TEST_ASSERT(std::fabs(a.displacement(i) - b.displacement(i)) < 1e-5f);
    }
    // Going back in time restarts from rest; a calm surface gives no offset at all.
    a.advance_to(0.0f);
    TEST_ASSERT(!a.active() && a.displacement(5) == 0.0f);
    TEST_ASSERT(glyph_dy(a, 5, 3) == 0.0f);
    // Out-of-range lines are calm; resizing keeps the remaining lines.
    const float kept = b.displacement(3);
    TEST_ASSERT(kept != 0.0f);
    b.set_rows(20);
    TEST_ASSERT(b.rows() == 20 && b.displacement(25) == 0.0f);
    TEST_ASSERT(b.displacement(3) == kept);
}

// A line keeps its motion while the text scrolls: scrolling up by two rows moves line 20 to
// window row 18 with the same displacement and velocity, and the next step continues smoothly.
void test_scroll_keeps_motion() {
    pmnfo::OceanSim s;
    s.set_rows(rows);
    s.advance_to(2.5f);
    std::array<float, rows> d{};
    std::array<float, rows> v{};
    for (int i = 0; i < rows; ++i) {
        d[static_cast<std::size_t>(i)] = s.displacement(i);
        v[static_cast<std::size_t>(i)] = s.velocity(i);
    }
    TEST_ASSERT(d[10] != 0.0f && v[10] != 0.0f);
    const long kicks = s.kicks();
    s.set_view(2, rows, 0.0f);
    // The front is at window row 2.5 / 5 * 40 - 1 = 19: the scroll carried lines 19 and 20 from
    // ahead of it to behind it. Scrolling kicks nobody: every line keeps its state.
    TEST_ASSERT(s.kicks() == kicks);
    for (int i = 2; i < rows; ++i) {
        const auto k = static_cast<std::size_t>(i);
        TEST_ASSERT(s.displacement(i) == d[k] && s.velocity(i) == v[k]);
    }
    // Lines that scrolled into view start at rest.
    TEST_ASSERT(s.displacement(rows) == 0.0f && s.velocity(rows + 1) == 0.0f);
    const float before = s.displacement(10);
    s.advance_to(2.5f + step);
    TEST_ASSERT(std::fabs(s.displacement(10) - before) <= 4.0f * step + 1e-5f);
    // Lines 19 and 20, carried behind the front, stay unkicked for this wave: by its end lines
    // 0..18 (before the scroll) and 21..41 (reached by the front) were kicked, 40 in all.
    s.advance_to(pmnfo::OceanSim::period_s - 0.1f);
    TEST_ASSERT(s.kicks() == 40);
}

// A fast scroll into the wave (10 rows at once) kicks nobody by itself; the front then goes on
// kicking about one line per few steps, never a burst.
void test_fast_scroll_no_burst() {
    pmnfo::OceanSim s;
    s.set_rows(rows);
    s.advance_to(2.0f);
    const long before = s.kicks();
    s.set_view(10, rows, 0.0f);
    TEST_ASSERT(s.kicks() == before);
    long prev = s.kicks();
    for (int k = 1; k <= 60; ++k) {
        s.advance_to(2.0f + static_cast<float>(k) * step);
        TEST_ASSERT(s.kicks() - prev <= 1);
        prev = s.kicks();
    }
}

// Each line is kicked once per wave, even when the scroll moves it back under the front.
void test_one_kick_per_wave() {
    pmnfo::OceanSim s;
    s.set_rows(rows);
    s.advance_to(2.5f); // the front is about halfway down
    const long early = s.kicks();
    TEST_ASSERT(early > 10 && early < 30);
    // Scroll the text down by 5 rows: lines 0..34 move to rows 5..39, so kicked lines near the
    // front are ahead of it again; lines 35..39 leave the range; lines -5..-1 enter behind it.
    s.set_view(-5, rows, 0.0f);
    s.advance_to(pmnfo::OceanSim::period_s - 0.1f);
    TEST_ASSERT(s.kicks() == 35); // lines 0..34, once each
    TEST_ASSERT(s.displacement(-3) == 0.0f || s.velocity(-3) != 0.0f);
}

// Continuous scrolling during the waves: neighbouring glyphs never come more than 0.3 rows
// closer than at rest, and everything is calm before each next wave.
void test_scrolling_limits() {
    pmnfo::OceanSim s;
    float max_rel = 0.0f;
    for (int k = 1; k <= 3 * 540; ++k) {
        const float t = static_cast<float>(k) / 60.0f;
        const float scroll_rows = 3.0f * std::sin(t * 0.7f) + t * 0.4f; // back and forth
        const long first = static_cast<long>(std::floor(scroll_rows)) - 1;
        s.advance_to(t);
        s.set_view(first, rows, static_cast<float>(first) - scroll_rows);
        const float phase = std::fmod(t, pmnfo::OceanSim::period_s);
        for (long line = first; line + 1 < first + rows; ++line) {
            for (long col = 0; col < 120; col += 7) {
                const float a = glyph_dy(s, line, col);
                max_rel = std::max(max_rel, a - glyph_dy(s, line + 1, col));
                if (phase > 8.7f) {
                    TEST_ASSERT(a == 0.0f);
                }
            }
        }
    }
    TEST_ASSERT(max_rel <= 0.3f && max_rel > 0.1f);
}

} // namespace

void run_ocean_sim_tests() {
    test_scroll_keeps_motion();
    test_one_kick_per_wave();
    test_fast_scroll_no_burst();
    test_scrolling_limits();
    test_rolls_down();
    test_collisions_bounce();
    test_limits_and_calm();
    test_determinism_and_reset();
}
