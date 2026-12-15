// itch::parse_message, tested against literal bytes (DESIGN.md §8).
//
// Every message below is written out byte by byte from the spec's tables, with the offset of
// each field in a comment. The tests deliberately do not use itch/messages.hpp: an offset typed
// wrongly there would otherwise be repeated here and the test would still pass. Each field holds
// a distinct value, so swapped fields or a read one byte off give a different number.
//
// Each message is a std::vector of exactly its length, so under ASan (Debug presets) any read
// past the end of a message fails the test.

#include "itch/parser.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <initializer_list>
#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "event_recorder.hpp"

namespace rialtix::itch {

// Readable statuses in failure messages.
inline void PrintTo(ParseStatus status, std::ostream* os) {
    *os << to_string(status);
}

}  // namespace rialtix::itch

namespace {

namespace core = rialtix::core;
using rialtix::itch::parse_message;
using rialtix::itch::ParseStatus;
using rialtix::test::AnyEvent;
using rialtix::test::EventRecorder;
using Bytes = std::vector<std::byte>;
using Events = std::vector<AnyEvent>;

// Bytes from small integers and character literals.
Bytes bytes(std::initializer_list<int> values) {
    Bytes out;
    out.reserve(values.size());
    for (const int v : values) {
        out.push_back(static_cast<std::byte>(v));
    }
    return out;
}

struct Parsed {
    ParseStatus status;
    Events events;
};

Parsed parse(const Bytes& message) {
    EventRecorder sink;
    const ParseStatus status = parse_message(message, sink);
    return {status, std::move(sink.events)};
}

constexpr core::Symbol kAapl{{'A', 'A', 'P', 'L', ' ', ' ', ' ', ' '}};

// ---- The nine book messages, literal bytes ---------------------------------------------------

Bytes system_event() {  // S, 12 bytes
    return bytes({
        'S',                                 // @0  type
        0x00, 0x00,                          // @1  locate 0 (not about one stock)
        0x00, 0x00,                          // @3  tracking
        0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x00,  // @5  timestamp 09:30:00.000000000
        'Q',                                 // @11 event code: start of market hours
    });
}

Bytes stock_directory() {  // R, 39 bytes
    return bytes({
        'R',                                                // @0  type
        0x00, 0x2a,                                         // @1  locate 42
        0x00, 0x00,                                         // @3  tracking
        0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,                 // @5  timestamp 11,042,563,100,175
        'A',  'A',  'P',  'L',  ' ',  ' ',  ' ', ' ',       // @11 stock, space-padded
        'Q',  'N',                                          // @19 market category, financial status
        0x00, 0x00, 0x00, 0x64,                             // @21 round lot size 100
        'N',  'C',  'Z',  ' ',  'P',  'N',  ' ', '1', 'N',  // @25 flags (not decoded)
        0x00, 0x00, 0x00, 0x00,                             // @34 ETP leverage factor
        'N',                                                // @38 inverse indicator
    });
}

Bytes add_order() {  // A, 36 bytes
    return bytes({
        'A',                                             // @0  type
        0x00, 0x2a,                                      // @1  locate 42
        0x12, 0x34,                                      // @3  tracking (ignored)
        0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x01,              // @5  timestamp 34,200,000,000,001
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,  // @11 order ref
        'B',                                             // @19 side: buy
        0x00, 0x00, 0x01, 0x2c,                          // @20 shares 300
        'A',  'A',  'P',  'L',  ' ',  ' ',  ' ',  ' ',   // @24 stock (not decoded)
        0x00, 0x16, 0xe3, 0xc4,                          // @32 price 1,500,100 = $150.0100
    });
}

Bytes add_order_mpid() {  // F, 40 bytes
    return bytes({
        'F',                                             // @0  type
        0x02, 0x03,                                      // @1  locate 515
        0x00, 0x01,                                      // @3  tracking
        0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,              // @5  timestamp 46,364,913,118,767
        0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,  // @11 order ref
        'S',                                             // @19 side: sell
        0x00, 0x01, 0x86, 0xa0,                          // @20 shares 100,000
        'M',  'S',  'F',  'T',  ' ',  ' ',  ' ',  ' ',   // @24 stock (not decoded)
        0x00, 0x05, 0xb8, 0xd8,                          // @32 price 375,000 = $37.5000
        'N',  'I',  'T',  'E',                           // @36 attribution (dropped)
    });
}

Bytes order_executed() {  // E, 31 bytes
    return bytes({
        'E',                                             // @0  type
        0x00, 0x2a,                                      // @1  locate 42
        0x00, 0x02,                                      // @3  tracking
        0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x02,              // @5  timestamp
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,  // @11 order ref
        0x00, 0x00, 0x00, 0x64,                          // @19 executed shares 100
        0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,  // @23 match number (not decoded)
    });
}

Bytes order_executed_with_price() {  // C, 36 bytes
    return bytes({
        'C',                                             // @0  type
        0x00, 0x2a,                                      // @1  locate 42
        0x00, 0x03,                                      // @3  tracking
        0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x03,              // @5  timestamp
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,  // @11 order ref
        0x00, 0x00, 0x00, 0x32,                          // @19 executed shares 50
        0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,  // @23 match number (not decoded)
        'Y',                                             // @31 printable (not decoded)
        0x00, 0x16, 0xe3, 0xc5,                          // @32 execution price 1,500,101 (dropped)
    });
}

Bytes order_cancel() {  // X, 23 bytes
    return bytes({
        'X',                                             // @0  type
        0x00, 0x2a,                                      // @1  locate 42
        0x00, 0x04,                                      // @3  tracking
        0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x04,              // @5  timestamp
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,  // @11 order ref
        0x00, 0x00, 0x00, 0x19,                          // @19 cancelled shares 25
    });
}

Bytes order_delete() {  // D, 19 bytes
    return bytes({
        'D',                                             // @0  type
        0x00, 0x2a,                                      // @1  locate 42
        0x00, 0x05,                                      // @3  tracking
        0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x05,              // @5  timestamp
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,  // @11 order ref
    });
}

Bytes order_replace() {  // U, 35 bytes
    return bytes({
        'U',                                             // @0  type
        0x00, 0x2a,                                      // @1  locate 42
        0x00, 0x06,                                      // @3  tracking
        0x1f, 0x1a, 0xce, 0xd9, 0xf0, 0x06,              // @5  timestamp
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,  // @11 original order ref
        0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,  // @19 new order ref
        0x00, 0x00, 0x00, 0xc8,                          // @27 shares 200 (the new total)
        0x00, 0x16, 0xe4, 0xf0,                          // @31 price 1,500,400
    });
}

struct BookMessage {
    std::string name;
    Bytes bytes;
    std::size_t length;  // from the spec table, typed here independently
};

std::vector<BookMessage> book_messages() {
    return {
        {"S", system_event(), 12},   {"R", stock_directory(), 39},
        {"A", add_order(), 36},      {"F", add_order_mpid(), 40},
        {"E", order_executed(), 31}, {"C", order_executed_with_price(), 36},
        {"X", order_cancel(), 23},   {"D", order_delete(), 19},
        {"U", order_replace(), 35},
    };
}

// The counted-only types and their lengths, typed from the spec table (itch-notes §5).
const std::vector<std::pair<char, std::size_t>> kCountedOnly = {
    {'H', 25}, {'Y', 20}, {'L', 26}, {'V', 35}, {'W', 12}, {'K', 28}, {'J', 35},
    {'h', 21}, {'P', 44}, {'Q', 40}, {'B', 19}, {'I', 50}, {'N', 20}, {'O', 48},
};

// A message of the given type and length; the body bytes are arbitrary and non-zero.
Bytes filler_message(char type, std::size_t length) {
    Bytes out(length, std::byte{0x5a});
    out[0] = static_cast<std::byte>(type);
    return out;
}

// ---- Test literals are the right size --------------------------------------------------------

TEST(ParseMessage, LiteralMessagesHaveTheirSpecLength) {
    for (const BookMessage& m : book_messages()) {
        EXPECT_EQ(m.bytes.size(), m.length) << m.name;
    }
}

// ---- One test per book message ---------------------------------------------------------------

TEST(ParseMessage, SystemEventIsIgnored) {
    const Parsed got = parse(system_event());
    EXPECT_EQ(got.status, ParseStatus::Ignored);
    EXPECT_TRUE(got.events.empty());
}

TEST(ParseMessage, StockDirectory) {
    const Parsed got = parse(stock_directory());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events, (Events{core::InstrumentDirectory{
                              .instrument = 42, .symbol = kAapl, .ts = 0x0a0b0c0d0e0f}}));
}

