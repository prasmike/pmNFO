#include "pmnfo/pixel_diff.h"
#include "test_support.h"

#include <cstdint>
#include <vector>

namespace {

// 8x6 black image with a 2x2 white square whose top-left corner is (x, y).
std::vector<std::uint32_t> square_at(int x, int y) {
    std::vector<std::uint32_t> px(8U * 6U, 0xFF000000U);
    for (int yy = y; yy < y + 2; ++yy) {
        for (int xx = x; xx < x + 2; ++xx) {
            px[static_cast<std::size_t>(yy) * 8U + static_cast<std::size_t>(xx)] = 0xFFFFFFFFU;
        }
    }
    return px;
}

} // namespace

void run_pixel_diff_tests() {
    const std::vector<std::uint32_t> ref = square_at(3, 2);
    const std::vector<std::uint32_t> same = square_at(3, 2);
    const std::vector<std::uint32_t> moved = square_at(4, 1); // ref moved by (+1, -1)
    const pmnfo::PixelImage r{&ref, 8, 6};
    const pmnfo::PixelImage s{&same, 8, 6};
    const pmnfo::PixelImage m{&moved, 8, 6};

    const pmnfo::PixelDiff none = pmnfo::pixel_difference(s, r);
    TEST_ASSERT(none.count == 0 && none.largest == 0 && none.max_x < none.min_x);
    const pmnfo::OffsetMatch zero = pmnfo::best_offset(s, r, 1);
    TEST_ASSERT(zero.dx == 0 && zero.dy == 0 && zero.count == 0);

    const pmnfo::PixelDiff d = pmnfo::pixel_difference(m, r);
    TEST_ASSERT(d.count == 6 && d.largest == 255 && d.sum == 6 * 255);
    TEST_ASSERT(d.min_x == 3 && d.min_y == 1 && d.max_x == 5 && d.max_y == 3);
    const pmnfo::OffsetMatch shift = pmnfo::best_offset(m, r, 1);
    TEST_ASSERT(shift.dx == 1 && shift.dy == -1 && shift.count == 0);

    const std::vector<std::uint32_t> amp = pmnfo::amplified_difference(m, r, 4);
    TEST_ASSERT(amp.size() == ref.size());
    TEST_ASSERT(amp[0] == 0xFF000000U);            // identical pixel: black, opaque
    TEST_ASSERT(amp[1U * 8U + 4U] == 0xFFFFFFFFU); // full difference clamps to 255
    std::vector<std::uint32_t> faint = square_at(3, 2);
    faint[2U * 8U + 3U] = 0xFFFDFEFFU; // differs by 2 / 1 / 0
    const pmnfo::PixelImage f{&faint, 8, 6};
    TEST_ASSERT(pmnfo::amplified_difference(f, r, 4)[2U * 8U + 3U] == 0xFF080400U);
    const pmnfo::PixelDiff fd = pmnfo::pixel_difference(f, r);
    TEST_ASSERT(fd.count == 1 && fd.largest == 2 && fd.sum == 2);

    const std::vector<std::uint32_t> small(4U, 0U);
    const pmnfo::PixelImage tiny{&small, 2, 2};
    TEST_ASSERT(pmnfo::amplified_difference(tiny, r, 4).empty());
    TEST_ASSERT(pmnfo::pixel_difference(tiny, r).largest == 255);
}
