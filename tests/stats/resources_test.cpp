// stats::peak_rss_bytes: in bytes (Linux reports kilobytes), and never falls.

#include "stats/resources.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using rialtix::stats::peak_rss_bytes;

TEST(Resources, PeakRssIsInBytesAndNeverFalls) {
    const std::uint64_t before = peak_rss_bytes();
    // Any running test binary uses more than 1 MiB; a value in kilobytes would be far below.
    EXPECT_GT(before, std::uint64_t{1} << 20);

    std::vector<unsigned char> block(std::size_t{16} << 20, 1);
    volatile unsigned char sink = block[block.size() / 2];
    static_cast<void>(sink);

    EXPECT_GE(peak_rss_bytes(), before);
}

}  // namespace
