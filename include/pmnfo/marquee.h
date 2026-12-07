#pragma once

namespace pmnfo {

// Ping-pong marquee: offset (pixels) of text that is `overflow_px` wider than its box, after
// `elapsed_sec` seconds. It waits `pause_sec` at the start, scrolls to the end at
// `speed_px_per_sec`, waits again, scrolls back, and repeats; 0 when the text fits.
float marquee_offset(float overflow_px,
                     float elapsed_sec,
                     float speed_px_per_sec = 30.0f,
                     float pause_sec = 1.5f) noexcept;

} // namespace pmnfo
