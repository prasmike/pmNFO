#include "pmnfo/ocean_sim.h"

#include "pmnfo/fx_field.h"

#include <algorithm>
#include <cmath>

namespace pmnfo {

namespace {

constexpr float dt = 1.0f / OceanSim::step_hz;
constexpr float two_pi = 6.2831853f;
constexpr float omega0 = two_pi / 1.4f; // spring: one swing in about 1.4 s
constexpr float damping = 1.2f;         // per second, while the wave runs
constexpr float calm_damping = 4.0f;    // per second, once it should settle
constexpr float calm_after_s = OceanSim::travel_s + 2.6f;
constexpr float kick_rows_per_s = 2.0f;
constexpr float restitution = 0.85f;
constexpr int contact_passes = 4;

float wave_phase(float time) noexcept {
    return time - std::floor(time / OceanSim::period_s) * OceanSim::period_s;
}

} // namespace

void OceanSim::shift_state(long view_first, int count) {
    std::vector<float> d(static_cast<std::size_t>(count), 0.0f);
    std::vector<float> v(static_cast<std::size_t>(count), 0.0f);
    std::vector<int> kicked(static_cast<std::size_t>(count), -1);
    std::vector<std::uint8_t> ahead(static_cast<std::size_t>(count), 0);
    std::vector<float> history(static_cast<std::size_t>(count) * history_steps, 0.0f);
    for (int i = 0; i < count; ++i) {
        const long line = view_first + i;
        if (!in_range(line)) {
            continue; // a new line: at rest, not kicked yet
        }
        const std::size_t from = index(line);
        const auto to = static_cast<std::size_t>(i);
        d[to] = d_[from];
        v[to] = v_[from];
        kicked[to] = kicked_wave_[from];
        ahead[to] = ahead_[from];
        std::copy_n(history_.begin() + static_cast<std::ptrdiff_t>(from * history_steps),
                    history_steps,
                    history.begin() + static_cast<std::ptrdiff_t>(to * history_steps));
    }
    d_.swap(d);
    v_.swap(v);
    kicked_wave_.swap(kicked);
    ahead_.swap(ahead);
    history_.swap(history);
}

void OceanSim::set_view(long view_first, int count, float first_slot_pos) {
    count = std::clamp(count, 0, 4096);
    if (count != rows_ || view_first != first_line_) {
        shift_state(view_first, count);
        rows_ = count;
        first_line_ = view_first;
    }
    first_slot_ = first_slot_pos;
    // Only the front's own movement kicks lines: a line the scroll carries across the front just
    // changes sides. Carried behind it, it stays unkicked in this wave; carried ahead of it, it is
    // kicked when the front reaches it (unless it already was in this wave).
    const float front = front_pos(time_);
    for (int i = 0; i < rows_; ++i) {
        ahead_[static_cast<std::size_t>(i)] = centre(i) > front ? 1U : 0U;
    }
}

void OceanSim::reset(float time) {
    std::fill(d_.begin(), d_.end(), 0.0f);
    std::fill(v_.begin(), v_.end(), 0.0f);
    std::fill(kicked_wave_.begin(), kicked_wave_.end(), -1);
    std::fill(ahead_.begin(), ahead_.end(), std::uint8_t{0});
    std::fill(history_.begin(), history_.end(), 0.0f);
    time_ = time;
    wave_ = -1;
    active_ = false;
}

void OceanSim::advance_to(float time) {
    if (time < time_ - 1e-4f) {
        reset(0.0f);
    }
    if (time - time_ > 2.0f * period_s) {
        reset(time - 2.0f * period_s);
    }
    while (time_ + dt <= time + 1e-6f) {
        step();
    }
}

// Window row (in rows from the window top) the front has reached at `time`: it starts one row
// above the window and crosses the simulated rows in `travel_s` seconds.
float OceanSim::front_pos(float time) const noexcept {
    return wave_phase(time) / travel_s * static_cast<float>(rows_) - 1.0f;
}

float OceanSim::centre(int i) const noexcept {
    return first_slot_ + static_cast<float>(i) + 0.5f;
}

void OceanSim::kick(int i, int wave) noexcept {
    // A random strength per line and wave, so neighbours move differently and collide.
    const int line = static_cast<int>((first_line_ + i) % 1000003L);
    const float strength = 0.3f + 1.2f * fx_hash(wave * 31 + 7, line);
    v_[static_cast<std::size_t>(i)] += kick_rows_per_s * strength;
    kicked_wave_[static_cast<std::size_t>(i)] = wave;
    active_ = true;
    ++kicks_;
}

void OceanSim::apply_kicks(float time) noexcept {
    const int wave = static_cast<int>(std::fmod(std::floor(time / period_s), 100003.0f));
    if (wave != wave_) {
        // A new wave: its front starts one row above the window, ahead of every line below it.
        for (int i = 0; i < rows_; ++i) {
            ahead_[static_cast<std::size_t>(i)] = centre(i) > -1.0f ? 1U : 0U;
        }
        wave_ = wave;
    }
    const float front = front_pos(time);
    for (int i = 0; i < rows_; ++i) {
        const bool ahead = centre(i) > front;
        const auto k = static_cast<std::size_t>(i);
        if (ahead_[k] != 0U && !ahead && kicked_wave_[k] != wave) {
            kick(i, wave);
        }
        ahead_[k] = ahead ? 1U : 0U;
    }
}

void OceanSim::resolve_contacts() noexcept {
    // Line i hits line i + 1 when it is `contact_rows` lower relative to it: push both back to
    // the contact distance and exchange their velocities (equal masses, a little energy lost).
    for (int pass = 0; pass < contact_passes; ++pass) {
        for (int i = 0; i + 1 < rows_; ++i) {
            float& d0 = d_[static_cast<std::size_t>(i)];
            float& d1 = d_[static_cast<std::size_t>(i + 1)];
            const float excess = (d0 - d1) - contact_rows;
            if (excess <= 0.0f) {
                continue;
            }
            d0 -= 0.5f * excess;
            d1 += 0.5f * excess;
            float& v0 = v_[static_cast<std::size_t>(i)];
            float& v1 = v_[static_cast<std::size_t>(i + 1)];
            if (v0 > v1) {
                const float mean = 0.5f * (v0 + v1);
                const float half_rel = 0.5f * restitution * (v0 - v1);
                v0 = mean - half_rel;
                v1 = mean + half_rel;
                ++contacts_;
            }
        }
    }
}

void OceanSim::settle_if_calm() noexcept {
    if (wave_phase(time_) < travel_s) {
        return; // the front is still kicking lines
    }
    for (int i = 0; i < rows_; ++i) {
        if (std::fabs(d_[static_cast<std::size_t>(i)]) > 0.004f ||
            std::fabs(v_[static_cast<std::size_t>(i)]) > 0.02f) {
            return;
        }
    }
    std::fill(d_.begin(), d_.end(), 0.0f);
    std::fill(v_.begin(), v_.end(), 0.0f);
    active_ = false;
}

void OceanSim::step() noexcept {
    time_ += dt;
    apply_kicks(time_);
    if (active_) {
        const float gamma = wave_phase(time_) > calm_after_s ? calm_damping : damping;
        for (int i = 0; i < rows_; ++i) {
            float& d = d_[static_cast<std::size_t>(i)];
            float& v = v_[static_cast<std::size_t>(i)];
            v += (-omega0 * omega0 * d - 2.0f * gamma * v) * dt;
            d += v * dt;
        }
        resolve_contacts();
        for (int i = 0; i < rows_; ++i) {
            float& d = d_[static_cast<std::size_t>(i)];
            if (std::fabs(d) > max_rows) {
                d = std::copysign(max_rows, d);
                v_[static_cast<std::size_t>(i)] = 0.0f;
            }
        }
        settle_if_calm();
    }
    history_pos_ = (history_pos_ + 1) % history_steps;
    for (int i = 0; i < rows_; ++i) {
        history_[static_cast<std::size_t>(i) * history_steps +
                 static_cast<std::size_t>(history_pos_)] = d_[static_cast<std::size_t>(i)];
    }
}

float OceanSim::displacement(long line) const noexcept {
    return in_range(line) ? d_[index(line)] : 0.0f;
}

float OceanSim::velocity(long line) const noexcept {
    return in_range(line) ? v_[index(line)] : 0.0f;
}

float OceanSim::displacement_delayed(long line, float delay_s) const noexcept {
    if (!in_range(line)) {
        return 0.0f;
    }
    const int k =
        std::clamp(static_cast<int>(std::lround(delay_s * step_hz)), 0, history_steps - 1);
    const int pos = (history_pos_ - k + history_steps) % history_steps;
    return history_[index(line) * history_steps + static_cast<std::size_t>(pos)];
}

OceanGlyphOffset
ocean_glyph_offset(const OceanSim& sim, float x_view, long line, long col) noexcept {
    // Delay along x: a smooth wobble of the front (0..0.3 s) plus a per-column jitter
    // (0..0.08 s). It depends only on x and the column, so two lines at the same x are sampled
    // at the same moment and keep the simulation's contact distance.
    const int c = static_cast<int>(col % 4099L);
    const float wobble = 0.6f * std::sin(two_pi * x_view / 700.0f + 1.3f) +
                         0.4f * std::sin(two_pi * x_view / 260.0f + 4.1f);
    const float delay = 0.15f + 0.15f * wobble + 0.08f * fx_hash(c, 41);
    const float d = sim.displacement_delayed(line, delay);
    if (d == 0.0f) {
        return {};
    }
    const int l = static_cast<int>(line % 1000003L);
    const float amp = 1.0f + 0.05f * (2.0f * fx_hash(l * 37 + 5, c) - 1.0f);
    const float sway = std::min(1.0f, std::fabs(sim.velocity(line)) / 1.0f);
    return {(2.0f * fx_hash(l * 37 + 9, c) - 1.0f) * sway, d * amp};
}

} // namespace pmnfo
