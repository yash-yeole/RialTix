// Proves that OrderBookV1::check_invariants() actually detects a broken book. Every other test
// expects it to return "", which a checker that never complains would also satisfy. Here each
// test builds a valid book, breaks exactly one internal rule, and expects a specific message.
//
// Only check_invariants() runs after the corruption: any book operation would trip the Debug
// per-level check and abort, which is also correct, but not what these tests measure.

#include <gtest/gtest.h>

#include <string>
#include <type_traits>

#include "book/order_book_v1.hpp"

// A copy would hold iterators into the original's queues, so copying must not compile.
static_assert(!std::is_copy_constructible_v<rialtix::book::OrderBookV1>);
static_assert(!std::is_copy_assignable_v<rialtix::book::OrderBookV1>);
static_assert(std::is_nothrow_move_constructible_v<rialtix::book::OrderBookV1>);

namespace rialtix::book {

// The test-only friend declared in OrderBookV1.
struct OrderBookV1Corruptor {
    static auto& levels(OrderBookV1& book, Side side) { return book.levels(side); }
    static auto& index(OrderBookV1& book) { return book.orders_; }
};

}  // namespace rialtix::book

namespace {

using rialtix::book::BookResult;
using rialtix::book::OrderBookV1;
using rialtix::book::OrderBookV1Corruptor;
using rialtix::core::Side;

// Two bids at 100 (ids 1 and 2) and one ask at 101 (id 3): valid to start with.
OrderBookV1 valid_book() {
    OrderBookV1 book;
    EXPECT_EQ(book.add(1, Side::Buy, 100, 10), BookResult::Ok);
    EXPECT_EQ(book.add(2, Side::Buy, 100, 20), BookResult::Ok);
    EXPECT_EQ(book.add(3, Side::Sell, 101, 5), BookResult::Ok);
    EXPECT_EQ(book.check_invariants(), "");
    return book;
}

void expect_complaint(const OrderBookV1& book, const std::string& expected) {
    const std::string message = book.check_invariants();
    EXPECT_NE(message.find(expected), std::string::npos)
        << "expected a message containing \"" << expected << "\", got \"" << message << "\"";
}

TEST(OrderBookV1Invariants, DetectsLevelTotalOutOfStep) {
    OrderBookV1 book = valid_book();
    OrderBookV1Corruptor::levels(book, Side::Buy).at(100).total += 1;
    expect_complaint(book, "bid level 100: total 31 != sum of orders 30");
}

TEST(OrderBookV1Invariants, DetectsEmptyLevelLeftBehind) {
    OrderBookV1 book = valid_book();
    OrderBookV1Corruptor::levels(book, Side::Sell)[999];  // creates an empty level
    expect_complaint(book, "ask level 999: empty level was not erased");
}

TEST(OrderBookV1Invariants, DetectsZeroQuantityOrder) {
    OrderBookV1 book = valid_book();
    auto& level = OrderBookV1Corruptor::levels(book, Side::Sell).at(101);
    level.queue.front().qty = 0;
    level.total = 0;  // keep the total consistent, so only the zero quantity is wrong
    expect_complaint(book, "ask level 101, order 3: zero quantity");
}

TEST(OrderBookV1Invariants, DetectsOrderMissingFromIndex) {
    OrderBookV1 book = valid_book();
    OrderBookV1Corruptor::index(book).erase(2);
    expect_complaint(book, "bid level 100, order 2: missing from the id index");
}

TEST(OrderBookV1Invariants, DetectsIndexPointingToWrongLevel) {
    OrderBookV1 book = valid_book();
    OrderBookV1Corruptor::index(book).at(1).price = 99;
    expect_complaint(book, "bid level 100, order 1: id index points elsewhere");
}

TEST(OrderBookV1Invariants, DetectsIndexPointingToWrongSide) {
    OrderBookV1 book = valid_book();
    OrderBookV1Corruptor::index(book).at(3).side = Side::Buy;
    expect_complaint(book, "ask level 101, order 3: id index points elsewhere");
}

TEST(OrderBookV1Invariants, DetectsIndexPointingToWrongQueueEntry) {
    OrderBookV1 book = valid_book();
    auto& index = OrderBookV1Corruptor::index(book);
    index.at(1).it = index.at(2).it;  // id 1 now claims id 2's queue entry
    expect_complaint(book, "bid level 100, order 1: id index points elsewhere");
}

TEST(OrderBookV1Invariants, DetectsIndexEntryWithNoOrder) {
    OrderBookV1 book = valid_book();
    auto& index = OrderBookV1Corruptor::index(book);
    index.emplace(77, index.at(1));  // an extra id that no queue holds
    expect_complaint(book, "id index has 4 orders, levels hold 3");
}

}  // namespace
