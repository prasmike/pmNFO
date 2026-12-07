#pragma once

#include <cstdint>
#include <vector>

namespace pmnfo {

// A packed 32-bit image (any channel order), row-major without padding.
struct PixelImage {
    const std::vector<std::uint32_t>* pixels = nullptr;
    int width = 0;
    int height = 0;
};

// Number of differing pixels, the largest per-channel difference, the sum of each differing
// pixel's largest channel difference, and the bounding box of the differing pixels (empty,
// min > max, when the images are identical).
struct PixelDiff {
    long count = 0;
    int largest = 0;
    long long sum = 0;
    int min_x = 0;
    int min_y = 0;
    int max_x = -1;
    int max_y = -1;
};

// Offset (dx, dy) of the reference that matches the image best, and the differing pixels then.
struct OffsetMatch {
    int dx = 0;
    int dy = 0;
    long count = 0;
};

// Both images must have the same size; mismatching sizes compare as fully different.
PixelDiff pixel_difference(const PixelImage& a, const PixelImage& b);

// Compares `image` with `reference` moved by every (dx, dy) in -radius..radius: image(x, y)
// against reference(x - dx, y - dy), over the interior that every offset covers (a border of
// `radius` pixels, at most 4, is left out).
// Ties keep (0, 0), then the first offset in row order.
OffsetMatch best_offset(const PixelImage& image, const PixelImage& reference, int radius);

// Per-channel absolute difference multiplied by `gain` and clamped to 255, with the top byte
// (alpha in BGRA) set to 255. Empty when the sizes differ.
std::vector<std::uint32_t> amplified_difference(const PixelImage& a, const PixelImage& b, int gain);

} // namespace pmnfo