TEST(ParseMessage, AddOrder) {
    const Parsed got = parse(add_order());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events, (Events{core::AddOrder{.instrument = 42,
                                                 .side = core::Side::Buy,
                                                 .price = 1'500'100,
                                                 .ts = 34'200'000'000'001,
                                                 .id = 0x0102030405060708,
                                                 .qty = 300}}));
}

TEST(ParseMessage, AddOrderWithMpidDropsAttribution) {
    const Parsed got = parse(add_order_mpid());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events, (Events{core::AddOrder{.instrument = 515,
                                                 .side = core::Side::Sell,
                                                 .price = 375'000,
                                                 .ts = 0x2a2b2c2d2e2f,
                                                 .id = 0x1112131415161718,
                                                 .qty = 100'000}}));
}

TEST(ParseMessage, OrderExecuted) {
    const Parsed got = parse(order_executed());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events,
              (Events{core::ExecuteOrder{
                  .instrument = 42, .ts = 0x1f1aced9f002, .id = 0x0102030405060708, .qty = 100}}));
}

// C becomes the same event as E: the execution price is a trade price, never a book price.
TEST(ParseMessage, OrderExecutedWithPriceDropsThePrice) {
    const Parsed got = parse(order_executed_with_price());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events,
              (Events{core::ExecuteOrder{
                  .instrument = 42, .ts = 0x1f1aced9f003, .id = 0x0102030405060708, .qty = 50}}));
}

TEST(ParseMessage, OrderCancel) {
    const Parsed got = parse(order_cancel());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events,
              (Events{core::CancelOrder{
                  .instrument = 42, .ts = 0x1f1aced9f004, .id = 0x0102030405060708, .qty = 25}}));
}

