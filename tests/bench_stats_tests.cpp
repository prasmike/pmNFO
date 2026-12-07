#include "pmnfo/bench_stats.h"
#include "test_support.h"

#include <vector>

void run_bench_stats_tests() {
    // A steady run with two spikes: the median ignores them.
    const std::vector<double> steady = {9.0, 3.3, 3.2, 13.9, 3.3, 3.4, 9.4, 3.3, 3.2};
    pmnfo::RunSummary one = pmnfo::summarize_runs({steady}, 1);
    TEST_ASSERT(one.runs == 1 && one.best_median == 3.3 && one.worst_median == 3.3);

    // A run slowed down as a whole does not change the best median, only the worst.
    const std::vector<double> slow = {9.0, 4.2, 4.3, 4.1, 4.2, 4.2};
    pmnfo::RunSummary two = pmnfo::summarize_runs({slow, steady, slow}, 1);
    TEST_ASSERT(two.runs == 3 && two.best_median == 3.3 && two.worst_median == 4.2);

    // A real regression slows every run: the best median follows it.
    pmnfo::RunSummary reg = pmnfo::summarize_runs({{0.0, 8.1, 8.2, 8.3}, {0.0, 8.4, 8.2}}, 1);
    TEST_ASSERT(reg.best_median >= 8.2 && reg.best_median <= 8.4);

    // The warm-up frame is left out: a huge first frame does not count.
    TEST_ASSERT(pmnfo::summarize_runs({{100.0, 1.0}}, 1).best_median == 1.0);
    // Without warm-up it counts: the median of {1, 100} is the upper middle value (percentile).
    TEST_ASSERT(pmnfo::summarize_runs({{100.0, 1.0}}, 0).best_median == 100.0);

    // Empty input and runs with only warm-up frames give zeros.
    const pmnfo::RunSummary none = pmnfo::summarize_runs({}, 1);
    TEST_ASSERT(none.runs == 0 && none.best_median == 0.0 && none.worst_median == 0.0);
    TEST_ASSERT(pmnfo::summarize_runs({{5.0}}, 1).runs == 0);
}
