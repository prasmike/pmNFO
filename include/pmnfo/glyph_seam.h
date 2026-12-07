#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace pmnfo {

// Aliased ink of one glyph: `ink[y * width + x]` is non-zero where the glyph has ink, and the
// glyph origin lies at column `origin_x`. Masks of one font share their rows (same baseline).
struct InkMask {
    int width = 0;
    int height = 0;
    int origin_x = 0;
    std::vector<std::uint8_t> ink;
};

// Where two neighbouring glyphs of a line, A and then B with B's origin `gap` pixels right of
// A's, can be split so that A is drawn left of the split and B from it on without losing ink of
// either and without a pixel drawn by both: no A ink right of the split where B has none, no B
// ink left of it where A has none. Returns the split column relative to B's origin (the one
// nearest to it), or no value when no such column exists (the pair is then drawn unclipped).
std::optional<int> lossless_split(const InkMask& a, const InkMask& b, int gap);

} // namespace pmnfo
