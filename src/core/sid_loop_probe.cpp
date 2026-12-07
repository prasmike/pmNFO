#include "pmnfo/sid_loop_probe.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <optional>
#include <utility>

// The probe instance of cRSID (third_party/crsid/libcRSID_probe.c): the same API with every
// symbol renamed, so it never touches the playback instance.
extern "C" {
#include "crsid/crsid_probe_names.h"

#include "crsid/libcRSID.h"
}

namespace pmnfo {

namespace {

constexpr std::size_t chunk_frames = 4096;

std::mutex& probe_mutex() {
    static std::mutex m;
    return m;
}

// AC RMS of an interleaved stereo 16-bit chunk, full scale 1.0. The mean is removed first: a
// silent SID can still output a constant DC level (volume register, filter state).
double chunk_rms(const std::vector<std::int16_t>& buf) noexcept {
    if (buf.empty()) {
        return 0.0;
    }
    double sum = 0.0;
    double sum_sq = 0.0;
    for (const std::int16_t s : buf) {
        const double v = static_cast<double>(s) / 32768.0;
        sum += v;
        sum_sq += v * v;
    }
    const double n = static_cast<double>(buf.size());
    const double mean = sum / n;
    return std::sqrt(std::max(0.0, sum_sq / n - mean * mean));
}

// Output level of each rendered chunk: (end ms, RMS).
using LevelLog = std::vector<std::pair<long, double>>;

// True when every chunk overlapping [from_ms, to_ms) is below the silence level.
bool quiet_between(const LevelLog& levels, long from_ms, long to_ms) noexcept {
    long chunk_start = 0;
    for (const auto& [end_ms, rms] : levels) {
        if (end_ms > from_ms && chunk_start < to_ms && rms >= sid_silence_level) {
            return false;
        }
        chunk_start = end_ms;
    }
    return true;
}

// Start of the last loud chunk's end at or after `from_ms`: where the trailing silence begins.
long silence_start(const LevelLog& levels, long from_ms) noexcept {
    long start = from_ms;
    for (const auto& [end_ms, rms] : levels) {
        if (end_ms > from_ms && rms >= sid_silence_level) {
            start = end_ms;
        }
    }
    return start;
}

// A detected loop. A loop whose repeat is silent (the player keeps writing the same registers
// while the last note dies away and after) is the natural end where the output goes silent.
std::optional<LoopLength> detected_loop(const LoopRecorder& rec, const LevelLog& levels) {
    const LoopMatch m = find_loop(
        rec.frames(), rec.frames_for_ms(loop_min_period_ms), rec.frames_for_ms(sid_min_span_ms));
    if (!m.found()) {
        return std::nullopt;
    }
    const long intro = rec.frame_ms(m.start);
    const long loop_end = rec.frame_ms(m.start + m.period);
    if (quiet_between(levels, loop_end, rec.frame_ms(m.start + 2 * m.period))) {
        LoopLength ended;
        ended.length_ms = silence_start(levels, intro) + sid_end_pad_ms;
        return ended;
    }
    return looped_length(intro, loop_end - intro);
}

// Tracks the trailing silence of the output.
class SilenceTracker {
  public:
    // Returns the natural end once the silence has lasted sid_silence_ms.
    std::optional<long> update(bool quiet, long chunk_start_ms, long now_ms) noexcept {
        if (!quiet) {
            heard_ = true;
            start_ = -1;
            return std::nullopt;
        }
        if (start_ < 0) {
            start_ = chunk_start_ms;
        }
        if (heard_ && now_ms - start_ >= sid_silence_ms) {
            return start_ + sid_end_pad_ms;
        }
        return std::nullopt;
    }

  private:
    bool heard_ = false;
    long start_ = -1;
};

bool start_tune(std::vector<std::uint8_t>& data, int subtune, unsigned rate) {
    cRSID_init(static_cast<unsigned short>(rate), static_cast<unsigned short>(chunk_frames));
    cRSID_SIDheader* hdr = cRSID_processSIDfileData(data.data(), static_cast<int>(data.size()));
    if (hdr == nullptr) {
        return false;
    }
    const int tune = (subtune > 0) ? subtune : (hdr->DefaultSubtune > 0 ? hdr->DefaultSubtune : 1);
    cRSID_initSIDtune(hdr, static_cast<char>(tune));
    return true;
}

} // namespace

LoopLength sid_fallback_length() noexcept {
    LoopLength out;
    out.length_ms = sid_fallback_ms;
    out.fade_start_ms = sid_fallback_ms - loop_fade_ms;
    return out;
}

LoopLength probe_sid_length(const std::vector<std::uint8_t>& bytes,
                            int subtune,
                            unsigned rate,
                            const std::atomic<std::uint64_t>& token,
                            std::uint64_t mine) {
    if (bytes.empty() || rate == 0) {
        return {};
    }
    const std::lock_guard<std::mutex> lock(probe_mutex());
    std::vector<std::uint8_t> data = bytes; // cRSID copies from a mutable buffer
    LoopRecorder rec;
    const LoopRecordingScope scope(rec);
    if (!start_tune(data, subtune, rate)) {
        return {};
    }
    std::vector<std::int16_t> buf(chunk_frames * 2);
    SilenceTracker silence;
    LevelLog levels;
    std::uint64_t samples = 0;
    long next_check = loop_check_interval_ms;
    long now_ms = 0;
    while (now_ms < loop_detect_cap_ms) {
        if (token.load() != mine) {
            return {};
        }
        cRSID_generateSound(reinterpret_cast<unsigned char*>(buf.data()),
                            static_cast<unsigned short>(buf.size() * sizeof(std::int16_t)));
        const long chunk_start_ms = now_ms;
        samples += chunk_frames;
        now_ms = static_cast<long>(samples * 1000U / rate);
        rec.mark(now_ms);
        const double rms = chunk_rms(buf);
        levels.emplace_back(now_ms, rms);
        const bool quiet = rms < sid_silence_level;
        if (const auto end = silence.update(quiet, chunk_start_ms, now_ms)) {
            LoopLength ended;
            ended.length_ms = *end;
            return ended;
        }
        if (now_ms >= next_check) {
            next_check += loop_check_interval_ms;
            if (const auto found = detected_loop(rec, levels)) {
                return *found;
            }
        }
    }
    return sid_fallback_length();
}

} // namespace pmnfo
