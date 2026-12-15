// io::page_cache_residency: sizes for regular files, nullopt for everything else. Whether a
// page is resident is up to the kernel, so only the bounds are checked.

#include "io/page_cache.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

#include "test_files.hpp"

namespace {

using rialtix::io::page_cache_residency;
using rialtix::test::Pipe;
using rialtix::test::TempFile;

TEST(PageCache, RegularFileReportsItsSize) {
    const std::vector<std::byte> contents(3 * 4096 + 100, std::byte{0x5a});
    TempFile file(contents);

    const auto residency = page_cache_residency(file.path());

    ASSERT_TRUE(residency.has_value());
    EXPECT_EQ(residency->file_bytes, contents.size());
    EXPECT_LE(residency->resident_bytes, contents.size());
}

TEST(PageCache, EmptyFileIsZeroOfZero) {
    TempFile file(std::span<const std::byte>{});
    const auto residency = page_cache_residency(file.path());
    ASSERT_TRUE(residency.has_value());
    EXPECT_EQ(residency->file_bytes, 0u);
    EXPECT_EQ(residency->resident_bytes, 0u);
}

TEST(PageCache, NotARegularFileIsUnknown) {
    EXPECT_FALSE(page_cache_residency("-").has_value());
    EXPECT_FALSE(page_cache_residency(std::filesystem::temp_directory_path()).has_value());
    EXPECT_FALSE(
        page_cache_residency(std::filesystem::temp_directory_path() / "rialtix_no_such_file.itch")
            .has_value());
    const Pipe pipe;
    EXPECT_FALSE(page_cache_residency(pipe.read_path()).has_value());
}

}  // namespace
