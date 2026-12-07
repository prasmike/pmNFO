#include "pmnfo/text_layer_math.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pmnfo {

bool TextLayerKey::operator==(const TextLayerKey& o) const noexcept {
    return content == o.content && motion == o.motion && origin_x == o.origin_x &&
           origin_y == o.origin_y && width_px == o.width_px && height_px == o.height_px &&
           font == o.font && zoom == o.zoom && pixel_perfect == o.pixel_perfect;
}

std::uint64_t hash_layer_line(std::uint64_t hash, const std::u32string& text, float x) noexcept {
    constexpr std::uint64_t prime = 1099511628211ULL;
    for (const char32_t c : text) {
        hash = (hash ^ static_cast<std::uint64_t>(c)) * prime;
    }
    std::uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(x), "float is 32 bits");
    std::memcpy(&bits, &x, sizeof(bits));
    hash = (hash ^ bits) * prime;
    return (hash ^ 0x0AU) * prime; // line separator
}

bool layer_offset(float dx_px, float dy_px, bool pixel_perfect, int& ox, int& oy) noexcept {
    oy = static_cast<int>(std::floor(dy_px + 0.5f));
    const float rx = std::floor(dx_px + 0.5f);
    ox = static_cast<int>(rx);
    return pixel_perfect || std::fabs(dx_px - rx) <= 1.0f / 64.0f;
}

std::vector<std::pair<int, int>> layer_bands(int height_px, int max_px) {
    std::vector<std::pair<int, int>> out;
    if (height_px <= 0 || max_px <= 0) {
        return out;
    }
    for (int y = 0; y < height_px; y += max_px) {
        out.emplace_back(y, std::min(height_px, y + max_px));
    }
    return out;
}

bool whole_pixel(float v, int& out) noexcept {
    const float r = std::floor(v + 0.5f);
    out = static_cast<int>(r);
    return std::fabs(v - r) <= 1.0f / 64.0f;
}

bool baseline_layer_offset(const std::vector<float>& baselines_px, float dy_px, int& oy) noexcept {
    bool first = true;
    for (const float b : baselines_px) {
        const int o = static_cast<int>(std::floor(b + dy_px + 0.5f) - std::floor(b + 0.5f));
        if (!first && o != oy) {
            return false;
        }
        oy = o;
        first = false;
    }
    return !first;
}

} // namespace pmnfo
