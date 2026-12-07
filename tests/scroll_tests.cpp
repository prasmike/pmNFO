#include "pmnfo/scroll.h"
#include "test_support.h"

using pmnfo::add_scroll_impulse;
using pmnfo::ScrollModel;

void run_scroll_tests() {
    ScrollModel state;
    state = add_scroll_impulse(state, 100.0f);
    TEST_ASSERT_EQ(state.velocity_px_per_second, 100.0f);
}
