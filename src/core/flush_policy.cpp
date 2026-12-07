#include "pmnfo/flush_policy.h"

namespace pmnfo {

bool FlushPolicy::on_flush(bool ok, double since_previous_ms, double period_ms) noexcept {
    if (!ok) {
        return true;
    }
    if (since_previous_ms < 0.0 || period_ms <= 0.0) {
        early_returns_ = 0; // nothing to compare with
        return false;
    }
    if (since_previous_ms < period_ms * 0.5) {
        return ++early_returns_ >= returns_before_fallback;
    }
    early_returns_ = 0;
    return false;
}

} // namespace pmnfo
