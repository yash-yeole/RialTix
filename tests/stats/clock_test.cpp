// stats::MonotonicRawClock: a valid std::chrono clock that reads CLOCK_MONOTONIC_RAW and never
// goes backwards. Its rate against real time is an environment fact, checked by hand and
// recorded in docs/environment.md, not here: a unit test cannot see the host's clock.

#include "stats/clock.hpp"

#include <gtest/gtest.h>
#include <time.h>

#include <chrono>
#include <cstdint>
#include <thread>
#include <type_traits>

namespace {

using rialtix::stats::elapsed_ns;
using rialtix::stats::MonotonicRawClock;

std::int64_t raw_ns() {
    timespec now{};
    ::clock_gettime(CLOCK_MONOTONIC_RAW, &now);
    return static_cast<std::int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
}

TEST(MonotonicRawClock, IsAChronoClockInNanoseconds) {
    static_assert(std::chrono::is_clock_v<MonotonicRawClock>);
    static_assert(MonotonicRawClock::is_steady);
    static_assert(std::is_same_v<MonotonicRawClock::duration, std::chrono::nanoseconds>);
    EXPECT_EQ(MonotonicRawClock::kName, "monotonic_raw");
}

TEST(MonotonicRawClock, ReadsClockMonotonicRaw) {
    const std::int64_t before = raw_ns();
    const std::int64_t now = MonotonicRawClock::now().time_since_epoch().count();
    const std::int64_t after = raw_ns();
    EXPECT_LE(before, now);
    EXPECT_LE(now, after);
}

TEST(MonotonicRawClock, NeverGoesBackwards) {
    auto previous = MonotonicRawClock::now();
    for (int i = 0; i < 100'000; ++i) {
        const auto now = MonotonicRawClock::now();
        ASSERT_GE(now, previous) << "read " << i;
        previous = now;
    }
}

TEST(MonotonicRawClock, MeasuresASleep) {
    const auto start = MonotonicRawClock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const std::uint64_t ns = elapsed_ns(start, MonotonicRawClock::now());
    // Loose bounds: sleep_for itself uses CLOCK_MONOTONIC, which may run fast or slow.
    EXPECT_GE(ns, 25'000'000u);
    EXPECT_LT(ns, 5'000'000'000u);
}

TEST(MonotonicRawClock, ElapsedIsZeroWhenReversed) {
    const auto t = MonotonicRawClock::now();
    EXPECT_EQ(elapsed_ns(t, t), 0u);
    EXPECT_EQ(elapsed_ns(t + std::chrono::nanoseconds(5), t), 0u);
    EXPECT_EQ(elapsed_ns(t, t + std::chrono::nanoseconds(5)), 5u);
}

}  // namespace
