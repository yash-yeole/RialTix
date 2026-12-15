// BookManager<Book>: routing by locate, the symbol table, counters per operation and result,
// locate 0, undefined instruments, repeated R, live/peak orders, crossed and locked books, the
// anomaly log and the digest. Scripted event streams; typed over every book version.

#include "book/book_manager.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "book/order_book_v1.hpp"
#include "book_test_util.hpp"
#include "core/event_sink.hpp"
#include "core/events.hpp"

namespace rialtix::book {

// Readable failure messages: only the non-zero counters.
inline void PrintTo(const BookCounters& c, std::ostream* os) {
    *os << "{";
    for (std::size_t op = 0; op < kOperationCount; ++op) {
        for (std::size_t r = 0; r < kBookResultCount; ++r) {
            if (c.results[op][r] != 0) {
                *os << to_string(static_cast<Operation>(op)) << "/"
                    << to_string(static_cast<BookResult>(r)) << "=" << c.results[op][r] << " ";
            }
        }
    }
    *os << "no_instrument=" << c.no_instrument << " undefined=" << c.undefined_instrument
        << " directories=" << c.directories << " repeats=" << c.directory_repeats
        << " changes=" << c.symbol_changes << " crossed=" << c.crossed << " locked=" << c.locked
        << "}";
}

}  // namespace rialtix::book

namespace {

namespace core = rialtix::core;
using core::Side;
using rialtix::book::BookCounters;
using rialtix::book::BookManager;
using rialtix::book::BookResult;
using rialtix::book::Operation;
using rialtix::book::OrderBookV1;
using rialtix::book::TopOfBook;
using rialtix::book_test::level;

static_assert(core::EventSink<BookManager<OrderBookV1>>);

// ---- Events ----------------------------------------------------------------------------------

core::Symbol symbol(std::string_view name) {
    core::Symbol s{};
    s.chars.fill(' ');
    std::copy(name.begin(), name.end(), s.chars.begin());
    return s;
}

core::InstrumentDirectory directory(core::InstrumentId loc, std::string_view name,
                                    core::Timestamp ts = 1) {
    return {.instrument = loc, .symbol = symbol(name), .ts = ts};
}

core::AddOrder add(core::InstrumentId loc, core::OrderId id, Side side, core::Price price,
                   core::Qty qty, core::Timestamp ts = 2) {
    return {.instrument = loc, .side = side, .price = price, .ts = ts, .id = id, .qty = qty};
}

core::ExecuteOrder execute(core::InstrumentId loc, core::OrderId id, core::Qty qty,
                           core::Timestamp ts = 3) {
    return {.instrument = loc, .ts = ts, .id = id, .qty = qty};
}

core::CancelOrder cancel(core::InstrumentId loc, core::OrderId id, core::Qty qty,
                         core::Timestamp ts = 4) {
    return {.instrument = loc, .ts = ts, .id = id, .qty = qty};
}

core::DeleteOrder delete_order(core::InstrumentId loc, core::OrderId id, core::Timestamp ts = 5) {
    return {.instrument = loc, .ts = ts, .id = id};
}

core::ReplaceOrder replace(core::InstrumentId loc, core::OrderId old_id, core::OrderId new_id,
                           core::Price price, core::Qty qty, core::Timestamp ts = 6) {
    return {.instrument = loc,
            .price = price,
            .ts = ts,
            .old_id = old_id,
            .new_id = new_id,
            .qty = qty};
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        out.push_back(line);
    }
    return out;
}

// ---- Fixture ---------------------------------------------------------------------------------

template <class Book>
class BookManagerTest : public ::testing::Test {
protected:
    using Manager = BookManager<Book>;

    void SetUp() override {
        log_ = std::tmpfile();
        ASSERT_NE(log_, nullptr);
    }
    void TearDown() override {
        if (log_ != nullptr) {
            std::fclose(log_);
        }
    }

    // Everything written to the anomaly log so far.
    std::string log_text() const {
        std::fflush(log_);
        std::rewind(log_);
        std::string out;
        char buffer[4096];
        for (std::size_t n; (n = std::fread(buffer, 1, sizeof buffer, log_)) > 0;) {
            out.append(buffer, n);
        }
        return out;
    }

