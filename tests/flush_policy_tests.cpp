#include "pmnfo/flush_policy.h"
#include "test_support.h"

namespace {

constexpr double period = 1000.0 / 60.0;

// Feeds `n` flushes with the same spacing; true when any of them asked for the fallback.
bool switches(pmnfo::FlushPolicy& p, int n, double spacing) {
    bool any = false;
    for (int i = 0; i < n; ++i) {
        any = p.on_flush(true, spacing, period) || any;
    }
    return any;
}

} // namespace

void run_flush_policy_tests() {
    // Synchronised flushes after 14-16 ms frames: returns one interval apart, even though each
    // wait is only 1-2 ms (the old "< 2 ms" rule switched here).
    pmnfo::FlushPolicy sync;
    TEST_ASSERT(!switches(sync, 100, period));
    // A frame missing a refresh: two intervals apart, still synchronised.
    TEST_ASSERT(!switches(sync, 5, 2.0 * period));
    // DwmFlush that does not wait, with quick frames: returns 3 ms apart; switches on the third.
    pmnfo::FlushPolicy noop;
    TEST_ASSERT(!noop.on_flush(true, 3.0, period));
    TEST_ASSERT(!noop.on_flush(true, 3.0, period));
    TEST_ASSERT(noop.on_flush(true, 3.0, period));
    // Occasional early returns (a late frame followed by an on-time one) do not add up.
    pmnfo::FlushPolicy jitter;
    for (int i = 0; i < 50; ++i) {
        TEST_ASSERT(!jitter.on_flush(true, i % 2 == 0 ? 6.0 : period, period));
    }
    // Wine-like: a fixed 16 ms sleep after every frame, returns render + 16 ms apart: stays.
    pmnfo::FlushPolicy wine;
    TEST_ASSERT(!switches(wine, 50, 16.0 + 12.0));
    // The first flush after idle has no previous return and does not count.
    pmnfo::FlushPolicy idle;
    TEST_ASSERT(!idle.on_flush(true, 2.0, period));
    TEST_ASSERT(!idle.on_flush(true, 2.0, period));
    TEST_ASSERT(!idle.on_flush(true, -1.0, period)); // resets
    TEST_ASSERT(!idle.on_flush(true, 2.0, period));
    TEST_ASSERT(!idle.on_flush(true, 2.0, period));
    TEST_ASSERT(idle.on_flush(true, 2.0, period));
    // A failure switches at once.
    pmnfo::FlushPolicy fail;
    TEST_ASSERT(fail.on_flush(false, period, period));
}
