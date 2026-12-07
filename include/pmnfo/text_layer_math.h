#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pmnfo {

// Everything a frame's text layer depends on; a layer is reused while the key is equal.
struct TextLayerKey {
    std::uint64_t content = 0; // hash of the visible lines' display text and x positions
    std::uint64_t motion = 0;  // changes every frame while glyphs are displaced (water, ripple)
    int origin_x = 0;          // layer origin in device pixels
    int origin_y = 0;
    int width_px = 0;
    int height_px = 0;
    int font = 0;
    int zoom = 0;
    bool pixel_perfect = false;

    bool operator==(const TextLayerKey& o) const noexcept;
    bool operator!=(const TextLayerKey& o) const noexcept {
        return !(*this == o);
    }
};

// FNV-1a over a line's display text and its x position, folded into `hash`.
std::uint64_t hash_layer_line(std::uint64_t hash, const std::u32string& text, float x) noexcept;
constexpr std::uint64_t layer_hash_seed = 1469598103934665603ULL;

// Whether a pass offset (device pixels) can be drawn from the layer, and the whole-pixel offset
// to draw it at: vertical offsets snap like glyph baselines (floor(v + 0.5)); horizontal ones
// must be whole pixels (within 1/64 px) unless pixel-perfect mode rounds glyph positions anyway.
bool layer_offset(float dx_px, float dy_px, bool pixel_perfect, int& ox, int& oy) noexcept;

// Whether `v` (device pixels) is a whole pixel within 1/64 px; `out` gets it rounded.
bool whole_pixel(float v, int& out) noexcept;

// Vertical layer offset of a DirectWrite pass at `dy_px`: glyph baselines snap as a whole
// (floor(baseline + dy + 0.5)), so the offset is snap(b + dy) - snap(b) for each line's device
// baseline b. True with that offset when it is the same for every line (and there is a line).
bool baseline_layer_offset(const std::vector<float>& baselines_px, float dy_px, int& oy) noexcept;

// Splits a layer of `height_px` rows into bands of at most `max_px` rows: [start, end) pairs.
std::vector<std::pair<int, int>> layer_bands(int height_px, int max_px);

} // namespace pmnfo
