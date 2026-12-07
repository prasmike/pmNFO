#pragma once

namespace pmnfo {

// Decides whether DwmFlush really waits for DWM compositions. Synchronised returns come about one
// refresh interval apart however long the frame took to render (after a 15 ms frame the wait
// itself is only 1-2 ms); a DwmFlush that does not wait returns as soon as it is called, so
// consecutive returns come closer than half an interval when frames are quick.
class FlushPolicy {
  public:
    static constexpr int returns_before_fallback = 3;

    // Records one DwmFlush: `ok` its success, `since_previous_ms` the time since the previous
    // return (negative: none, e.g. the first frame after idle), `period_ms` the refresh interval.
    // Returns true when pacing must switch to the timer.
    bool on_flush(bool ok, double since_previous_ms, double period_ms) noexcept;

  private:
    int early_returns_ = 0;
};

} // namespace pmnfo
