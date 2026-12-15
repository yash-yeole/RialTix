#pragma once

// The clock that throughput timings use (docs/DESIGN.md §9.1).
//
// Why not std::chrono::steady_clock: on Linux it reads CLOCK_MONOTONIC, which the kernel scales
// by its tick and frequency adjustment (adjtimex). In the WSL guest this project is measured on,
// the tick was found set to 11000 µs instead of 10000, so CLOCK_MONOTONIC ran exactly 10% fast
// against the host (docs/environment.md, Clock). CLOCK_MONOTONIC_RAW is the same hardware
// counter (the TSC here) times its calibrated frequency, with no adjustment, and it agreed with
// the host. It is also served by the vDSO, so reading it costs about as much as steady_clock.
//
// Which clock times individual messages (latency, §9.3) is still decided by task 17.

#include <time.h>

#include <chrono>
#include <cstdint>
#include <string_view>

namespace rialtix::stats {

// A std::chrono clock over CLOCK_MONOTONIC_RAW.
struct MonotonicRawClock {
    using rep = std::int64_t;
    using period = std::nano;
    using duration = std::chrono::nanoseconds;
    using time_point = std::chrono::time_point<MonotonicRawClock>;
    static constexpr bool is_steady = true;

    // The name written into reports.
    static constexpr std::string_view kName = "monotonic_raw";

    static time_point now() noexcept {
        timespec now{};
        ::clock_gettime(CLOCK_MONOTONIC_RAW, &now);  // cannot fail for this clock id
        return time_point(duration(static_cast<rep>(now.tv_sec) * 1'000'000'000 + now.tv_nsec));
    }
};

static_assert(std::chrono::is_clock_v<MonotonicRawClock>);

// Nanoseconds from `from` to `to`; 0 if `to` is earlier (it never is for this clock).
inline std::uint64_t elapsed_ns(MonotonicRawClock::time_point from,
                                MonotonicRawClock::time_point to) noexcept {
    const auto ns = (to - from).count();
    return ns > 0 ? static_cast<std::uint64_t>(ns) : 0;
}

}  // namespace rialtix::stats
