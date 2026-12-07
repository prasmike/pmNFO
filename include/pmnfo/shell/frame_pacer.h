#pragma once

#include "pmnfo/flush_policy.h"
#include "pmnfo/frame_log.h"

#include <windows.h>

namespace pmnfo {

// Paces animation frames to the display refresh: DwmFlush (the next DWM composition) while it
// really waits for compositions (FlushPolicy), otherwise a high-resolution waitable timer at the
// refresh interval. On the timer path input ends a wait early, but the next frame still starts
// only at its due time (ready()).
class FramePacer {
  public:
    FramePacer() = default;
    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;
    ~FramePacer();

    // Whether the next frame may start now (always on the DWM path).
    bool ready() const noexcept;
    // Marks a frame as done: schedules the next due time on the timer path.
    void frame_done() noexcept;
    // Blocks until the next refresh (DWM) or until the due time or an input message (timer).
    void wait();
    // Forgets the schedule and releases the timer resolution request while the window is idle.
    void idle() noexcept;

    PacingSource source() const noexcept {
        return source_;
    }
    // Display refresh rate in Hz (measured once, 60 when unknown).
    double refresh_hz();

  private:
    void wait_dwm();
    void wait_timer();
    bool ensure_timer();
    LONGLONG period_ticks();

    PacingSource source_ = PacingSource::dwm;
    FlushPolicy policy_;
    LONGLONG last_flush_ = 0; // QPC tick of the previous DwmFlush return (0: none)
    double refresh_hz_ = 0.0;
    HANDLE timer_ = nullptr;
    bool high_res_ = false;
    bool period_raised_ = false;
    LONGLONG next_due_ = 0; // QPC tick the next timer frame is due (0: now)
};

} // namespace pmnfo
