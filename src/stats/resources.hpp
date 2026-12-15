#pragma once

// Process resource figures for run reports (docs/DESIGN.md §9.1: peak RSS on every run).

#include <cstdint>

namespace rialtix::stats {

// The most physical memory this process has used so far (getrusage ru_maxrss), in bytes.
std::uint64_t peak_rss_bytes() noexcept;

}  // namespace rialtix::stats