TEST(ParseMessage, OrderDelete) {
    const Parsed got = parse(order_delete());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events, (Events{core::DeleteOrder{
                              .instrument = 42, .ts = 0x1f1aced9f005, .id = 0x0102030405060708}}));
}

TEST(ParseMessage, OrderReplace) {
    const Parsed got = parse(order_replace());
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events, (Events{core::ReplaceOrder{.instrument = 42,
                                                     .price = 1'500'400,
                                                     .ts = 0x1f1aced9f006,
                                                     .old_id = 0x0102030405060708,
                                                     .new_id = 0x0807060504030201,
                                                     .qty = 200}}));
}

// Every field at its maximum: nothing is truncated or sign-extended on the way to the event.
TEST(ParseMessage, AddOrderWithMaximumValues) {
    const Bytes message = bytes({
        'A',                                             // @0  type
        0xff, 0xff,                                      // @1  locate 65,535
        0xff, 0xff,                                      // @3  tracking
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff,              // @5  timestamp 2^48 - 1
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,  // @11 order ref 2^64 - 1
        'S',                                             // @19 side: sell
        0xff, 0xff, 0xff, 0xff,                          // @20 shares 2^32 - 1
        'Z',  'Z',  'Z',  'Z',  'Z',  'Z',  'Z',  'Z',   // @24 stock
        0x77, 0x35, 0x94, 0x00,                          // @32 price 2,000,000,000 (spec maximum)
    });
    const Parsed got = parse(message);
    EXPECT_EQ(got.status, ParseStatus::Event);
    EXPECT_EQ(got.events, (Events{core::AddOrder{.instrument = 0xffff,
                                                 .side = core::Side::Sell,
                                                 .price = 2'000'000'000,
                                                 .ts = 0xffffffffffff,
                                                 .id = 0xffffffffffffffff,
                                                 .qty = 0xffffffff}}));
}

