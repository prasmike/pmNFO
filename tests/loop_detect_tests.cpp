#include "pmnfo/gme_hooks.h"
#include "pmnfo/loop_detect.h"
#include "test_support.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace {

// `intro` distinct frames, then a loop of `period` distinct frames repeated until `total`.
std::vector<std::uint64_t> song(long intro, long period, long total) {
    std::vector<std::uint64_t> out;
    for (long i = 0; i < total; ++i) {
        out.push_back(i < intro ? 1000000ULL + static_cast<std::uint64_t>(i)
                                : 1ULL + static_cast<std::uint64_t>((i - intro) % period));
    }
    return out;
}

void test_intro_and_loop() {
    const auto m = pmnfo::find_loop(song(450, 2700, 9000), 60, 1200);
    TEST_ASSERT(m.found());
    TEST_ASSERT_EQ(m.start, 450L);
    TEST_ASSERT_EQ(m.period, 2700L);
}

void test_loop_from_start() {
    const auto m = pmnfo::find_loop(song(0, 2300, 9000), 60, 1200);
    TEST_ASSERT(m.found());
    TEST_ASSERT_EQ(m.start, 0L);
    TEST_ASSERT_EQ(m.period, 2300L);
}

// Two full loops are needed: one loop and a bit is not enough.
void test_needs_one_repeat() {
    TEST_ASSERT(!pmnfo::find_loop(song(100, 3000, 5000), 60, 1200).found());
    TEST_ASSERT(pmnfo::find_loop(song(100, 3000, 6100), 60, 1200).found());
}

// A loop whose period is made of repeating halves reports the halves (the smallest period).
void test_smallest_period_wins() {
    std::vector<std::uint64_t> f;
    for (long i = 0; i < 9000; ++i) {
        f.push_back(1ULL + static_cast<std::uint64_t>(i % 600));
    }
    const auto m = pmnfo::find_loop(f, 60, 1200);
    TEST_ASSERT(m.found());
    TEST_ASSERT_EQ(m.period, 600L);
}

// A silent tail (no writes) is not a loop, and a long one gives no match at all.
void test_silence_rejected() {
    auto f = song(300, 1000, 3000);
    f.resize(3000 + 1500, 0ULL);
    TEST_ASSERT(!pmnfo::find_loop(f, 60, 1200).found());
    std::vector<std::uint64_t> quiet(6000, 0ULL);
    TEST_ASSERT(!pmnfo::find_loop(quiet, 60, 1200).found());
}

// A short coincidental repetition at the very end (under min_span) is not a loop.
void test_short_tail_coincidence_rejected() {
    std::vector<std::uint64_t> f;
    for (long i = 0; i < 9000; ++i) {
        f.push_back(5000000ULL + static_cast<std::uint64_t>(i));
    }
    for (long i = 0; i < 300; ++i) {
        f.push_back(7ULL + static_cast<std::uint64_t>(i % 100)); // 3 x 100 frames
    }
    TEST_ASSERT(!pmnfo::find_loop(f, 60, 1200).found());
    TEST_ASSERT(pmnfo::find_loop(f, 60, 200).found());
}

void test_no_loop() {
    std::vector<std::uint64_t> f;
    for (long i = 0; i < 9000; ++i) {
        f.push_back(42ULL + static_cast<std::uint64_t>(i) * 7919ULL);
    }
    TEST_ASSERT(!pmnfo::find_loop(f, 60, 1200).found());
    TEST_ASSERT(!pmnfo::find_loop({}, 60, 1200).found());
}

void test_recorder() {
    pmnfo::LoopRecorder r;
    r.write(0x00, 0x30);
    r.play_call(); // frame 0: the init writes
    r.play_call(); // frame 1: nothing written
    r.write(0x00, 0x30);
    r.play_call(); // frame 2: same writes as frame 0
    r.write(0x01, 0x30);
    r.play_call(); // frame 3: a different register
    TEST_ASSERT_EQ(r.frames().size(), 4U);
    TEST_ASSERT_EQ(r.frames()[1], 0ULL);
    TEST_ASSERT_EQ(r.frames()[0], r.frames()[2]);
    TEST_ASSERT_NE(r.frames()[0], r.frames()[3]);
    for (int i = 0; i < 56; ++i) {
        r.play_call();
    }
    r.mark(1000); // 60 frames in 1 s
    TEST_ASSERT_EQ(r.frame_ms(30), 500L);
    TEST_ASSERT_EQ(r.frame_ms(120), 2000L);
    TEST_ASSERT_EQ(r.frames_for_ms(20000), 1200L);
}

