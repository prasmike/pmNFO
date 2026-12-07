#include "pmnfo/shell/frame_pacer.h"

#include <dwmapi.h>
#include <mmsystem.h>

#include <algorithm>

namespace pmnfo {

namespace {

LONGLONG qpc_now() noexcept {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

LONGLONG qpc_frequency() noexcept {
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    return freq.QuadPart > 0 ? freq.QuadPart : 1;
}

} // namespace

FramePacer::~FramePacer() {
    idle();
    if (timer_ != nullptr) {
        CloseHandle(timer_);
        timer_ = nullptr;
    }
}

double FramePacer::refresh_hz() {
    if (refresh_hz_ > 0.0) {
        return refresh_hz_;
    }
    DWM_TIMING_INFO info{};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &info)) &&
        info.rateRefresh.uiDenominator != 0 && info.rateRefresh.uiNumerator != 0) {
        refresh_hz_ = static_cast<double>(info.rateRefresh.uiNumerator) /
                      static_cast<double>(info.rateRefresh.uiDenominator);
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (refresh_hz_ <= 1.0 && EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) != FALSE &&
        dm.dmDisplayFrequency > 1) {
        refresh_hz_ = static_cast<double>(dm.dmDisplayFrequency);
    }
    if (refresh_hz_ <= 1.0 || refresh_hz_ > 1000.0) {
        refresh_hz_ = 60.0;
    }
    return refresh_hz_;
}

bool FramePacer::ready() const noexcept {
    return source_ == PacingSource::dwm || next_due_ == 0 || qpc_now() >= next_due_;
}

LONGLONG FramePacer::period_ticks() {
    return std::max<LONGLONG>(
        1, static_cast<LONGLONG>(static_cast<double>(qpc_frequency()) / refresh_hz()));
}

void FramePacer::frame_done() noexcept {
    if (source_ == PacingSource::dwm) {
        return;
    }
    const LONGLONG now = qpc_now();
    const LONGLONG period = period_ticks();
    // One interval after the previous due time; a late frame starts a new schedule instead of
    // bursting to catch up.
    next_due_ = (next_due_ == 0 || next_due_ + period < now) ? now + period : next_due_ + period;
}

void FramePacer::wait() {
    if (source_ == PacingSource::dwm) {
        wait_dwm();
        return;
    }
    wait_timer();
}

void FramePacer::wait_dwm() {
    const HRESULT hr = DwmFlush();
    const LONGLONG now = qpc_now();
    const double freq = static_cast<double>(qpc_frequency());
    const double since =
        last_flush_ == 0 ? -1.0 : static_cast<double>(now - last_flush_) * 1000.0 / freq;
    last_flush_ = now;
    if (policy_.on_flush(SUCCEEDED(hr), since, 1000.0 / refresh_hz())) {
        source_ = PacingSource::waitable_timer;
        next_due_ = 0;
    }
}

bool FramePacer::ensure_timer() {
    if (timer_ == nullptr) {
        timer_ = CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        high_res_ = timer_ != nullptr;
    }
    if (timer_ == nullptr) {
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }
    // A normal timer needs a 1 ms system timer resolution while frames are paced (released by
    // idle()).
    if (timer_ != nullptr && !high_res_ && !period_raised_ &&
        timeBeginPeriod(1) == TIMERR_NOERROR) {
        period_raised_ = true;
    }
    return timer_ != nullptr;
}

void FramePacer::wait_timer() {
    const LONGLONG freq = qpc_frequency();
    const LONGLONG now = qpc_now();
    if (next_due_ == 0 || now >= next_due_) {
        return; // a frame is due
    }
    const LONGLONG remaining = next_due_ - now;
    if (!ensure_timer()) {
        Sleep(static_cast<DWORD>(std::max<LONGLONG>(1, remaining * 1000 / freq)));
        return;
    }
    // Relative due time in 100 ns units (negative = relative).
    LARGE_INTEGER due{};
    due.QuadPart = -std::max<LONGLONG>(1, remaining * 10000000 / freq);
    if (SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE) == FALSE) {
        Sleep(1);
        return;
    }
    // Input ends the wait early; the caller handles it and waits again until the due time.
    const DWORD timeout = static_cast<DWORD>(remaining * 1000 / freq) + 5U;
    MsgWaitForMultipleObjects(1, &timer_, FALSE, timeout, QS_ALLINPUT);
}

void FramePacer::idle() noexcept {
    next_due_ = 0;
    last_flush_ = 0;
    if (period_raised_) {
        timeEndPeriod(1);
        period_raised_ = false;
    }
}

} // namespace pmnfo
