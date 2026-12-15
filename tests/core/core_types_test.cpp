#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <string>

#include "book/order_book.hpp"
#include "core/event_sink.hpp"
#include "core/events.hpp"
#include "core/types.hpp"

namespace {

namespace core = rialtix::core;
namespace book = rialtix::book;

// ---- EventSink -------------------------------------------------------------------------------

// Records the last event of each kind it receives, and how many it received in total.
struct RecordingSink {
    core::InstrumentDirectory directory{};
    core::AddOrder add{};
    core::ExecuteOrder execute{};
    core::CancelOrder cancel{};
    core::DeleteOrder del{};
    core::ReplaceOrder replace{};
    int calls = 0;

    void on(const core::InstrumentDirectory& e) {
        directory = e;
        ++calls;
    }
    void on(const core::AddOrder& e) {
        add = e;
        ++calls;
    }
    void on(const core::ExecuteOrder& e) {
        execute = e;
        ++calls;
    }
    void on(const core::CancelOrder& e) {
        cancel = e;
        ++calls;
    }
    void on(const core::DeleteOrder& e) {
        del = e;
        ++calls;
    }
    void on(const core::ReplaceOrder& e) {
        replace = e;
        ++calls;
    }
};

// Handles every event except ReplaceOrder.
struct SinkWithoutReplace {
    void on(const core::InstrumentDirectory&) {}
    void on(const core::AddOrder&) {}
    void on(const core::ExecuteOrder&) {}
    void on(const core::CancelOrder&) {}
    void on(const core::DeleteOrder&) {}
};

static_assert(core::EventSink<RecordingSink>);
static_assert(!core::EventSink<SinkWithoutReplace>);
static_assert(!core::EventSink<int>);

// ---- OrderBook -------------------------------------------------------------------------------

// Has the full interface and does nothing: proves the concept accepts a conforming type.
struct StubBook {
    book::BookResult add(core::OrderId, core::Side, core::Price, core::Qty) { return {}; }
    book::BookResult execute(core::OrderId, core::Qty) { return {}; }
    book::BookResult cancel(core::OrderId, core::Qty) { return {}; }
    book::BookResult remove(core::OrderId) { return {}; }
    book::BookResult replace(core::OrderId, core::OrderId, core::Price, core::Qty) { return {}; }
    book::TopOfBook top() const { return {}; }
    std::size_t depth(core::Side, std::span<book::LevelView>) const { return 0; }
    std::size_t order_count() const { return 0; }
    std::string check_invariants() const { return {}; }
};

// Same, but top() is not const: a query must be callable on a const book.
struct BookWithMutableTop {
    book::BookResult add(core::OrderId, core::Side, core::Price, core::Qty) { return {}; }
    book::BookResult execute(core::OrderId, core::Qty) { return {}; }
    book::BookResult cancel(core::OrderId, core::Qty) { return {}; }
    book::BookResult remove(core::OrderId) { return {}; }
    book::BookResult replace(core::OrderId, core::OrderId, core::Price, core::Qty) { return {}; }
    book::TopOfBook top() { return {}; }
    std::size_t depth(core::Side, std::span<book::LevelView>) const { return 0; }
    std::size_t order_count() const { return 0; }
    std::string check_invariants() const { return {}; }
};

static_assert(book::OrderBook<StubBook>);
static_assert(!book::OrderBook<BookWithMutableTop>);
static_assert(!book::OrderBook<int>);

// ---- Runtime behaviour -----------------------------------------------------------------------

core::Symbol symbol(const char (&text)[9]) {
    core::Symbol s{};
    for (std::size_t i = 0; i < 8; ++i) {
        s.chars[i] = text[i];
    }
    return s;
}

TEST(CoreEvents, EqualityComparesEveryField) {
    const core::AddOrder a{.instrument = 13,
                           .side = core::Side::Sell,
                           .price = 1'234'500,
                           .ts = 34'200'000'000'000,
                           .id = 42,
                           .qty = 100};
    core::AddOrder b = a;
    EXPECT_EQ(a, b);

    b.side = core::Side::Buy;
    EXPECT_NE(a, b);

    b = a;
    b.qty = 101;
    EXPECT_NE(a, b);
}

TEST(CoreEvents, SymbolKeepsPaddingSpaces) {
    EXPECT_EQ(symbol("AAPL    "), symbol("AAPL    "));
    EXPECT_NE(symbol("AAPL    "), symbol("AAPLX   "));
}

TEST(CoreEvents, SinkReceivesEachEventByType) {
    RecordingSink sink;
    const core::ReplaceOrder replace{
        .instrument = 7, .price = 99, .ts = 5, .old_id = 1, .new_id = 2, .qty = 300};
    const core::DeleteOrder del{.instrument = 7, .ts = 6, .id = 2};

    sink.on(replace);
    sink.on(del);

    EXPECT_EQ(sink.replace, replace);
    EXPECT_EQ(sink.del, del);
    EXPECT_EQ(sink.calls, 2);
}

TEST(BookTypes, TopOfBookComparesBothSides) {
    const book::TopOfBook empty{};
    const book::TopOfBook bid_only{.bid = book::LevelView{.price = 100, .qty = 5, .orders = 1},
                                   .ask = std::nullopt};
    EXPECT_EQ(empty, book::TopOfBook{});
    EXPECT_NE(empty, bid_only);
    EXPECT_FALSE(empty.bid.has_value());
}

}  // namespace
