// load_be<T, N>: big-endian loads. Byte patterns with a distinct value per byte (01 02 03 ...)
// catch any byte-order or offset mistake, because no two bytes can be confused.

#include "core/endian.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace {

using rialtix::core::load_be;

// Builds a byte array from small integers: bytes({0x01, 0x02}).
template <std::size_t N>
constexpr std::array<std::byte, N> bytes(const std::uint8_t (&values)[N]) {
    std::array<std::byte, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        out[i] = std::byte{values[i]};
    }
    return out;
}

constexpr auto kPattern = bytes({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});

// Evaluated by the compiler: load_be is usable in constant expressions.
static_assert(load_be<std::uint16_t>(kPattern.data()) == 0x0102);
static_assert(load_be<std::uint32_t>(kPattern.data()) == 0x01020304);
static_assert(load_be<std::uint64_t>(kPattern.data()) == 0x0102030405060708);
static_assert(load_be<std::uint64_t, 6>(kPattern.data()) == 0x010203040506);

TEST(LoadBe, BytePatternsGiveMostSignificantByteFirst) {
    EXPECT_EQ(load_be<std::uint8_t>(kPattern.data()), 0x01u);
    EXPECT_EQ(load_be<std::uint16_t>(kPattern.data()), 0x0102u);
    EXPECT_EQ(load_be<std::uint32_t>(kPattern.data()), 0x01020304u);
    EXPECT_EQ(load_be<std::uint64_t>(kPattern.data()), 0x0102030405060708u);
}

// ITCH timestamps are 6 bytes: only those bytes are read, and the top two bytes of the
// uint64_t are zero.
TEST(LoadBe, SixByteTimestamp) {
    EXPECT_EQ((load_be<std::uint64_t, 6>(kPattern.data())), 0x010203040506u);

    // 09:30:00.000000000 = 34,200,000,000,000 ns since midnight.
    constexpr auto market_open = bytes({0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x00});
    EXPECT_EQ((load_be<std::uint64_t, 6>(market_open.data())), 34'200'000'000'000u);
}

// Every byte 0xFF gives the type's maximum: nothing is lost or sign-extended.
TEST(LoadBe, AllOnesGiveMaximumValue) {
    constexpr auto ones = bytes({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff});
    EXPECT_EQ(load_be<std::uint16_t>(ones.data()), 0xffffu);
    EXPECT_EQ(load_be<std::uint32_t>(ones.data()), 0xffffffffu);
    EXPECT_EQ(load_be<std::uint64_t>(ones.data()), 0xffffffffffffffffu);
    EXPECT_EQ((load_be<std::uint64_t, 6>(ones.data())), 0xffffffffffffu);
}

// A set top bit is a large unsigned value, never a negative one.
TEST(LoadBe, HighBitIsNotSignExtended) {
    constexpr auto high = bytes({0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
    EXPECT_EQ(load_be<std::uint16_t>(high.data()), 0x8000u);
    EXPECT_EQ(load_be<std::uint32_t>(high.data()), 0x80000000u);
    EXPECT_EQ(load_be<std::uint64_t>(high.data()), 0x8000000000000000u);
    EXPECT_EQ((load_be<std::uint64_t, 6>(high.data())), 0x800000000000u);
}

// ITCH fields sit at odd offsets (e.g. stock locate at 1, shares at 20 in an Add Order).
// Reading from every offset must work; UBSan would flag a misaligned integer access.
TEST(LoadBe, ReadsAtUnalignedOffsets) {
    constexpr auto buffer = bytes({0xaa, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
                                   0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10});
    for (std::size_t offset = 1; offset <= 8; ++offset) {
        const auto first = static_cast<std::uint64_t>(offset);  // byte value at `offset`
        std::uint64_t expected = 0;
        for (std::uint64_t k = 0; k < 8; ++k) {
            expected = (expected << 8) | (first + k);
        }
        EXPECT_EQ(load_be<std::uint64_t>(buffer.data() + offset), expected) << "offset " << offset;
    }
    EXPECT_EQ(load_be<std::uint16_t>(buffer.data() + 1), 0x0102u);
    EXPECT_EQ(load_be<std::uint32_t>(buffer.data() + 3), 0x03040506u);
}

// A Price(4) field as ITCH sends it: $150.0100 is the integer 1,500,100.
TEST(LoadBe, PriceField) {
    constexpr auto price = bytes({0x00, 0x16, 0xe3, 0xc4});
    EXPECT_EQ(load_be<std::uint32_t>(price.data()), 1'500'100u);
}

}  // namespace
