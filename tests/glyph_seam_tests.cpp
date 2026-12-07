#include "pmnfo/glyph_seam.h"
#include "test_support.h"

#include <string>
#include <vector>

namespace {

// Builds a mask from rows of '#' (ink) and '-' (no ink) with the glyph origin at column `origin_x`.
pmnfo::InkMask mask(const std::vector<std::string>& rows, int origin_x) {
    pmnfo::InkMask m;
    m.height = static_cast<int>(rows.size());
    m.width = rows.empty() ? 0 : static_cast<int>(rows[0].size());
    m.origin_x = origin_x;
    for (const std::string& row : rows) {
        for (const char c : row) {
            m.ink.push_back(c == '#' ? 1U : 0U);
        }
    }
    return m;
}

} // namespace

void run_glyph_seam_tests() {
    // Cells are 4 px wide (gap 4); masks have one column of margin on each side (origin at 1).
    // "_": a bottom bar from column -1 to 4, one pixel past its cell on both sides.
    const pmnfo::InkMask under = mask({"------", "------", "######"}, 1);
    // "I": a stem at column 2 and a bottom serif from 1 to 3, no ink at columns 0 and 4.
    const pmnfo::InkMask stem = mask({"---#--", "---#--", "--###-"}, 1);
    // "-" (box line): a middle bar from -1 to 4, like "_" one row up.
    const pmnfo::InkMask line = mask({"------", "######", "------"}, 1);
    const pmnfo::InkMask blank = mask({"------", "------", "------"}, 1);

    // "__": both bars cover the shared columns (3..4), so a split exists and paints them once.
    const std::optional<int> uu = pmnfo::lossless_split(under, under, 4);
    TEST_ASSERT(uu.has_value() && *uu == 0);
    // "--": the same for box lines.
    const std::optional<int> ll = pmnfo::lossless_split(line, line, 4);
    TEST_ASSERT(ll.has_value() && *ll == 0);
    // "_I": the underscore reaches column 4 (B's column 0), where "I" has no ink, so the split
    // must lie right of it (B's column 1), keeping the underscore's end.
    const std::optional<int> ui = pmnfo::lossless_split(under, stem, 4);
    TEST_ASSERT(ui.has_value() && *ui == 1);
    // "-I": the line's end pixel (column 4, middle row) has no "I" ink below it in that column
    // at that row, and "I" has ink at column 5 where the line has none: no lossless split.
    const pmnfo::InkMask wide_line = mask({"------", "######", "------"}, 0);
    TEST_ASSERT(!pmnfo::lossless_split(wide_line, stem, 4).has_value());
    // No overlap: "I I" spacing, any column between the inks; nearest to B's origin is 0.
    const std::optional<int> ii = pmnfo::lossless_split(stem, stem, 4);
    TEST_ASSERT(ii.has_value() && *ii == 0);
    // An empty glyph never needs clipping.
    TEST_ASSERT(pmnfo::lossless_split(blank, under, 4) == std::optional<int>(0));
    // Invalid masks give no split.
    TEST_ASSERT(!pmnfo::lossless_split(pmnfo::InkMask{}, under, 4).has_value());
}
