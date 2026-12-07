#include "pmnfo/frame_log.h"
#include "test_support.h"

#include <string>

void run_frame_log_tests() {
    TEST_ASSERT(pmnfo::percentile({}, 0.5) == 0.0);
    TEST_ASSERT(pmnfo::percentile({3.0, 1.0, 2.0}, 0.5) == 2.0);
    TEST_ASSERT(pmnfo::percentile({3.0, 1.0, 2.0}, 1.0) == 3.0);
    pmnfo::FrameLog log;
    for (int i = 0; i < 10; ++i) {
        pmnfo::FrameLogRow row;
        row.interval_ms = (i == 5) ? 40.0 : (i == 7 ? 20.0 : 16.0);
        row.render_ms = 4.0;
        row.width = 960;
        row.height = 900;
        row.atlas_draws = 100;
        log.add(row);
    }
    const std::string csv = log.to_csv();
    TEST_ASSERT(csv.rfind("interval_ms,render_ms,prepare_ms,water_ms,", 0) == 0);
    TEST_ASSERT(csv.find("\n40.000,4.000,0.000,0.000,0.000,960,900,100,0,0,0,0,0,0\n") !=
                std::string::npos);
    TEST_ASSERT(csv.find("# summary: 10 frames, 0 not recorded") != std::string::npos);
    TEST_ASSERT(csv.find("# intervals >16.7 ms: 2, >33.3 ms: 1") != std::string::npos);
    TEST_ASSERT(csv.find("# render p50 4.000 ms") != std::string::npos);
    // Without pacing information every frame counts as the timer path and the rate is unknown.
    TEST_ASSERT(csv.find("# pacing: timer, display unknown\n") != std::string::npos);
    pmnfo::FrameLog paced;
    paced.set_refresh_hz(59.94);
    for (int i = 0; i < 5; ++i) {
        pmnfo::FrameLogRow row;
        row.pacing = i == 0 ? pmnfo::PacingSource::timer : pmnfo::PacingSource::dwm;
        paced.add(row);
    }
    TEST_ASSERT(paced.to_csv().find("# pacing: dwm, display 59.9 Hz\n") != std::string::npos);
    TEST_ASSERT(std::string(pmnfo::pacing_name(pmnfo::PacingSource::waitable_timer)) ==
                "waitable timer");
    // The row cap counts what it drops.
    pmnfo::FrameLog full;
    for (std::size_t i = 0; i < pmnfo::FrameLog::max_rows + 3; ++i) {
        full.add(pmnfo::FrameLogRow{});
    }
    TEST_ASSERT(full.size() == pmnfo::FrameLog::max_rows && full.dropped() == 3);
}
