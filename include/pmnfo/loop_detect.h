#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace pmnfo {

// Loop detection for game music without stored lengths. A background emulation records one
// fingerprint per play call (the sound-chip register writes made by that call); the music loops
// from the earliest point where that sequence starts repeating with the smallest period.

// Length policy: intro + loop_repeats loops, fading out over the last fade_ms. Music without a
// detected loop within detect_cap_ms of emulation gets fallback_ms (also with the fade).
constexpr long loop_repeats = 2;
constexpr long loop_fade_ms = 5000;
constexpr long loop_fallback_ms = 150000;
constexpr long loop_detect_cap_ms = 600000;
constexpr long loop_check_interval_ms = 5000;
constexpr long loop_min_period_ms = 1000;
constexpr long loop_min_span_ms = 20000;

struct LoopMatch {
    long start = -1; // first frame of the repeating part
    long period = 0; // frames per loop
    bool found() const noexcept {
        return start >= 0;
    }
};

// Smallest period p >= min_period whose repetition (frames[i] == frames[i + p]) runs unbroken
// from some start s to the end, verified by n - s >= 2p and n - s >= min_span. A loop made only of
// frames without writes (0) is not accepted; a trailing run of at least min_span such frames
// yields no match (the music may still go on).
LoopMatch find_loop(const std::vector<std::uint64_t>& frames, long min_period, long min_span);

// Collects per-play-call fingerprints and (frame count, ms) time marks.
class LoopRecorder {
  public:
    // A sound-chip register write: folded into the current play call's fingerprint.
    void write(int addr, int data) noexcept;
    // A play call starts: closes the fingerprint of the writes made since the previous one.
    void play_call();
    // Records that `ms` of music have been rendered after frames().size() play calls.
    void mark(long ms);
    const std::vector<std::uint64_t>& frames() const noexcept {
        return frames_;
    }
    // Time of frame `frame` in ms at the play-call rate (see ms_per_frame).
    long frame_ms(long frame) const noexcept;
    // Number of frames covering `ms` at the play-call rate (at least 1).
    long frames_for_ms(long ms) const noexcept;
    // Milliseconds per play call, measured over the second half of the marks: GME emulates
    // ahead of its reported position by a varying amount (mostly near the start, while it looks
    // for silence), so early marks would distort the rate. 0 without marks.
    double ms_per_frame() const noexcept;

  private:
    static constexpr std::uint64_t fnv_offset = 1469598103934665603ULL;
    static constexpr long min_rate_frames = 60; // frames spanned by the rate measurement
    std::uint64_t hash_ = fnv_offset;
    long writes_ = 0;
    std::vector<std::uint64_t> frames_;
    std::vector<std::pair<long, long>> marks_; // (frames so far, ms)
};

// Routes the GME hooks (gme_hooks.h) of the current thread to `recorder` while it lives.
class LoopRecordingScope {
  public:
    explicit LoopRecordingScope(LoopRecorder& recorder) noexcept;
    ~LoopRecordingScope();
    LoopRecordingScope(const LoopRecordingScope&) = delete;
    LoopRecordingScope& operator=(const LoopRecordingScope&) = delete;

  private:
    LoopRecorder* previous_;
};

struct LoopLength {
    long length_ms = 0;
    long fade_start_ms = 0;
    long intro_ms = -1; // -1: no loop
    long loop_ms = 0;
};

// Length and fade start for music that loops after `intro_ms` with period `loop_ms`.
LoopLength looped_length(long intro_ms, long loop_ms) noexcept;
// Length and fade start when no loop was found.
LoopLength fallback_length() noexcept;

// Gain of a fade-out at `t_ms`: 1 before `fade_start_ms`, then (1 - x)^2 with
// x = (t_ms - fade_start_ms) / fade_ms, reaching 0 at the end and staying 0 after it.
// No fade (always 1) when fade_start_ms <= 0 or fade_ms <= 0.
double fade_gain(long t_ms, long fade_start_ms, long fade_ms) noexcept;

// C64 addresses of SID registers: $D400-$D7FF (with its mirrors and extra SIDs) and
// $DE00-$DFFF (extra SIDs in the I/O areas).
bool is_sid_register(int addr) noexcept;
// SID registers that feed the loop fingerprint: all except the pulse widths. Players sweep the
// pulse width continuously across loops (Commando, Monty on the Run), so including it would keep
// the writes from ever repeating exactly although the music does.
bool is_sid_fingerprint_register(int addr) noexcept;

} // namespace pmnfo
