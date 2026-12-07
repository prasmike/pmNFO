#include "pmnfo/frame_log.h"

#include <algorithm>
#include <array>
#include <cstdio>

namespace pmnfo {

namespace {

std::string fixed3(double v) {
    std::array<char, 32> buf{};
    const int n = std::snprintf(buf.data(), buf.size(), "%.3f", v);
    return n > 0 ? std::string(buf.data(), static_cast<std::size_t>(std::min<int>(n, 31))) : "0";
}

std::string row_line(const FrameLogRow& r) {
    return fixed3(r.interval_ms) + "," + fixed3(r.render_ms) + "," + fixed3(r.prepare_ms) + "," +
           fixed3(r.water_ms) + "," + fixed3(r.scroll_y) + "," + std::to_string(r.width) + "," +
           std::to_string(r.height) + "," + std::to_string(r.atlas_draws) + "," +
           std::to_string(r.phase_draws) + "," + std::to_string(r.rect_glyphs) + "," +
           std::to_string(r.rect_calls) + "," + std::to_string(r.masks_created) + "," +
           std::to_string(r.layer_builds) + "," + std::to_string(r.layer_fills) + "\n";
}

std::string summary_line(const char* name, const std::vector<double>& v) {
    return std::string("# ") + name + " p50 " + fixed3(percentile(v, 0.5)) + " ms, p95 " +
           fixed3(percentile(v, 0.95)) + " ms, p99 " + fixed3(percentile(v, 0.99)) + " ms, max " +
           fixed3(percentile(v, 1.0)) + " ms\n";
}

} // namespace

void FrameLog::add(const FrameLogRow& row) {
    if (rows_.size() >= max_rows) {
        ++dropped_;
        return;
    }
    rows_.push_back(row);
}

double percentile(std::vector<double> values, double p) {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const double pos = std::clamp(p, 0.0, 1.0) * static_cast<double>(values.size() - 1);
    return values[static_cast<std::size_t>(pos + 0.5)];
}

namespace {

// "# pacing: <source used for most frames>, display <hz> Hz".
std::string pacing_line(const std::vector<FrameLogRow>& rows, double refresh_hz) {
    std::array<long, 3> counts{};
    for (const FrameLogRow& r : rows) {
        ++counts[static_cast<std::size_t>(r.pacing)];
    }
    const auto most = std::max_element(counts.begin(), counts.end()) - counts.begin();
    std::array<char, 32> hz{};
    const int n = std::snprintf(hz.data(), hz.size(), "%.1f", refresh_hz);
    const std::string rate =
        refresh_hz > 0.0 && n > 0 ? std::string(hz.data()) + " Hz" : std::string("unknown");
    return std::string("# pacing: ") + pacing_name(static_cast<PacingSource>(most)) + ", display " +
           rate + "\n";
}

} // namespace

const char* pacing_name(PacingSource source) noexcept {
    switch (source) {
    case PacingSource::dwm:
        return "dwm";
    case PacingSource::waitable_timer:
        return "waitable timer";
    default:
        return "timer";
    }
}

std::string FrameLog::to_csv() const {
    std::string out = "interval_ms,render_ms,prepare_ms,water_ms,scroll_y,width,height,"
                      "atlas_draws,phase_draws,rect_glyphs,rect_calls,masks_created,"
                      "layer_builds,layer_fills\n";
    std::vector<double> intervals;
    std::vector<double> renders;
    long over1 = 0;
    long over2 = 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        out += row_line(rows_[i]);
        renders.push_back(rows_[i].render_ms);
        if (i > 0) { // the first interval includes start-up
            intervals.push_back(rows_[i].interval_ms);
            over1 += rows_[i].interval_ms > 1000.0 / 60.0 ? 1 : 0;
            over2 += rows_[i].interval_ms > 2000.0 / 60.0 ? 1 : 0;
        }
    }
    out += "# summary: " + std::to_string(rows_.size()) + " frames, " + std::to_string(dropped_) +
           " not recorded\n";
    out += summary_line("interval", intervals) + summary_line("render", renders);
    out += "# intervals >16.7 ms: " + std::to_string(over1) +
           ", >33.3 ms: " + std::to_string(over2) + "\n";
    out += pacing_line(rows_, refresh_hz_);
    return out;
}

} // namespace pmnfo
