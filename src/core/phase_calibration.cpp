#include "pmnfo/phase_calibration.h"

#include <algorithm>
#include <cmath>

namespace pmnfo {

namespace {

bool valid_input(const std::vector<std::vector<std::uint8_t>>& images,
                 const std::vector<std::uint8_t>& shifted) {
    if (images.size() != static_cast<std::size_t>(calibration_offsets) || shifted.empty()) {
        return false;
    }
    return std::all_of(images.begin(), images.end(), [&shifted](const auto& img) {
        return img.size() == shifted.size();
    });
}

} // namespace

std::optional<PhaseTable> classify_phases(const std::vector<std::vector<std::uint8_t>>& images,
                                          const std::vector<std::uint8_t>& shifted) {
    if (!valid_input(images, shifted) || images[0] == shifted) {
        return std::nullopt; // offsets do not move the render at all: nothing to measure
    }
    PhaseTable table;
    table.classes = 1;
    bool wrapped = false;
    for (int k = 1; k < calibration_offsets; ++k) {
        const auto& img = images[static_cast<std::size_t>(k)];
        if (img == shifted) {
            wrapped = true;
            table.next_pixel[static_cast<std::size_t>(k)] = 1U;
            continue;
        }
        if (wrapped) {
            return std::nullopt; // a new class after the wrap: not monotone
        }
        if (img == images[static_cast<std::size_t>(k - 1)]) {
            const std::uint8_t c = table.class_of[static_cast<std::size_t>(k - 1)];
            table.class_of[static_cast<std::size_t>(k)] = c;
            table.last_offset[c] = static_cast<std::uint8_t>(k);
            continue;
        }
        for (int j = 0; j < k - 1; ++j) {
            if (img == images[static_cast<std::size_t>(j)]) {
                return std::nullopt; // returns to an earlier class: not contiguous
            }
        }
        table.class_of[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(table.classes);
        table.first_offset[static_cast<std::size_t>(table.classes)] = static_cast<std::uint8_t>(k);
        table.last_offset[static_cast<std::size_t>(table.classes)] = static_cast<std::uint8_t>(k);
        ++table.classes;
    }
    return table;
}

void phase_for_fraction(const PhaseTable& table, float frac, int& phase, int& whole_step) noexcept {
    const auto k =
        static_cast<long>(std::floor(std::clamp(frac, 0.0f, 1.0f) * calibration_offsets));
    if (k >= calibration_offsets || table.classes < 1) {
        phase = 0;
        whole_step = k >= calibration_offsets ? 1 : 0;
        return;
    }
    const std::size_t i = static_cast<std::size_t>(k);
    whole_step = table.next_pixel[i] != 0U ? 1 : 0;
    phase = whole_step != 0 ? 0 : static_cast<int>(table.class_of[i]);
}

float class_offset(const PhaseTable& table, int phase) noexcept {
    if (phase <= 0 || phase >= table.classes) {
        return 0.0f;
    }
    const auto i = static_cast<std::size_t>(phase);
    const float mid =
        (static_cast<float>(table.first_offset[i]) + static_cast<float>(table.last_offset[i])) *
        0.5f;
    return mid / static_cast<float>(calibration_offsets);
}

} // namespace pmnfo