// The GME hooks reach the recorder only inside a recording scope on this thread.
void test_hook_scope() {
    pmnfo::LoopRecorder r;
    pmnfo_loop_play_call();
    pmnfo_loop_write(0x15, 0x0F);
    {
        const pmnfo::LoopRecordingScope scope(r);
        pmnfo_loop_write(0x00, 0x3F);
        pmnfo_loop_play_call();
        pmnfo_loop_play_call();
    }
    pmnfo_loop_play_call();
    TEST_ASSERT_EQ(r.frames().size(), 2U);
    TEST_ASSERT_NE(r.frames()[0], 0ULL);
    TEST_ASSERT_EQ(r.frames()[1], 0ULL);
}

// Early marks distorted by GME's look-ahead do not bend the rate: it comes from the second half.
void test_rate_ignores_early_marks() {
    pmnfo::LoopRecorder r;
    for (int i = 0; i < 10; ++i) {
        r.play_call();
    }
    r.mark(500); // 10 frames reported at 500 ms (look-ahead)
    for (int k = 1; k <= 4; ++k) {
        for (int i = 0; i < 60; ++i) {
            r.play_call();
        }
        r.mark(500 + 1000L * k); // then 60 frames per second
    }
    TEST_ASSERT(std::abs(r.ms_per_frame() - 1000.0 / 60.0) < 1e-9);
    TEST_ASSERT_EQ(r.frame_ms(60), 1000L);
    TEST_ASSERT_EQ(r.frames_for_ms(20000), 1200L);
}

void test_sid_register_filter() {
    TEST_ASSERT(pmnfo::is_sid_register(0xD400));
    TEST_ASSERT(pmnfo::is_sid_register(0xD7FF));
    TEST_ASSERT(pmnfo::is_sid_register(0xDE00));
    TEST_ASSERT(pmnfo::is_sid_register(0xDFFF));
    TEST_ASSERT(!pmnfo::is_sid_register(0xD3FF));
    TEST_ASSERT(!pmnfo::is_sid_register(0xD800));
    TEST_ASSERT(!pmnfo::is_sid_register(0x0400));
    TEST_ASSERT(pmnfo::is_sid_fingerprint_register(0xD400));
    TEST_ASSERT(pmnfo::is_sid_fingerprint_register(0xD404));
    TEST_ASSERT(pmnfo::is_sid_fingerprint_register(0xD418));
    TEST_ASSERT(pmnfo::is_sid_fingerprint_register(0xDE18));
    for (const int pw : {0xD402, 0xD403, 0xD409, 0xD40A, 0xD410, 0xD411, 0xD422, 0xDE03}) {
        TEST_ASSERT(!pmnfo::is_sid_fingerprint_register(pw));
    }
    TEST_ASSERT(!pmnfo::is_sid_fingerprint_register(0x0400));
    // pmnfo_sid_write ignores non-SID and pulse-width writes.
    pmnfo::LoopRecorder r;
    {
        const pmnfo::LoopRecordingScope scope(r);
        pmnfo_sid_write(0x0400, 0x20);
        pmnfo_sid_write(0xD402, 0x80);
        pmnfo_loop_play_call();
        pmnfo_sid_write(0xD418, 0x0F);
        pmnfo_loop_play_call();
    }
    TEST_ASSERT_EQ(r.frames().size(), 2U);
    TEST_ASSERT_EQ(r.frames()[0], 0ULL);
    TEST_ASSERT_NE(r.frames()[1], 0ULL);
}

void test_fade_gain() {
    TEST_ASSERT(pmnfo::fade_gain(0, 175000, 5000) == 1.0);
    TEST_ASSERT(pmnfo::fade_gain(175000, 175000, 5000) == 1.0);
    TEST_ASSERT(std::abs(pmnfo::fade_gain(177500, 175000, 5000) - 0.25) < 1e-12);
    TEST_ASSERT(pmnfo::fade_gain(180000, 175000, 5000) == 0.0);
    TEST_ASSERT(pmnfo::fade_gain(200000, 175000, 5000) == 0.0);
    TEST_ASSERT(pmnfo::fade_gain(200000, 0, 5000) == 1.0); // no fade
}

void test_lengths() {
    const auto l = pmnfo::looped_length(0, 44740);
    TEST_ASSERT_EQ(l.fade_start_ms, 89480L);
    TEST_ASSERT_EQ(l.length_ms, 94480L);
    TEST_ASSERT_EQ(l.intro_ms, 0L);
    const auto f = pmnfo::fallback_length();
    TEST_ASSERT_EQ(f.length_ms, 150000L);
    TEST_ASSERT_EQ(f.fade_start_ms, 145000L);
    TEST_ASSERT_EQ(f.intro_ms, -1L);
}

} // namespace

void run_loop_detect_tests() {
    test_intro_and_loop();
    test_loop_from_start();
    test_needs_one_repeat();
    test_smallest_period_wins();
    test_silence_rejected();
    test_short_tail_coincidence_rejected();
    test_no_loop();
    test_recorder();
    test_hook_scope();
    test_rate_ignores_early_marks();
    test_sid_register_filter();
    test_fade_gain();
    test_lengths();
}