    std::FILE* log_ = nullptr;
};

using Books = ::testing::Types<OrderBookV1>;
TYPED_TEST_SUITE(BookManagerTest, Books);

// ---- Routing and the symbol table ------------------------------------------------------------

TYPED_TEST(BookManagerTest, RoutesEachEventToItsLocatesBook) {
    typename TestFixture::Manager m(this->log_);
    m.on(directory(1, "AAPL"));
    m.on(directory(2, "MSFT"));
    m.on(add(1, 100, Side::Buy, 1'500'100, 50));
    m.on(add(2, 100, Side::Sell, 375'000, 70));  // same id in another book: independent

    EXPECT_EQ(m.book(1).top(), (TopOfBook{.bid = level(1'500'100, 50, 1), .ask = std::nullopt}));
    EXPECT_EQ(m.book(2).top(), (TopOfBook{.bid = std::nullopt, .ask = level(375'000, 70, 1)}));

    m.on(delete_order(1, 100));
    EXPECT_EQ(m.book(1).order_count(), 0u);
    EXPECT_EQ(m.book(2).order_count(), 1u);
    EXPECT_EQ(m.counters().result(Operation::Add, BookResult::Ok), 2u);
    EXPECT_EQ(m.counters().result(Operation::Delete, BookResult::Ok), 1u);
    EXPECT_EQ(m.counters().directories, 2u);
    EXPECT_EQ(this->log_text(), "");
}

TYPED_TEST(BookManagerTest, FindsInstrumentsBySymbol) {
    typename TestFixture::Manager m(this->log_);
    m.on(directory(1, "AAPL"));
    m.on(directory(1335, "CFG-D"));

    EXPECT_EQ(m.find("AAPL"), core::InstrumentId{1});
    EXPECT_EQ(m.find("CFG-D"), core::InstrumentId{1335});
    EXPECT_EQ(m.find("AAP"), std::nullopt);  // whole symbol only
    EXPECT_EQ(m.find("MSFT"), std::nullopt);
    EXPECT_EQ(m.find(""), std::nullopt);
    EXPECT_EQ(m.find("TOOLONGXX"), std::nullopt);

    EXPECT_EQ(m.symbol(1), symbol("AAPL"));
    EXPECT_EQ(m.symbol(2), std::nullopt);
}

// The 2019 file sends a second R for locate 1335 with the same symbol (itch-notes §10).
TYPED_TEST(BookManagerTest, RepeatedDirectoryWithTheSameSymbolIsANoOp) {
    typename TestFixture::Manager m(this->log_);
    m.on(directory(1335, "CFG-D"));
    m.on(add(1335, 7, Side::Buy, 100, 10));
    m.on(directory(1335, "CFG-D"));

    EXPECT_EQ(m.counters().directories, 1u);
    EXPECT_EQ(m.counters().directory_repeats, 1u);
    EXPECT_EQ(m.counters().symbol_changes, 0u);
    EXPECT_EQ(m.book(1335).order_count(), 1u);  // the book was not reset
    EXPECT_EQ(m.find("CFG-D"), core::InstrumentId{1335});
    EXPECT_EQ(this->log_text(), "");
}

TYPED_TEST(BookManagerTest, DirectoryWithANewSymbolIsCountedAndKeepsTheBook) {
    typename TestFixture::Manager m(this->log_);
    m.on(directory(1, "AAPL", 10));
    m.on(add(1, 7, Side::Buy, 100, 10));
    m.on(directory(1, "AAPX", 20));

    EXPECT_EQ(m.counters().symbol_changes, 1u);
    EXPECT_EQ(m.book(1).order_count(), 1u);
    EXPECT_EQ(m.symbol(1), symbol("AAPX"));
    EXPECT_EQ(m.find("AAPL"), std::nullopt);
    EXPECT_EQ(m.find("AAPX"), core::InstrumentId{1});
    EXPECT_EQ(this->log_text(),
              "anomaly SymbolChanged directory locate=1 ts=20 symbol=AAPX was=AAPL\n");
}

// ---- Locate 0 and undefined instruments ------------------------------------------------------

TYPED_TEST(BookManagerTest, LocateZeroIsSkippedAndCounted) {
    typename TestFixture::Manager m(this->log_);
    m.on(add(0, 7, Side::Buy, 100, 10));
    m.on(delete_order(0, 7));

    EXPECT_EQ(m.counters().no_instrument, 2u);
    EXPECT_EQ(m.book(0).order_count(), 0u);
    EXPECT_EQ(m.counters().result(Operation::Add, BookResult::Ok), 0u);
    EXPECT_EQ(m.counters().result(Operation::Delete, BookResult::UnknownOrder), 0u);
    EXPECT_EQ(m.live_orders(), 0u);
    EXPECT_EQ(lines(this->log_text()),
              (std::vector<std::string>{
                  "anomaly NoInstrument add locate=0 ts=2 id=7 price=100 qty=10",
                  "anomaly NoInstrument delete locate=0 ts=5 id=7",
              }));
}

TYPED_TEST(BookManagerTest, UndefinedInstrumentIsCountedButApplied) {
    typename TestFixture::Manager m(this->log_);
    m.on(add(5, 7, Side::Sell, 200, 30));

    EXPECT_EQ(m.counters().undefined_instrument, 1u);
    EXPECT_EQ(m.counters().result(Operation::Add, BookResult::Ok), 1u);
    EXPECT_EQ(m.book(5).order_count(), 1u);
    EXPECT_EQ(m.live_orders(), 1u);

    m.on(directory(5, "NEW"));
    m.on(delete_order(5, 7));
    EXPECT_EQ(m.counters().undefined_instrument, 1u);  // bound now
    EXPECT_EQ(m.counters().result(Operation::Delete, BookResult::Ok), 1u);
    EXPECT_EQ(lines(this->log_text()),
              (std::vector<std::string>{
                  "anomaly UndefinedInstrument add locate=5 ts=2 id=7 price=200 qty=30"}));
}

// ---- Counters --------------------------------------------------------------------------------

TYPED_TEST(BookManagerTest, CountsEveryResultPerOperation) {
    typename TestFixture::Manager m(nullptr);
    m.on(directory(1, "AAPL"));
    m.on(add(1, 1, Side::Buy, 100, 50));   // add      Ok
    m.on(add(1, 2, Side::Sell, 110, 40));  // add      Ok
    m.on(add(1, 1, Side::Buy, 100, 5));    // add      DuplicateOrder
    m.on(add(1, 3, Side::Buy, 100, 0));    // add      ZeroQuantity
    m.on(execute(1, 1, 20));               // execute  Ok (30 left)
    m.on(execute(1, 1, 31));               // execute  Overfill
    m.on(execute(1, 9, 5));                // execute  UnknownOrder
    m.on(execute(1, 1, 30));               // execute  Ok (filled: removed, no delete follows)
    m.on(cancel(1, 2, 0));                 // cancel   ZeroQuantity
    m.on(cancel(1, 2, 10));                // cancel   Ok (30 left)
    m.on(delete_order(1, 1));              // delete   UnknownOrder (already filled)
    m.on(replace(1, 2, 4, 111, 25));       // replace  Ok (4 is a sell, side from 2)
    m.on(replace(1, 2, 5, 111, 25));       // replace  UnknownOrder (2 is gone)
    m.on(add(1, 6, Side::Buy, 99, 10));    // add      Ok
    m.on(replace(1, 4, 6, 112, 5));        // replace  DuplicateOrder (6 is live)
    m.on(replace(1, 4, 7, 112, 0));        // replace  ZeroQuantity
    m.on(delete_order(1, 4));              // delete   Ok

    BookCounters expected;
    const auto set = [&expected](Operation op, BookResult r, std::uint64_t n) {
        expected.results[static_cast<std::size_t>(op)][static_cast<std::size_t>(r)] = n;
    };
    set(Operation::Add, BookResult::Ok, 3);
    set(Operation::Add, BookResult::DuplicateOrder, 1);
    set(Operation::Add, BookResult::ZeroQuantity, 1);
    set(Operation::Execute, BookResult::Ok, 2);
    set(Operation::Execute, BookResult::Overfill, 1);
    set(Operation::Execute, BookResult::UnknownOrder, 1);
    set(Operation::Cancel, BookResult::Ok, 1);
    set(Operation::Cancel, BookResult::ZeroQuantity, 1);
    set(Operation::Delete, BookResult::Ok, 1);
    set(Operation::Delete, BookResult::UnknownOrder, 1);
    set(Operation::Replace, BookResult::Ok, 1);
    set(Operation::Replace, BookResult::UnknownOrder, 1);
    set(Operation::Replace, BookResult::DuplicateOrder, 1);
    set(Operation::Replace, BookResult::ZeroQuantity, 1);
    expected.directories = 1;

    EXPECT_EQ(m.counters(), expected);
    EXPECT_EQ(m.book(1).top(), (TopOfBook{.bid = level(99, 10, 1), .ask = std::nullopt}));
    EXPECT_EQ(m.live_orders(), 1u);
}

TYPED_TEST(BookManagerTest, TracksLiveAndPeakOrders) {
    typename TestFixture::Manager m(nullptr);
    m.on(directory(1, "AAPL"));
    m.on(directory(2, "MSFT"));
    m.on(add(1, 1, Side::Buy, 100, 10));
    m.on(add(1, 2, Side::Buy, 101, 10));
    m.on(add(2, 1, Side::Sell, 200, 10));
    EXPECT_EQ(m.live_orders(), 3u);

    m.on(execute(1, 1, 4));  // partial: still live
    EXPECT_EQ(m.live_orders(), 3u);
    m.on(execute(1, 1, 6));  // filled: gone
    m.on(cancel(2, 1, 10));  // fully cancelled: gone
    EXPECT_EQ(m.live_orders(), 1u);
    m.on(replace(1, 2, 3, 102, 5));  // one out, one in
    EXPECT_EQ(m.live_orders(), 1u);
    m.on(add(1, 4, Side::Buy, 99, 1));
    m.on(add(1, 4, Side::Buy, 99, 1));  // duplicate: rejected, no change

    EXPECT_EQ(m.live_orders(), 2u);
    EXPECT_EQ(m.peak_live_orders(), 3u);
    EXPECT_EQ(m.live_orders(), m.book(1).order_count() + m.book(2).order_count());
}

TYPED_TEST(BookManagerTest, CountsCrossedAndLockedBooksWithoutPreventingThem) {
    typename TestFixture::Manager m(this->log_);
    m.on(directory(1, "AAPL"));
    m.on(add(1, 1, Side::Buy, 100, 10));
    m.on(add(1, 2, Side::Sell, 102, 10));
    EXPECT_EQ(m.counters().locked + m.counters().crossed, 0u);

    m.on(add(1, 3, Side::Buy, 102, 5));  // bid 102 == ask 102
    EXPECT_EQ(m.counters().locked, 1u);
    m.on(add(1, 4, Side::Buy, 103, 5));  // bid 103 > ask 102
    EXPECT_EQ(m.counters().crossed, 1u);
    m.on(replace(1, 2, 5, 101, 10, 7));  // ask moves to 101: still crossed
    EXPECT_EQ(m.counters().crossed, 2u);
    EXPECT_EQ(m.book(1).order_count(), 4u);  // counted, never prevented

    m.on(delete_order(1, 4));  // removals are not checked
    m.on(delete_order(1, 3));
    EXPECT_EQ(m.counters().crossed, 2u);
    EXPECT_EQ(m.counters().locked, 1u);
    EXPECT_EQ(lines(this->log_text()),
              (std::vector<std::string>{
                  "anomaly Locked add locate=1 ts=2 id=3 price=102 qty=5 bid=102 ask=102",
                  "anomaly Crossed add locate=1 ts=2 id=4 price=103 qty=5 bid=103 ask=102",
                  "anomaly Crossed replace locate=1 ts=7 id=2 new_id=5 price=101 qty=10 bid=103 "
                  "ask=101",
              }));
}

// ---- Anomaly log -----------------------------------------------------------------------------

TYPED_TEST(BookManagerTest, LogsOnlyTheFirstAnomaliesOfEachKind) {
    typename TestFixture::Manager m(this->log_, 2);
    m.on(directory(1, "AAPL"));
    for (core::OrderId id = 1; id <= 5; ++id) {
        m.on(delete_order(1, id, id * 10));  // 5 x UnknownOrder
    }
    m.on(add(1, 7, Side::Buy, 100, 10));
    m.on(add(1, 7, Side::Buy, 100, 10, 99));  // DuplicateOrder: its own limit

    EXPECT_EQ(m.counters().result(Operation::Delete, BookResult::UnknownOrder), 5u);
    EXPECT_EQ(lines(this->log_text()),
              (std::vector<std::string>{
                  "anomaly UnknownOrder delete locate=1 ts=10 id=1",
                  "anomaly UnknownOrder delete locate=1 ts=20 id=2",
                  "anomaly UnknownOrder: further reports suppressed after 2",
                  "anomaly DuplicateOrder add locate=1 ts=99 id=7 price=100 qty=10",
              }));
}

TYPED_TEST(BookManagerTest, NullLogStillCounts) {
    typename TestFixture::Manager m(nullptr);
    m.on(add(0, 1, Side::Buy, 100, 10));
    m.on(add(3, 1, Side::Buy, 100, 10));
    m.on(delete_order(3, 2));

    EXPECT_EQ(m.counters().no_instrument, 1u);
    EXPECT_EQ(m.counters().undefined_instrument, 2u);
    EXPECT_EQ(m.counters().result(Operation::Delete, BookResult::UnknownOrder), 1u);
}

// ---- Digest ----------------------------------------------------------------------------------

TYPED_TEST(BookManagerTest, DigestReflectsStateNotHistory) {
    typename TestFixture::Manager empty(nullptr);
    typename TestFixture::Manager a(nullptr);
    typename TestFixture::Manager b(nullptr);
    typename TestFixture::Manager elsewhere(nullptr);
    EXPECT_EQ(a.digest(), empty.digest());

    // a and b reach the same depth by different paths.
    a.on(add(1, 1, Side::Buy, 100, 30));
    a.on(add(1, 2, Side::Sell, 105, 10));
    b.on(add(1, 1, Side::Buy, 100, 50));
    b.on(cancel(1, 1, 20));
    b.on(add(1, 9, Side::Sell, 104, 10));
    b.on(replace(1, 9, 2, 105, 10));
    EXPECT_EQ(a.digest(), b.digest());
    EXPECT_NE(a.digest(), empty.digest());

    // The same orders on another locate are a different state.
    elsewhere.on(add(2, 1, Side::Buy, 100, 30));
    elsewhere.on(add(2, 2, Side::Sell, 105, 10));
    EXPECT_NE(a.digest(), elsewhere.digest());

    const auto before = a.digest();
    a.on(add(1, 3, Side::Buy, 100, 1));  // one more share at the same level
    EXPECT_NE(a.digest(), before);

    a.on(delete_order(1, 1));
    a.on(delete_order(1, 2));
    a.on(delete_order(1, 3));
    EXPECT_EQ(a.digest(), empty.digest());
}

// More levels than digest()'s first buffer (1024): a difference deep in the book still counts.
TYPED_TEST(BookManagerTest, DigestCoversDeepBooks) {
    typename TestFixture::Manager x(nullptr);
    typename TestFixture::Manager y(nullptr);
    for (core::Price price = 1; price <= 3000; ++price) {
        x.on(add(1, price, Side::Buy, price, 1));
        const core::Qty qty = price == 1000 ? 2 : 1;  // price 1000 is level 2,001 from the top
        y.on(add(1, price, Side::Buy, price, qty));
    }
    EXPECT_NE(x.digest(), y.digest());
    y.on(cancel(1, 1000, 1));
    EXPECT_EQ(x.digest(), y.digest());
}

}  // namespace
