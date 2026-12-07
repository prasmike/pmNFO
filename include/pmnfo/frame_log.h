#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace pmnfo {

// What scheduled a frame: the fallback timer message, the DWM composition wait, or the
// high-resolution waitable timer paced at the display refresh.
enum class PacingSource { timer = 0, dwm = 1, waitable_timer = 2 };

const char* pacing_name(PacingSource source) noexcept;

// One painted frame of a --frame-log session.
struct FrameLogRow {
    PacingSource pacing = PacingSource::timer; // counted for the summary, not a CSV column
    double interval_ms = 0.0;                  // since the previous paint
    double render_ms = 0.0;                    // BeginDraw .. EndDraw
    double prepare_ms = 0.0; // animated effect field preparation inside the render
    double water_ms = 0.0;   // Playing With Water simulation step(s) since the previous paint
    float scroll_y = 0.0f;
    int width = 0;
    int height = 0;
    long atlas_draws = 0;
    long phase_draws = 0;
    long rect_glyphs = 0;
    long rect_calls = 0;
    long masks_created = 0;
    long layer_builds = 0; // text layer redraws in this frame
    long layer_fills = 0;  // text passes drawn from the text layer
};

// Per-frame timing log of an interactive session, written as CSV with a summary when the
// window closes. Keeps at most `max_rows` rows (about 27 minutes at 60 fps) and counts the rest.
class FrameLog {
  public:
    static constexpr std::size_t max_rows = 100000;

    void add(const FrameLogRow& row);
    std::size_t size() const noexcept {
        return rows_.size();
    }
    long dropped() const noexcept {
        return dropped_;
    }
    // Header, one line per frame, then "# summary" lines: p50 / p95 / p99 / max of the interval
    // and render times and the number of intervals above 16.7 ms and 33.3 ms.
    std::string to_csv() const;
    // Display refresh rate (Hz) reported in the "# pacing:" summary line; 0 when unknown.
    void set_refresh_hz(double hz) noexcept {
        refresh_hz_ = hz;
    }

  private:
    double refresh_hz_ = 0.0;
    std::vector<FrameLogRow> rows_;
    long dropped_ = 0;
};

// Value at fraction `p` (0..1) of the sorted copy of `values`; 0 for an empty list.
double percentile(std::vector<double> values, double p);

} // namespace pmnfo
