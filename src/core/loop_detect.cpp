#include "pmnfo/loop_detect.h"
#include "pmnfo/gme_hooks.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace pmnfo {

namespace {

constexpr std::uint64_t fnv_prime = 1099511628211ULL;

thread_local LoopRecorder* active_recorder = nullptr;

std::uint64_t frame_at(const std::vector<std::uint64_t>& frames, long i) noexcept {
    return frames[static_cast<std::size_t>(i)];
}

// Length of the run of silent (0) frames at the end.
long trailing_silence(const std::vector<std::uint64_t>& frames) noexcept {
    long run = 0;
    for (auto it = frames.rbegin(); it != frames.rend() && *it == 0; ++it) {
        ++run;
    }
    return run;
}

// First index s from which frames repeat with period p up to the end.
long repeat_start(const std::vector<std::uint64_t>& frames, long p) noexcept {
    const long n = static_cast<long>(frames.size());
    long i = n - p - 1;
    while (i >= 0 && frame_at(frames, i) == frame_at(frames, i + p)) {
        --i;
    }
    return i + 1;
}

bool has_sound(const std::vector<std::uint64_t>& frames, long start, long period) noexcept {
    for (long k = start; k < start + period; ++k) {
        if (frame_at(frames, k) != 0) {
            return true;
        }
    }
    return false;
}

} // namespace

LoopMatch find_loop(const std::vector<std::uint64_t>& frames, long min_period, long min_span) {
    const long n = static_cast<long>(frames.size());
    min_period = std::max(1L, min_period);
    if (trailing_silence(frames) >= std::max(min_span, 1L)) {
        return {};
    }
    for (long p = min_period; 2 * p <= n; ++p) {
        const long s = repeat_start(frames, p);
        if (n - s < 2 * p || n - s < min_span || !has_sound(frames, s, p)) {
            continue;
        }
        return {s, p};
    }
    return {};
}

void LoopRecorder::write(int addr, int data) noexcept {
    const auto value = (static_cast<std::uint64_t>(static_cast<unsigned>(addr)) << 8) |
                       static_cast<std::uint64_t>(data & 0xFF);
    hash_ = (hash_ ^ value) * fnv_prime;
    ++writes_;
}

void LoopRecorder::play_call() {
    frames_.push_back(writes_ > 0 ? hash_ : 0);
    hash_ = fnv_offset;
    writes_ = 0;
}

void LoopRecorder::mark(long ms) {
    marks_.emplace_back(static_cast<long>(frames_.size()), ms);
}

double LoopRecorder::ms_per_frame() const noexcept {
    if (marks_.empty() || marks_.back().first <= 0) {
        return 0.0;
    }
    const std::pair<long, long>& last = marks_.back();
    const std::pair<long, long>& mid = marks_[marks_.size() / 2];
    if (last.first - mid.first >= min_rate_frames) {
        return static_cast<double>(last.second - mid.second) /
               static_cast<double>(last.first - mid.first);
    }
    return static_cast<double>(last.second) / static_cast<double>(last.first);
}

long LoopRecorder::frame_ms(long frame) const noexcept {
    return std::lround(static_cast<double>(frame) * ms_per_frame());
}

long LoopRecorder::frames_for_ms(long ms) const noexcept {
    const double per_frame = ms_per_frame();
    if (per_frame <= 0.0) {
        return 1;
    }
    return std::max(1L, std::lround(static_cast<double>(ms) / per_frame));
}

LoopRecordingScope::LoopRecordingScope(LoopRecorder& recorder) noexcept
    : previous_(active_recorder) {
    active_recorder = &recorder;
}

LoopRecordingScope::~LoopRecordingScope() {
    active_recorder = previous_;
}

LoopLength looped_length(long intro_ms, long loop_ms) noexcept {
    LoopLength out;
    out.intro_ms = std::max(0L, intro_ms);
    out.loop_ms = std::max(0L, loop_ms);
    out.fade_start_ms = out.intro_ms + loop_repeats * out.loop_ms;
    out.length_ms = out.fade_start_ms + loop_fade_ms;
    return out;
}

double fade_gain(long t_ms, long fade_start_ms, long fade_ms) noexcept {
    if (fade_start_ms <= 0 || fade_ms <= 0 || t_ms <= fade_start_ms) {
        return 1.0;
    }
    if (t_ms >= fade_start_ms + fade_ms) {
        return 0.0;
    }
    const double rest =
        1.0 - static_cast<double>(t_ms - fade_start_ms) / static_cast<double>(fade_ms);
    return rest * rest;
}

bool is_sid_register(int addr) noexcept {
    return (addr >= 0xD400 && addr <= 0xD7FF) || (addr >= 0xDE00 && addr <= 0xDFFF);
}

bool is_sid_fingerprint_register(int addr) noexcept {
    if (!is_sid_register(addr)) {
        return false;
    }
    const int reg = addr & 0x1F;
    const bool pulse_width =
        reg == 0x02 || reg == 0x03 || reg == 0x09 || reg == 0x0A || reg == 0x10 || reg == 0x11;
    return !pulse_width;
}

LoopLength fallback_length() noexcept {
    LoopLength out;
    out.length_ms = loop_fallback_ms;
    out.fade_start_ms = loop_fallback_ms - loop_fade_ms;
    return out;
}

} // namespace pmnfo

void pmnfo_loop_write(int addr, int data) {
    if (pmnfo::active_recorder != nullptr) {
        pmnfo::active_recorder->write(addr, data);
    }
}

void pmnfo_sid_write(int addr, int data) {
    if (pmnfo::active_recorder != nullptr && pmnfo::is_sid_fingerprint_register(addr)) {
        pmnfo::active_recorder->write(addr, data);
    }
}

void pmnfo_loop_play_call(void) {
    if (pmnfo::active_recorder != nullptr) {
        pmnfo::active_recorder->play_call();
    }
}
