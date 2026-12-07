#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace pmnfo {

// Horizontal sub-pixel offsets sampled when calibrating text positions (1/32 px steps).
constexpr int calibration_offsets = 32;

// How DirectWrite quantises a glyph's fractional x position, measured from renders at the
// offsets k / 32 (k = 0..31): offsets with identical renders form one position class.
struct PhaseTable {
    int classes = 0;
    std::array<std::uint8_t, calibration_offsets> class_of{};     // offset -> class
    std::array<std::uint8_t, calibration_offsets> next_pixel{};   // 1: renders like offset 0
                                                                  // one whole pixel right
    std::array<std::uint8_t, calibration_offsets> first_offset{}; // class -> its first offset
    std::array<std::uint8_t, calibration_offsets> last_offset{};  // class -> its last offset
};

// Classifies `images` (the renders at offsets 0..31, all the same size) given `shifted`, the
// render at offset 32 (one whole pixel right). Classes must be contiguous runs in offset order
// and offsets rendering like `shifted` must form the tail; otherwise (or on bad input) there is
// no table.
std::optional<PhaseTable> classify_phases(const std::vector<std::vector<std::uint8_t>>& images,
                                          const std::vector<std::uint8_t>& shifted);

// Class and whole-pixel step of a fractional position `frac` (0 <= frac < 1): the sampled offset
// at or below it decides (DirectWrite moves to the next class at a boundary itself, so the
// sample k / 32 is valid for [k / 32, (k + 1) / 32)).
void phase_for_fraction(const PhaseTable& table, float frac, int& phase, int& whole_step) noexcept;

// Offset (pixels) to rasterise a class at: 0 for class 0, otherwise the middle of the class's
// sampled range, away from its boundaries.
float class_offset(const PhaseTable& table, int phase) noexcept;

} // namespace pmnfo
