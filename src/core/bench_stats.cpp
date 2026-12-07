#include "pmnfo/bench_stats.h"

#include "pmnfo/frame_log.h"

#include <algorithm>

namespace pmnfo {

RunSummary summarize_runs(const std::vector<std::vector<double>>& runs, int warmup_frames) {
    RunSummary out;
    const std::size_t skip = static_cast<std::size_t>(std::max(0, warmup_frames));
    for (const std::vector<double>& run : runs) {
        if (run.size() <= skip) {
            continue;
        }
        const double median = percentile(
            std::vector<double>(run.begin() + static_cast<std::ptrdiff_t>(skip), run.end()), 0.5);
        out.best_median = out.runs == 0 ? median : std::min(out.best_median, median);
        out.worst_median = out.runs == 0 ? median : std::max(out.worst_median, median);
        ++out.runs;
    }
    return out;
}

} // namespace pmnfo
