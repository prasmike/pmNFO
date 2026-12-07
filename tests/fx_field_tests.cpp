#include "pmnfo/fx_field.h"
#include "pmnfo/fx_field_internal.h"
#include "test_support.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

using pmnfo::AnimatedEffect;
using pmnfo::FxColor;
using pmnfo::FxFrame;
using pmnfo::FxLayer;

namespace {

// A 320x160 viewport of 8x8 px samples whose document origin is at screen (0, doc_y).
FxFrame make_frame(float time, float doc_y = 0.0f) {
    FxFrame f;
    f.time = time;
    f.viewport_w = 320.0f;
    f.viewport_h = 160.0f;
    f.doc_y = doc_y;
    f.origin_y = doc_y;
    f.sample_w = 8.0f;
    f.sample_h = 8.0f;
    return f;
}

FxColor fill_at(AnimatedEffect e, float time, int c, int r) {
    return pmnfo::effect_fill_color(e, make_frame(time), c, r);
}

bool same(const FxColor& a, const FxColor& b) {
    return std::fabs(a.r - b.r) < 1e-4f && std::fabs(a.g - b.g) < 1e-4f &&
           std::fabs(a.b - b.b) < 1e-4f;
}

float luminance(const FxColor& c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

// First rain head row (brightness 1) of `col` in rows [0, 40), or -1.
int first_head_row(int col, float time) {
    for (int row = 0; row < 40; ++row) {
        if (pmnfo::matrix_rain(col, row, time) >= 1.0f) {
            return row;
        }
    }
    return -1;
}

void test_noise_helpers() {
    TEST_ASSERT(pmnfo::fx_hash(3, 9) == pmnfo::fx_hash(3, 9));
    TEST_ASSERT(pmnfo::fx_hash(3, 9) != pmnfo::fx_hash(9, 3));
    for (int i = -50; i < 50; ++i) {
        const float h = pmnfo::fx_hash(i, i * 7);
        TEST_ASSERT(h >= 0.0f && h < 1.0f);
        const float n = pmnfo::fx_fbm(static_cast<float>(i) * 0.37f, static_cast<float>(i) * 0.11f);
        TEST_ASSERT(n >= 0.0f && n < 1.0f);
    }
}

void test_fill_colors() {
    // Fire stays on its black -> red -> orange -> pale yellow ramp (r >= g >= b) and moves.
    bool moved = false;
    for (int c = 0; c < 40; c += 3) {
        const FxColor a = fill_at(AnimatedEffect::summer_flames, 0.0f, c, 8);
        const FxColor b = fill_at(AnimatedEffect::summer_flames, 0.5f, c, 8);
        TEST_ASSERT(a.r + 1e-4f >= a.g && a.g + 1e-4f >= a.b);
        moved = moved || !same(a, b);
    }
    TEST_ASSERT(moved);
    // Gradient Words stays inside the #ff5e9c / #7c5bff / #36c5ff stops and drifts over time.
    const FxColor g0 = fill_at(AnimatedEffect::gradient_words, 0.0f, 10, 8);
    const FxColor g1 = fill_at(AnimatedEffect::gradient_words, 1.0f, 10, 8);
    TEST_ASSERT(!same(g0, g1));
    for (const FxColor& g : {g0, g1}) {
        TEST_ASSERT(g.r >= 0.21f && g.r <= 1.0f && g.g >= 0.35f && g.g <= 0.78f && g.b >= 0.61f);
    }
    const FxColor h = fill_at(AnimatedEffect::hologram_panda, 0.3f, 10, 8);
    TEST_ASSERT(h.g > h.r && h.b > h.r);
    // Hologram Panda: no dark band across the glyphs (shallow scan modulation). The narrow
    // highlight band is excluded by comparing against the 75th percentile.
    std::vector<float> holo;
    for (int r = 0; r < 160; ++r) {
        holo.push_back(luminance(fill_at(AnimatedEffect::hologram_panda, 0.3f, 10, r)));
    }
    std::sort(holo.begin(), holo.end());
    TEST_ASSERT(holo.front() >= 0.8f * holo[holo.size() * 3 / 4]);
    const FxColor m = fill_at(AnimatedEffect::matrix_flow, 0.3f, 10, 8);
    TEST_ASSERT(m.g >= m.r && m.g >= m.b);
    // Rolling On Chrome never drops to a dark (unreadable) tone.
    for (int r = 0; r < 40; ++r) {
        for (int c = 0; c < 40; c += 5) {
            TEST_ASSERT(luminance(fill_at(AnimatedEffect::rolling_chrome, 0.7f, c, r)) > 0.5f);
        }
    }
}

// Patterns are anchored to the document: the same document cell keeps its colour when the
// document is scrolled (the grid moves with it).
void test_document_anchoring() {
    for (const AnimatedEffect e : {AnimatedEffect::summer_flames,
                                   AnimatedEffect::hologram_panda,
                                   AnimatedEffect::arcade_nights,
                                   AnimatedEffect::liquid_dream,
                                   AnimatedEffect::rolling_chrome}) {
        const FxColor before = pmnfo::effect_fill_color(e, make_frame(1.0f, 0.0f), 7, 12);
        const FxColor after = pmnfo::effect_fill_color(e, make_frame(1.0f, -96.0f), 7, 12);
        TEST_ASSERT(same(before, after));
    }
    TEST_ASSERT_EQ(pmnfo::effect_subrows(AnimatedEffect::hologram_panda), 8);
    TEST_ASSERT_EQ(pmnfo::effect_subrows(AnimatedEffect::arcade_nights), 8);
}

void test_layers() {
    FxLayer layer;
    FxFrame frame = make_frame(1.0f);
    pmnfo::build_fill_layer(AnimatedEffect::rainbow_hearts, frame, 40, 20, layer);
    TEST_ASSERT_EQ(layer.pixels.size(), 800U);
    TEST_ASSERT((layer.pixels[0] >> 24U) == 0xFFU); // opaque fill
    // Only Matrix Flow has a background layer; glows are glyph passes.
    for (const AnimatedEffect e : {AnimatedEffect::summer_flames,
                                   AnimatedEffect::blooming_spring,
                                   AnimatedEffect::arcade_nights,
                                   AnimatedEffect::bad_dreams}) {
        TEST_ASSERT(!pmnfo::build_background_layer(e, frame, layer));
    }
    TEST_ASSERT(pmnfo::build_background_layer(AnimatedEffect::matrix_flow, frame, layer));
    TEST_ASSERT(layer.nearest);
    TEST_ASSERT(frame.sample_w == 4.0f && frame.sample_h == 3.0f);
    std::uint32_t max_alpha = 0;
    for (const std::uint32_t px : layer.pixels) {
        max_alpha = std::max(max_alpha, px >> 24U);
    }
    TEST_ASSERT(max_alpha <= 90U); // dim rain: at most ~35 % opaque (head)
    // Flame ghosts: red-to-orange, partly transparent where the noise is low.
    pmnfo::build_flame_ghost_layer(make_frame(0.4f), 40, 20, layer);
    int transparent = 0;
    for (const std::uint32_t px : layer.pixels) {
        transparent += ((px >> 24U) == 0U) ? 1 : 0;
        TEST_ASSERT(((px >> 16U) & 0xFFU) >= ((px >> 8U) & 0xFFU)); // red >= green
    }
    TEST_ASSERT(transparent > 0 && transparent < 800);
}

void test_glow_passes() {
    // Blooming Spring: strong neon soft glow (quarter + eighth copies); Matrix: black mask.
    const pmnfo::FxSoftGlow bloom = pmnfo::soft_glow(AnimatedEffect::blooming_spring);
    TEST_ASSERT(bloom.neon && bloom.quarter > 0.5f && bloom.eighth > 0.0f);
    TEST_ASSERT(pmnfo::soft_glow(AnimatedEffect::matrix_flow).black);
    TEST_ASSERT(pmnfo::soft_glow(AnimatedEffect::arcade_nights).dy_rows > 0.0f);
    TEST_ASSERT(pmnfo::soft_glow(AnimatedEffect::hologram_panda).quarter == 0.0f);
    for (const pmnfo::FxGlowPass& gp : pmnfo::glow_passes(AnimatedEffect::arcade_nights, 16.0f)) {
        TEST_ASSERT(gp.dy > 0.0f); // the soft copy hangs below the text
    }
    TEST_ASSERT(pmnfo::glow_passes(AnimatedEffect::liquid_dream, 16.0f).empty());
}

void test_rain_and_ripple() {
    // Rain heads travel downward: a head found at time t is 1..10 rows lower 0.8 s later.
    int checked = 0;
    for (int col = 0; col < 30; ++col) {
        const int h0 = first_head_row(col, 2.0f);
        if (h0 < 0 || h0 > 25) {
            continue;
        }
        bool found = false;
        for (int row = h0 + 1; row <= h0 + 10; ++row) {
            found = found || pmnfo::matrix_rain(col, row, 2.8f) >= 1.0f;
        }
        TEST_ASSERT(found);
        ++checked;
    }
    TEST_ASSERT(checked > 5);
    const pmnfo::FxOffset o = pmnfo::ripple_offset(0.8f, 0.3f, 1.2f);
    TEST_ASSERT(std::hypot(o.du, o.dv) <= 0.0121f);
    TEST_ASSERT(pmnfo::is_color_effect(AnimatedEffect::summer_flames));
    TEST_ASSERT(!pmnfo::is_color_effect(AnimatedEffect::bad_dreams));
}

// Bad Dreams: calm stretches of several seconds, bursts under a second, only some single lines
// shifted during a burst and no split while calm.
void test_glitch_bursts() {
    int bursts = 0;
    float calm_run = 0.0f;
    float min_calm = 1e9f;
    float burst_run = 0.0f;
    float max_burst = 0.0f;
    bool was_burst = false;
    for (int i = 0; i < 7000; ++i) { // 70 s in 10 ms steps
        const float t = static_cast<float>(i) * 0.01f;
        const pmnfo::GlitchState g = pmnfo::glitch_state(t);
        if (g.burst) {
            if (!was_burst && i > 0) {
                min_calm = std::min(min_calm, calm_run);
                ++bursts;
            }
            burst_run = was_burst ? burst_run + 0.01f : 0.01f;
            max_burst = std::max(max_burst, burst_run);
            TEST_ASSERT(std::fabs(g.split_px) >= 2.0f && std::fabs(g.split_px) <= 5.0f);
            int shifted = 0;
            for (long line = 0; line < 200; ++line) {
                const float sh = pmnfo::glitch_line_shift(line, t);
                TEST_ASSERT(std::fabs(sh) <= 0.0401f);
                shifted += (sh != 0.0f) ? 1 : 0;
            }
            TEST_ASSERT(shifted > 5 && shifted < 70); // some single lines, never all
        } else {
            calm_run = was_burst ? 0.01f : calm_run + 0.01f;
            TEST_ASSERT(g.split_px == 0.0f);
            TEST_ASSERT(pmnfo::glitch_line_shift(3, t) == 0.0f);
        }
        was_burst = g.burst;
    }
    TEST_ASSERT(bursts >= 8);
    TEST_ASSERT(min_calm >= 3.0f);
    TEST_ASSERT(max_burst < 1.0f);
}

} // namespace

void test_backgrounds() {
    const pmnfo::FxBackground g = pmnfo::effect_background(AnimatedEffect::gradient_words);
    TEST_ASSERT(g.has && std::fabs(g.color.r - 10.0f / 255.0f) < 0.002f);
    const pmnfo::FxBackground v = pmnfo::effect_background(AnimatedEffect::arcade_nights);
    TEST_ASSERT(v.has && v.stripe_amp > 0.0f && v.color.b > v.color.g);
    TEST_ASSERT(pmnfo::effect_background(AnimatedEffect::hologram_panda).stripe_amp > 0.0f);
    for (const AnimatedEffect e : {AnimatedEffect::liquid_dream,
                                   AnimatedEffect::matrix_flow,
                                   AnimatedEffect::rolling_chrome}) {
        const pmnfo::FxBackground b = pmnfo::effect_background(e);
        TEST_ASSERT(b.has && luminance(b.color) < 0.05f); // near-black
    }
    TEST_ASSERT(!pmnfo::effect_background(AnimatedEffect::summer_flames).has);
    // Liquid Dream uses the reference plasma: its darkest tone is the deep violet stop.
    float min_l = 1.0f;
    for (int c = 0; c < 40; ++c) {
        min_l = std::min(min_l, luminance(fill_at(AnimatedEffect::liquid_dream, 3.0f, c, 5)));
    }
    // But the violet cloud is translucent: it shades the glyphs to 40-55 % of the pink
    // stop's brightness at its deepest.
    const float pink_l = luminance({1.0f, 0.2f, 0.6f});
    for (int r = 0; r < 20; ++r) {
        for (int c = 0; c < 40; ++c) {
            const float t = 0.5f * static_cast<float>(r);
            min_l = std::min(min_l, luminance(fill_at(AnimatedEffect::liquid_dream, t, c, r)));
        }
    }
    TEST_ASSERT(min_l >= 0.40f * pink_l);
    TEST_ASSERT(min_l <= 0.55f * pink_l);
}

void test_ocean_waves() {
    TEST_ASSERT(pmnfo::is_color_effect(AnimatedEffect::ocean_waves));
    // Ocean Waves is document-anchored (unlike the window-centred Smooth Ripple).
    const FxColor before =
        pmnfo::effect_fill_color(AnimatedEffect::ocean_waves, make_frame(1.0f, 0.0f), 7, 12);
    const FxColor after =
        pmnfo::effect_fill_color(AnimatedEffect::ocean_waves, make_frame(1.0f, -96.0f), 7, 12);
    TEST_ASSERT(same(before, after));
}

void test_crt_snap_scroll() {
    TEST_ASSERT(pmnfo::crt_snap_scroll(0.0f, 1.0f) == 0.0f);
    TEST_ASSERT(pmnfo::crt_snap_scroll(1.0f, 1.0f) == 0.0f);
    TEST_ASSERT(pmnfo::crt_snap_scroll(2.0f, 1.0f) == 3.0f);
    TEST_ASSERT(pmnfo::crt_snap_scroll(100.4f, 1.0f) == 99.0f);
    // At 150 % scaling one period is 2 DIPs; every result is a whole number of periods.
    for (int i = 0; i < 500; ++i) {
        const float s = pmnfo::crt_snap_scroll(static_cast<float>(i) * 0.37f, 1.5f);
        const float periods = s * 1.5f / 3.0f;
        TEST_ASSERT(std::fabs(periods - std::round(periods)) < 1e-4f);
        TEST_ASSERT(std::fabs(s - static_cast<float>(i) * 0.37f) <= 1.0f + 1e-4f);
    }
}

namespace {

bool same_bits(float a, float b) {
    return std::memcmp(&a, &b, sizeof(float)) == 0;
}

// The renderer's Summer Flames grid (1280x800 of 8x4 px samples plus margin), scrolled.
FxFrame flame_frame(float time) {
    FxFrame f;
    f.time = time;
    f.viewport_w = 1280.0f;
    f.viewport_h = 800.0f;
    f.sample_w = 8.0f;
    f.sample_h = 4.0f;
    f.origin_x = -24.0f;
    f.origin_y = 37.0f;
    f.doc_x = 3.0f;
    f.doc_y = -211.5f;
    return f;
}

// The row-coherent flame paths give bit-identical noise and layers.
void run_flame_row_noise_tests() {
    for (int frame = 0; frame < 5; ++frame) {
        const float t = static_cast<float>(frame) * 0.37f;
        pmnfo::detail::RowNoise3 noise;
        bool same = true;
        for (int r = 0; r < 220; ++r) {
            const float y = (static_cast<float>(r) + 0.5f) * 4.0f - 300.0f;
            noise.set_y(y / 9.0f + t * 2.6f);
            for (int c = 0; c < 169; c += 2) {
                const float x = (static_cast<float>(c) + 0.5f) * 8.0f - 40.0f;
                same = same && same_bits(noise.at(x / 24.0f),
                                         pmnfo::detail::fbm3_value(x / 24.0f, y / 9.0f + t * 2.6f));
            }
        }
        TEST_ASSERT(same);
        FxLayer fast;
        FxLayer ref;
        const FxFrame f = flame_frame(t);
        pmnfo::build_fill_layer(AnimatedEffect::summer_flames, f, 169, 220, fast);
        pmnfo::detail::build_fill_layer_generic(AnimatedEffect::summer_flames, f, 169, 220, ref);
        TEST_ASSERT(fast.pixels == ref.pixels && fast.cols == ref.cols && fast.rows == ref.rows);
        pmnfo::build_flame_ghost_layer(f, 169, 220, fast);
        pmnfo::detail::build_flame_ghost_layer_reference(f, 169, 220, ref);
        TEST_ASSERT(fast.pixels == ref.pixels && !fast.pixels.empty());
    }
}

} // namespace

void test_matrix_flow() {
    // Window-anchored: scrolling the document (by 100 px, a fractional number of cells) does
    // not move the rain or its tint.
    FxFrame a = make_frame(1.7f, 0.0f);
    FxFrame b = make_frame(1.7f, -100.0f);
    FxLayer la;
    FxLayer lb;
    TEST_ASSERT(pmnfo::build_background_layer(AnimatedEffect::matrix_flow, a, la));
    TEST_ASSERT(pmnfo::build_background_layer(AnimatedEffect::matrix_flow, b, lb));
    TEST_ASSERT(la.pixels == lb.pixels && !la.pixels.empty());
    TEST_ASSERT(a.origin_y == a.viewport_y && b.origin_y == b.viewport_y);
    for (int r = 0; r < 20; ++r) {
        for (int c = 0; c < 40; c += 3) {
            TEST_ASSERT(same(pmnfo::effect_fill_color(AnimatedEffect::matrix_flow, a, c, r),
                             pmnfo::effect_fill_color(AnimatedEffect::matrix_flow, b, c, r)));
        }
    }
    // Whole-cell steps: a quarter-cell sample grid (16 x 12 px cells); the rain moves over time.
    TEST_ASSERT(a.sample_w == 4.0f && a.sample_h == 3.0f);
    FxFrame later = make_frame(1.95f, 0.0f);
    FxLayer ll;
    TEST_ASSERT(pmnfo::build_background_layer(AnimatedEffect::matrix_flow, later, ll));
    TEST_ASSERT(ll.pixels != la.pixels);
}

void run_fx_field_tests() {
    test_matrix_flow();
    run_flame_row_noise_tests();
    test_crt_snap_scroll();
    test_ocean_waves();
    test_backgrounds();
    test_noise_helpers();
    test_fill_colors();
    test_document_anchoring();
    test_layers();
    test_glow_passes();
    test_rain_and_ripple();
    test_glitch_bursts();
}
