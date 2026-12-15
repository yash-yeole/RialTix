#pragma once

// ITCH 5.0 message layouts: the constants behind docs/itch-notes.md §3-§5. Only the fields the
// engine decodes have offsets here. Every value was checked against Nasdaq's specification
// (revision 2023-04-28); the tables in itch-notes.md are the readable reference.
//
// The parser tests do NOT use these constants: they spell out every message byte by byte, so a
// wrong offset here cannot be repeated in the tests and pass unnoticed (DESIGN.md §7).

#include <array>
#include <cstddef>
#include <cstdint>

namespace rialtix::itch::spec {

// ---- Common header (itch-notes §3) ---------------------------------------------------------

inline constexpr std::size_t kTypeOffset = 0;
inline constexpr std::size_t kLocateOffset = 1;    // 2 bytes
inline constexpr std::size_t kTrackingOffset = 3;  // 2 bytes, not decoded
inline constexpr std::size_t kTimestampOffset = 5;
inline constexpr std::size_t kTimestampSize = 6;
inline constexpr std::size_t kHeaderSize = 11;

// ---- Messages that build the book (itch-notes §4) --------------------------------------------
// Each struct gives the type byte, the fixed length, and the offset of every decoded field.

struct SystemEvent {
    static constexpr char kType = 'S';
    static constexpr std::size_t kLength = 12;
    static constexpr std::size_t kEventCode = 11;  // 1 byte: O S Q M E C
};

struct StockDirectory {
    static constexpr char kType = 'R';
    static constexpr std::size_t kLength = 39;
    static constexpr std::size_t kStock = 11;  // 8 bytes; @19 to @38 are not decoded
};

struct AddOrder {
    static constexpr char kType = 'A';
    static constexpr std::size_t kLength = 36;
    static constexpr std::size_t kOrderRef = 11;  // 8 bytes
    static constexpr std::size_t kSide = 19;      // 1 byte: 'B' or 'S'
    static constexpr std::size_t kShares = 20;    // 4 bytes
    static constexpr std::size_t kStock = 24;     // 8 bytes, not decoded
    static constexpr std::size_t kPrice = 32;     // 4 bytes
};

struct AddOrderMpid {
    static constexpr char kType = 'F';
    static constexpr std::size_t kLength = 40;
    static constexpr std::size_t kOrderRef = 11;
    static constexpr std::size_t kSide = 19;
    static constexpr std::size_t kShares = 20;
    static constexpr std::size_t kStock = 24;
    static constexpr std::size_t kPrice = 32;
    static constexpr std::size_t kAttribution = 36;  // 4 bytes, dropped
};

struct OrderExecuted {
    static constexpr char kType = 'E';
    static constexpr std::size_t kLength = 31;
    static constexpr std::size_t kOrderRef = 11;     // 8 bytes
    static constexpr std::size_t kExecuted = 19;     // 4 bytes
    static constexpr std::size_t kMatchNumber = 23;  // 8 bytes, not decoded
};

struct OrderExecutedWithPrice {
    static constexpr char kType = 'C';
    static constexpr std::size_t kLength = 36;
    static constexpr std::size_t kOrderRef = 11;
    static constexpr std::size_t kExecuted = 19;
    static constexpr std::size_t kMatchNumber = 23;
    static constexpr std::size_t kPrintable = 31;       // 1 byte, not decoded
    static constexpr std::size_t kExecutionPrice = 32;  // 4 bytes, not decoded
};

struct OrderCancel {
    static constexpr char kType = 'X';
    static constexpr std::size_t kLength = 23;
    static constexpr std::size_t kOrderRef = 11;   // 8 bytes
    static constexpr std::size_t kCancelled = 19;  // 4 bytes
};

struct OrderDelete {
    static constexpr char kType = 'D';
    static constexpr std::size_t kLength = 19;
    static constexpr std::size_t kOrderRef = 11;  // 8 bytes
};

struct OrderReplace {
    static constexpr char kType = 'U';
    static constexpr std::size_t kLength = 35;
    static constexpr std::size_t kOriginalRef = 11;  // 8 bytes
    static constexpr std::size_t kNewRef = 19;       // 8 bytes
    static constexpr std::size_t kShares = 27;       // 4 bytes
    static constexpr std::size_t kPrice = 31;        // 4 bytes
};

// ---- Messages that are counted only (itch-notes §5) ------------------------------------------

struct TypeLength {
    char type;
    std::size_t length;
};

inline constexpr std::array<TypeLength, 14> kCountedOnly = {{
    {'H', 25},  // Stock Trading Action
    {'Y', 20},  // Reg SHO Restriction
    {'L', 26},  // Market Participant Position
    {'V', 35},  // MWCB Decline Level
    {'W', 12},  // MWCB Status
    {'K', 28},  // IPO Quoting Period Update
    {'J', 35},  // LULD Auction Collar
    {'h', 21},  // Operational Halt
    {'P', 44},  // Trade (non-cross)
    {'Q', 40},  // Cross Trade
    {'B', 19},  // Broken Trade
    {'I', 50},  // NOII
    {'N', 20},  // Retail Interest (RPII)
    {'O', 48},  // Direct Listing with Capital Raise (2023; never in the 2019 file)
}};

// ---- Length by type byte ---------------------------------------------------------------------

// Fixed length of each of the 23 message types, indexed by type byte; 0 = not an ITCH 5.0 type.
// Every length fits in a byte (the longest is I, 50).
inline constexpr std::array<std::uint8_t, 256> kLengthByType = [] {
    std::array<std::uint8_t, 256> table{};
    const auto set = [&table](char type, std::size_t length) {
        table[static_cast<unsigned char>(type)] = static_cast<std::uint8_t>(length);
    };
    set(SystemEvent::kType, SystemEvent::kLength);
    set(StockDirectory::kType, StockDirectory::kLength);
    set(AddOrder::kType, AddOrder::kLength);
    set(AddOrderMpid::kType, AddOrderMpid::kLength);
    set(OrderExecuted::kType, OrderExecuted::kLength);
    set(OrderExecutedWithPrice::kType, OrderExecutedWithPrice::kLength);
    set(OrderCancel::kType, OrderCancel::kLength);
    set(OrderDelete::kType, OrderDelete::kLength);
    set(OrderReplace::kType, OrderReplace::kLength);
    for (const TypeLength& entry : kCountedOnly) {
        set(entry.type, entry.length);
    }
    return table;
}();

// The fixed length of a message type, or 0 if `type` is not an ITCH 5.0 message type.
[[nodiscard]] constexpr std::size_t message_length(char type) noexcept {
    return kLengthByType[static_cast<unsigned char>(type)];
}

// ---- Self-checks -----------------------------------------------------------------------------

// 23 distinct types: no two entries above share a type byte.
static_assert([] {
    int types = 0;
    for (const std::uint8_t length : kLengthByType) {
        types += length != 0 ? 1 : 0;
    }
    return types == 23;
}());

// The last field of each fully described layout ends exactly at the message length.
static_assert(SystemEvent::kEventCode + 1 == SystemEvent::kLength);
static_assert(AddOrder::kPrice + 4 == AddOrder::kLength);
static_assert(AddOrderMpid::kAttribution + 4 == AddOrderMpid::kLength);
static_assert(OrderExecuted::kMatchNumber + 8 == OrderExecuted::kLength);
static_assert(OrderExecutedWithPrice::kExecutionPrice + 4 == OrderExecutedWithPrice::kLength);
static_assert(OrderCancel::kCancelled + 4 == OrderCancel::kLength);
static_assert(OrderDelete::kOrderRef + 8 == OrderDelete::kLength);
static_assert(OrderReplace::kPrice + 4 == OrderReplace::kLength);

// The parser decodes F with A's offsets and C with E's: they must agree.
static_assert(AddOrderMpid::kOrderRef == AddOrder::kOrderRef &&
              AddOrderMpid::kSide == AddOrder::kSide &&
              AddOrderMpid::kShares == AddOrder::kShares &&
              AddOrderMpid::kPrice == AddOrder::kPrice);
static_assert(OrderExecutedWithPrice::kOrderRef == OrderExecuted::kOrderRef &&
              OrderExecutedWithPrice::kExecuted == OrderExecuted::kExecuted);

}  // namespace rialtix::itch::spec
