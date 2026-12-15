#pragma once

// Exchange-agnostic vocabulary types (docs/DESIGN.md §3). Nothing here knows about ITCH:
// an adapter for any venue converts its own fields into these.
//
// Headers spell out std:: (no `using namespace std;`): a header is pasted into every file
// that includes it, so a using-directive here would leak into the whole project.

#include <array>
#include <cstdint>

namespace rialtix::core {

// Integer price in the source's smallest tick. ITCH Price(4) has 4 implied decimals and peaks
// at 2,000,000,000, so uint32 covers it. Other venues scale into this or reject the value.
using Price = std::uint32_t;

// Shares, or integer lots for other asset classes. 64-bit from day 1 so that crypto sizes
// scaled to 1e-8 fit later (DESIGN.md §P.2). Costs no space: the structs pad to 8 anyway.
using Qty = std::uint64_t;

// Sum of quantities resting at one price level; can exceed 2^32 even when each order fits.
using QtyTotal = std::uint64_t;

// Order reference, unique for the trading day within one source.
using OrderId = std::uint64_t;

// Per-day instrument index. ITCH stock locate is 2 bytes, so a book array of 65,536 entries
// covers every value without a bounds check.
using InstrumentId = std::uint16_t;

// Source-defined time; for ITCH, nanoseconds since midnight.
using Timestamp = std::uint64_t;

enum class Side : std::uint8_t { Buy, Sell };

// Instrument symbol, stored exactly as the source sends it (ITCH: right-padded with spaces).
struct Symbol {
    std::array<char, 8> chars;

    bool operator==(const Symbol&) const = default;
};

static_assert(sizeof(Side) == 1);
static_assert(sizeof(Symbol) == 8);

}  // namespace rialtix::core
