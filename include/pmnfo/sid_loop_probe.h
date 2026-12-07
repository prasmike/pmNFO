#pragma once

#include "pmnfo/loop_detect.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace pmnfo {

// Fallback for a SID subtune without a database length and without a detected loop: 3:00,
// fading out over the last loop_fade_ms.
constexpr long sid_fallback_ms = 180000;
// A SID loop must repeat for at least this long (game music: loop_min_span_ms). SID tunes often
// repeat a short bar for 20-30 s inside the song, which a shorter span takes for the loop.
constexpr long sid_min_span_ms = 60000;
// A subtune whose output stays below sid_silence_level for sid_silence_ms has ended, even if
// the player keeps writing registers (many use voice 3 as a random generator after an effect);
// its length is the start of that silence plus sid_end_pad_ms.
constexpr long sid_silence_ms = 6000;
constexpr long sid_end_pad_ms = 1000;
constexpr double sid_silence_level = 0.001; // -60 dBFS (RMS of the chunk, full scale 1.0)

LoopLength sid_fallback_length() noexcept;

// Emulates `subtune` (1-based; 0 = the tune's default) of the SID file `bytes` on a cRSID
// instance separate from the playback one, at `rate` Hz, and measures its length with the loop
// detector (see loop_detect.h): intro + 2 loops + fade, the natural end (no fade), or
// sid_fallback_length() after loop_detect_cap_ms. length_ms is 0 when the file is not a valid
// SID or `token` stops being equal to `mine`. Only one probe runs at a time (calls serialise).
LoopLength probe_sid_length(const std::vector<std::uint8_t>& bytes,
                            int subtune,
                            unsigned rate,
                            const std::atomic<std::uint64_t>& token,
                            std::uint64_t mine);

} // namespace pmnfo
