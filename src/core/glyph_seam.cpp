#include "pmnfo/glyph_seam.h"

#include <algorithm>
#include <climits>
#include <cstdlib>

namespace pmnfo {

namespace {

bool valid(const InkMask& m) noexcept {
    return m.width > 0 && m.height > 0 &&
           m.ink.size() == static_cast<std::size_t>(m.width) * static_cast<std::size_t>(m.height);
}

// Ink at absolute column `x` (relative to the mask's glyph origin) and row `y`.
bool ink_at(const InkMask& m, int x, int y) noexcept {
    const int col = x + m.origin_x;
    if (col < 0 || col >= m.width || y < 0 || y >= m.height) {
        return false;
    }
    return m.ink[static_cast<std::size_t>(y) * static_cast<std::size_t>(m.width) +
                 static_cast<std::size_t>(col)] != 0U;
}

// First and last inked column relative to the glyph origin; first > last when empty.
void ink_columns(const InkMask& m, int& first, int& last) noexcept {
    first = INT_MAX;
    last = INT_MIN;
    for (int y = 0; y < m.height; ++y) {
        for (int col = 0; col < m.width; ++col) {
            if (m.ink[static_cast<std::size_t>(y) * static_cast<std::size_t>(m.width) +
                      static_cast<std::size_t>(col)] != 0U) {
                first = std::min(first, col - m.origin_x);
                last = std::max(last, col - m.origin_x);
            }
        }
    }
}

// Whether splitting at absolute column `s` (A's origin at 0, B's at `gap`) loses no ink.
bool split_is_lossless(const InkMask& a, const InkMask& b, int gap, int s, int lo, int hi) {
    const int rows = std::min(a.height, b.height);
    for (int x = lo; x <= hi; ++x) {
        for (int y = 0; y < rows; ++y) {
            const bool in_a = ink_at(a, x, y);
            const bool in_b = ink_at(b, x - gap, y);
            if ((x >= s && in_a && !in_b) || (x < s && in_b && !in_a)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

std::optional<int> lossless_split(const InkMask& a, const InkMask& b, int gap) {
    if (!valid(a) || !valid(b)) {
        return std::nullopt;
    }
    int a_first = 0;
    int a_last = 0;
    int b_first = 0;
    int b_last = 0;
    ink_columns(a, a_first, a_last);
    ink_columns(b, b_first, b_last);
    if (a_first > a_last || b_first > b_last) {
        return 0; // an empty glyph shares nothing: split at the cell boundary
    }
    const int lo = b_first + gap; // first column B can paint
    const int hi = a_last;        // last column A can paint
    if (hi < lo) {
        return std::clamp(gap, hi + 1, lo) - gap; // no overlap: any column between the inks
    }
    std::optional<int> best;
    for (int s = lo; s <= hi + 1; ++s) {
        if (split_is_lossless(a, b, gap, s, lo, hi) &&
            (!best || std::abs(s - gap) < std::abs(*best - gap))) {
            best = s;
        }
    }
    if (!best) {
        return std::nullopt;
    }
    return *best - gap;
}

} // namespace pmnfo
