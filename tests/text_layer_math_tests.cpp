#include "pmnfo/text_layer_math.h"
#include "test_support.h"

void run_text_layer_math_tests() {
    pmnfo::TextLayerKey a;
    a.content = 1;
    a.origin_y = -40;
    a.width_px = 900;
    pmnfo::TextLayerKey b = a;
    TEST_ASSERT(a == b);
    b.motion = 1; // displaced glyphs moved
    TEST_ASSERT(a != b);
    b = a;
    b.pixel_perfect = true;
    TEST_ASSERT(a != b);

    // The hash depends on text, position and line boundaries.
    const std::uint64_t h1 = pmnfo::hash_layer_line(pmnfo::layer_hash_seed, U"AB", 10.0f);
    TEST_ASSERT(h1 != pmnfo::hash_layer_line(pmnfo::layer_hash_seed, U"AB", 11.0f));
    TEST_ASSERT(h1 != pmnfo::hash_layer_line(pmnfo::layer_hash_seed, U"BA", 10.0f));
    TEST_ASSERT(pmnfo::hash_layer_line(
                    pmnfo::hash_layer_line(pmnfo::layer_hash_seed, U"A", 0.0f), U"B", 0.0f) !=
                pmnfo::hash_layer_line(pmnfo::layer_hash_seed, U"AB", 0.0f));

    int ox = 0;
    int oy = 0;
    // Whole-pixel offsets (shadow 2/3 px, glitch 4 px) use the layer.
    TEST_ASSERT(pmnfo::layer_offset(3.0f, 3.0f, false, ox, oy) && ox == 3 && oy == 3);
    TEST_ASSERT(pmnfo::layer_offset(-4.0f, 0.0f, false, ox, oy) && ox == -4 && oy == 0);
    // Vertical offsets snap like baselines (Arcade glow 0.08 row of 17 px = 1.36 px -> 1).
    TEST_ASSERT(pmnfo::layer_offset(0.0f, 1.36f, false, ox, oy) && ox == 0 && oy == 1);
    TEST_ASSERT(pmnfo::layer_offset(0.0f, 2.5f, false, ox, oy) && oy == 3);
    // Fractional horizontal offsets keep the per-glyph path in smooth mode,
    TEST_ASSERT(!pmnfo::layer_offset(1.5f, 0.0f, false, ox, oy));
    TEST_ASSERT(!pmnfo::layer_offset(0.3f, 0.0f, false, ox, oy));
    // but within 1/64 px they count as whole, and pixel-perfect mode rounds them.
    TEST_ASSERT(pmnfo::layer_offset(2.01f, 0.0f, false, ox, oy) && ox == 2);
    TEST_ASSERT(pmnfo::layer_offset(1.5f, 0.0f, true, ox, oy) && ox == 2);

    TEST_ASSERT(pmnfo::whole_pixel(3.0f, ox) && ox == 3);
    TEST_ASSERT(!pmnfo::whole_pixel(1.36f, ox));
    // Baselines at .4 px: a 1.36 px pass offset snaps .4+1.36 = 1.76 -> 2 against .4 -> 0: 2 px
    // (not round(1.36) = 1), the same for every line with the same fraction.
    TEST_ASSERT(pmnfo::baseline_layer_offset({10.4f, 27.4f, 44.4f}, 1.36f, oy) && oy == 2);
    // Baselines at .0: 0 + 1.36 -> 1.
    TEST_ASSERT(pmnfo::baseline_layer_offset({10.0f, 27.0f}, 1.36f, oy) && oy == 1);
    // Lines with different fractions need different offsets: no layer offset.
    TEST_ASSERT(!pmnfo::baseline_layer_offset({10.0f, 27.4f}, 1.36f, oy));
    TEST_ASSERT(!pmnfo::baseline_layer_offset({}, 1.0f, oy));

    const auto bands = pmnfo::layer_bands(9000, 4096);
    TEST_ASSERT(bands.size() == 3U && bands[0].first == 0 && bands[0].second == 4096 &&
                bands[2].first == 8192 && bands[2].second == 9000);
    TEST_ASSERT(pmnfo::layer_bands(700, 4096).size() == 1U);
    TEST_ASSERT(pmnfo::layer_bands(0, 4096).empty());
}
