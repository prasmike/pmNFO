#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pmnfo {

// Ocean Waves: the visible document lines as a 1-D chain of masses, one per line. Every
// `period_s` seconds a wave front rolls down the window in `travel_s` seconds and kicks each line
// downwards with a random strength when its own movement reaches a line (once per wave; a
// scroll that carries a line across the front does not kick it). Each line swings on a damped
// spring around its rest position; when a line reaches the line below it (`contact_rows` of
// relative displacement, where the glyphs touch) the two collide elastically: the upper one bounces
// back and the lower one is pushed on. Lines keep their motion while the text scrolls; lines that
// scroll into view start at rest. All lines settle exactly before the next wave. Displacements are
// in text rows, downwards positive.
class OceanSim {
  public:
    static constexpr float step_hz = 120.0f;
    static constexpr float period_s = 9.0f;
    static constexpr float travel_s = 5.0f;
    static constexpr float contact_rows = 0.25f;
    static constexpr float max_rows = 0.45f;
    // Steps of displacement history kept per line (0.4 s, for delayed glyph sampling).
    static constexpr int history_steps = 48;

    // Simulates document lines [view_first, view_first + count). `first_slot_pos` is the top of
    // `view_first` relative to the window top, in rows (fractional while scrolling). Lines that
    // stay in the range keep their motion; new lines start at rest. Scrolling never kicks a
    // line: only the front's own movement does (see set_view in the source).
    void set_view(long view_first, int count, float first_slot_pos);
    // set_view(0, count, 0): lines 0..count-1 at window rows 0..count-1.
    void set_rows(int count) {
        set_view(0, count, 0.0f);
    }
    // Steps the simulation forward to effect time `time` (seconds). Going backwards restarts
    // from rest; a large jump simulates only the last two periods.
    void advance_to(float time);
    int rows() const noexcept {
        return rows_;
    }
    long first_line() const noexcept {
        return first_line_;
    }
    bool active() const noexcept {
        return active_;
    }
    float displacement(long line) const noexcept;
    float velocity(long line) const noexcept;
    // Displacement of `line` `delay_s` seconds ago (0 <= delay_s < history), for glyphs that the
    // front reaches a little later.
    float displacement_delayed(long line, float delay_s) const noexcept;
    // Number of collisions so far (for tests).
    long contacts() const noexcept {
        return contacts_;
    }
    // Number of front kicks so far (for tests).
    long kicks() const noexcept {
        return kicks_;
    }

  private:
    void reset(float time);
    void step() noexcept;
    float front_pos(float time) const noexcept;
    float centre(int i) const noexcept;
    void kick(int i, int wave) noexcept;
    void apply_kicks(float time) noexcept;
    void shift_state(long view_first, int count);
    void resolve_contacts() noexcept;
    void settle_if_calm() noexcept;
    bool in_range(long line) const noexcept {
        return line >= first_line_ && line - first_line_ < rows_;
    }
    std::size_t index(long line) const noexcept {
        return static_cast<std::size_t>(line - first_line_);
    }

    int rows_ = 0;
    long first_line_ = 0;
    float first_slot_ = 0.0f;
    std::vector<float> d_;
    std::vector<float> v_;
    std::vector<int> kicked_wave_;    // wave number of the line's last kick (-1: none)
    std::vector<std::uint8_t> ahead_; // the line's centre is below the front
    std::vector<float> history_;      // rows_ x history_steps ring buffer
    int history_pos_ = 0;
    int wave_ = -1; // wave number of the last step
    float time_ = 0.0f;
    long contacts_ = 0;
    long kicks_ = 0;
    bool active_ = false;
};

// Per-glyph Ocean Waves offset from the simulation: `x_view` is the glyph centre in viewport
// pixels, `line` / `col` its document line and column. The front reaches the glyph a little
// later depending on x (a smooth wobble that is the same for every line at that x, so
// neighbouring lines stay apart), each glyph has a small amplitude deviation and a horizontal
// sway of about +-1 px that scales with the line's speed.
struct OceanGlyphOffset {
    float dx_px = 0.0f;
    float dy_rows = 0.0f;
};
OceanGlyphOffset
ocean_glyph_offset(const OceanSim& sim, float x_view, long line, long col) noexcept;

} // namespace pmnfo
