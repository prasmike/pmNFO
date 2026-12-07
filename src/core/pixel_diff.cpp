#include "pmnfo/pixel_diff.h"

#include <algorithm>
#include <cstdlib>

namespace pmnfo {

namespace {

bool valid(const PixelImage& img) noexcept {
    return img.pixels != nullptr && img.width > 0 && img.height > 0 &&
           img.pixels->size() ==
               static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height);
}

bool same_size(const PixelImage& a, const PixelImage& b) noexcept {
    return valid(a) && valid(b) && a.width == b.width && a.height == b.height;
}

int channel_difference(std::uint32_t a, std::uint32_t b) noexcept {
    int largest = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const int ca = static_cast<int>((a >> shift) & 0xFFU);
        const int cb = static_cast<int>((b >> shift) & 0xFFU);
        largest = std::max(largest, std::abs(ca - cb));
    }
    return largest;
}

std::uint32_t pixel_at(const PixelImage& img, int x, int y) noexcept {
    return (*img.pixels)[static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) +
                         static_cast<std::size_t>(x)];
}

// Differing pixels of image(x, y) against reference(x - dx, y - dy) over the interior that
// every offset within `radius` covers, so all offsets compare the same number of pixels.
long count_shifted(
    const PixelImage& image, const PixelImage& reference, int dx, int dy, int radius) {
    long count = 0;
    for (int y = radius; y < image.height - radius; ++y) {
        for (int x = radius; x < image.width - radius; ++x) {
            if (pixel_at(image, x, y) != pixel_at(reference, x - dx, y - dy)) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace

PixelDiff pixel_difference(const PixelImage& a, const PixelImage& b) {
    PixelDiff d;
    if (!same_size(a, b)) {
        d.count = valid(a) ? static_cast<long>(a.pixels->size()) : 0L;
        d.largest = 255;
        return d;
    }
    d.min_x = a.width;
    d.min_y = a.height;
    for (int y = 0; y < a.height; ++y) {
        for (int x = 0; x < a.width; ++x) {
            const int diff = channel_difference(pixel_at(a, x, y), pixel_at(b, x, y));
            if (diff == 0) {
                continue;
            }
            ++d.count;
            d.largest = std::max(d.largest, diff);
            d.sum += diff;
            d.min_x = std::min(d.min_x, x);
            d.min_y = std::min(d.min_y, y);
            d.max_x = std::max(d.max_x, x);
            d.max_y = std::max(d.max_y, y);
        }
    }
    if (d.count == 0) {
        d.min_x = 0;
        d.min_y = 0;
    }
    return d;
}

OffsetMatch best_offset(const PixelImage& image, const PixelImage& reference, int radius) {
    OffsetMatch best;
    if (!same_size(image, reference)) {
        best.count = valid(image) ? static_cast<long>(image.pixels->size()) : 0L;
        return best;
    }
    const int r = std::clamp(radius, 0, std::min(4, (std::min(image.width, image.height) - 1) / 2));
    best.count = count_shifted(image, reference, 0, 0, r);
    for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
            if (dx == 0 && dy == 0) {
                continue;
            }
            const long count = count_shifted(image, reference, dx, dy, r);
            if (count < best.count) {
                best = {dx, dy, count};
            }
        }
    }
    return best;
}

std::vector<std::uint32_t>
amplified_difference(const PixelImage& a, const PixelImage& b, int gain) {
    std::vector<std::uint32_t> out;
    if (!same_size(a, b)) {
        return out;
    }
    const int g = std::clamp(gain, 1, 255);
    out.resize(a.pixels->size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        std::uint32_t px = 0xFF000000U;
        for (int shift = 0; shift < 24; shift += 8) {
            const int ca = static_cast<int>(((*a.pixels)[i] >> shift) & 0xFFU);
            const int cb = static_cast<int>(((*b.pixels)[i] >> shift) & 0xFFU);
            const int v = std::min(255, std::abs(ca - cb) * g);
            px |= static_cast<std::uint32_t>(v) << shift;
        }
        out[i] = px;
    }
    return out;
}

} // namespace pmnfo