// ---- Counted-only types ----------------------------------------------------------------------

TEST(ParseMessage, CountedOnlyTypesAreIgnored) {
    for (const auto& [type, length] : kCountedOnly) {
        const Parsed got = parse(filler_message(type, length));
        EXPECT_EQ(got.status, ParseStatus::Ignored) << "type " << type;
        EXPECT_TRUE(got.events.empty()) << "type " << type;
    }
}

// ---- Error statuses: none of them reaches the sink -------------------------------------------

TEST(ParseMessage, EmptyFrame) {
    const Parsed got = parse(Bytes{});
    EXPECT_EQ(got.status, ParseStatus::Empty);
    EXPECT_TRUE(got.events.empty());
}

TEST(ParseMessage, UnknownTypes) {
    // 'T' was the seconds message of ITCH 4.1 and is not in 5.0; 'a' and 'Z' were never used.
    for (const int type : std::initializer_list<int>{'T', 'a', 'Z', 0x00, 0xff}) {
        for (const std::size_t length : {1u, 12u, 36u}) {
            const Parsed got = parse(filler_message(static_cast<char>(type), length));
            EXPECT_EQ(got.status, ParseStatus::UnknownType)
                << "type " << type << " length " << length;
            EXPECT_TRUE(got.events.empty());
        }
    }
}

TEST(ParseMessage, BookMessagesOneByteShortOrLongAreBadLength) {
    for (const BookMessage& m : book_messages()) {
        Bytes shorter = m.bytes;
        shorter.pop_back();
        Bytes longer = m.bytes;
        longer.push_back(std::byte{0x00});
        const Bytes type_only(m.bytes.begin(), m.bytes.begin() + 1);

        for (const Bytes& bad : {shorter, longer, type_only}) {
            const Parsed got = parse(bad);
            EXPECT_EQ(got.status, ParseStatus::BadLength) << m.name << " length " << bad.size();
            EXPECT_TRUE(got.events.empty()) << m.name;
        }
    }
}

TEST(ParseMessage, CountedOnlyTypesWithWrongLengthAreBadLength) {
    for (const auto& [type, length] : kCountedOnly) {
        EXPECT_EQ(parse(filler_message(type, length - 1)).status, ParseStatus::BadLength) << type;
        EXPECT_EQ(parse(filler_message(type, length + 1)).status, ParseStatus::BadLength) << type;
    }
}

TEST(ParseMessage, SideOtherThanBOrSIsBadField) {
    for (const int side : std::initializer_list<int>{'X', 'b', 's', ' ', 0x00}) {
        Bytes a = add_order();
        a[19] = static_cast<std::byte>(side);
        Bytes f = add_order_mpid();
        f[19] = static_cast<std::byte>(side);

        for (const Bytes* message : {&a, &f}) {
            const Parsed got = parse(*message);
            EXPECT_EQ(got.status, ParseStatus::BadField) << "side " << side;
            EXPECT_TRUE(got.events.empty());
        }
    }
}

// ---- Status names ----------------------------------------------------------------------------

TEST(ParseStatusNames, AreDistinct) {
    std::set<std::string> names;
    for (std::size_t i = 0; i < rialtix::itch::kParseStatusCount; ++i) {
        names.emplace(rialtix::itch::to_string(static_cast<ParseStatus>(i)));
    }
    EXPECT_EQ(names.size(), rialtix::itch::kParseStatusCount);
    EXPECT_EQ(names.count("?"), 0u);
}

}  // namespace
