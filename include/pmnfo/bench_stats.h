#pragma once

#include <vector>

namespace pmnfo {

// Summary of repeated benchmark runs: each run's median frame time (after its warm-up frames),
// the best (lowest) of them, which estimates the undisturbed cost on a noisy machine, and the
// worst, which shows the spread.
struct RunSummary {
    double best_median = 0.0;
    double worst_median = 0.0;
    int runs = 0;
};

// `runs` holds the per-frame times of each run; the first `warmup_frames` of every run are left
// out. Runs without frames after the warm-up are ignored.
RunSummary summarize_runs(const std::vector<std::vector<double>>& runs, int warmup_frames);

} // namespace pmnfo
