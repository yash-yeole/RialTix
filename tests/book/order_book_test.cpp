// Book scenarios from docs/DESIGN.md §8, written once as typed tests. Every book type in
// `Books` runs the identical suite; OrderBookV2 joins the list in task 21.
//
// Covers all 20 scenarios, every anomaly in the policy table (each must leave the book
// unchanged), and the documented precedence when one call has several problems.

#include "book/order_book.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <ostream>
#include <span>
#include <utility>
#include <vector>

#include "book/order_book_v1.hpp"
#include "book_test_util.hpp"

namespace {

using rialtix::book::BookResult;
using rialtix::book::LevelView;
using rialtix::book::TopOfBook;
using rialtix::core::OrderId;
using rialtix::core::Price;
using rialtix::core::Qty;
using rialtix::core::Side;

constexpr Side kBuy = Side::Buy;
constexpr Side kSell = Side::Sell;

using rialtix::book_test::level;

// Everything observable about a book, to prove that a rejected call changed nothing.
struct BookState {
    std::vector<LevelView> bids;
    std::vector<LevelView> asks;
    std::vector<std::vector<OrderId>> bid_queues;
    std::vector<std::vector<OrderId>> ask_queues;
    std::size_t orders = 0;

    bool operator==(const BookState&) const = default;
};

template <class Book>
class OrderBookTest : public ::testing::Test {
protected:
    Book book;

    // Adds an order that must be accepted, then checks the whole book.
    void add(OrderId id, Side side, Price price, Qty qty) {
        ASSERT_EQ(book.add(id, side, price, qty), BookResult::Ok) << "add id " << id;
        expect_consistent();
    }

    void remove(OrderId id) {
        ASSERT_EQ(book.remove(id), BookResult::Ok) << "remove id " << id;
        expect_consistent();
    }

    void execute(OrderId id, Qty qty) {
        ASSERT_EQ(book.execute(id, qty), BookResult::Ok) << "execute id " << id;
        expect_consistent();
    }

    void cancel(OrderId id, Qty qty) {
        ASSERT_EQ(book.cancel(id, qty), BookResult::Ok) << "cancel id " << id;
        expect_consistent();
    }

    void replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
        ASSERT_EQ(book.replace(old_id, new_id, price, qty), BookResult::Ok)
            << "replace id " << old_id << " -> " << new_id;
        expect_consistent();
    }

    // A rejected call must return `expected` and leave every observable detail unchanged.
    template <class Call>
    void expect_rejected(BookResult expected, Call call) {
        const BookState before = state();
        EXPECT_EQ(call(book), expected);
        EXPECT_EQ(state(), before) << "a rejected call changed the book";
        expect_consistent();
    }

    void expect_consistent() const { EXPECT_EQ(book.check_invariants(), ""); }

    std::vector<LevelView> levels(Side side) const {
        std::vector<LevelView> out(1000);
        out.resize(book.depth(side, out));
        return out;
    }

    BookState state() const {
        BookState s;
        s.bids = levels(kBuy);
        s.asks = levels(kSell);
        for (const LevelView& l : s.bids) {
            s.bid_queues.push_back(book.queue_at(kBuy, l.price));
        }
        for (const LevelView& l : s.asks) {
            s.ask_queues.push_back(book.queue_at(kSell, l.price));
        }
        s.orders = book.order_count();
        return s;
    }
};

using Books = ::testing::Types<rialtix::book::OrderBookV1>;
TYPED_TEST_SUITE(OrderBookTest, Books);

// 1. Empty book.
TYPED_TEST(OrderBookTest, EmptyBook) {
    EXPECT_EQ(this->book.top(), TopOfBook{});
    EXPECT_TRUE(this->levels(kBuy).empty());
    EXPECT_TRUE(this->levels(kSell).empty());
    EXPECT_EQ(this->book.order_count(), 0u);
    EXPECT_TRUE(this->book.queue_at(kBuy, 100).empty());
    this->expect_consistent();
}

// 2. FIFO across 3 orders at one price.
TYPED_TEST(OrderBookTest, OrdersAtOnePriceQueueInArrivalOrder) {
    this->add(3, kBuy, 100, 10);
    this->add(1, kBuy, 100, 20);
    this->add(2, kBuy, 100, 30);

    EXPECT_EQ(this->book.queue_at(kBuy, 100), (std::vector<OrderId>{3, 1, 2}));
    EXPECT_EQ(this->book.top().bid, level(100, 60, 3));
    EXPECT_EQ(this->book.order_count(), 3u);
}

// 3. Sorted depth on both sides: bids high to low, asks low to high.
TYPED_TEST(OrderBookTest, DepthIsSortedBestFirstOnBothSides) {
    this->add(1, kBuy, 99, 1);
    this->add(2, kBuy, 101, 2);
    this->add(3, kBuy, 100, 3);
    this->add(4, kSell, 105, 4);
    this->add(5, kSell, 103, 5);
    this->add(6, kSell, 104, 6);

    EXPECT_EQ(this->levels(kBuy),
              (std::vector<LevelView>{level(101, 2, 1), level(100, 3, 1), level(99, 1, 1)}));
    EXPECT_EQ(this->levels(kSell),
              (std::vector<LevelView>{level(103, 5, 1), level(104, 6, 1), level(105, 4, 1)}));
    EXPECT_EQ(this->book.top(), (TopOfBook{.bid = level(101, 2, 1), .ask = level(103, 5, 1)}));
}

// 8. Delete from the middle of a queue keeps the others in order.
TYPED_TEST(OrderBookTest, RemoveFromMiddleOfQueue) {
    this->add(1, kSell, 200, 10);
    this->add(2, kSell, 200, 20);
    this->add(3, kSell, 200, 30);

    this->remove(2);

    EXPECT_EQ(this->book.queue_at(kSell, 200), (std::vector<OrderId>{1, 3}));
    EXPECT_EQ(this->book.top().ask, level(200, 40, 2));
    EXPECT_EQ(this->book.order_count(), 2u);
}

// Removing the last order at the best price erases the level; the next one becomes best.
TYPED_TEST(OrderBookTest, RemovingLastOrderErasesLevel) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 99, 20);

    this->remove(1);

    EXPECT_EQ(this->book.top().bid, level(99, 20, 1));
    EXPECT_TRUE(this->book.queue_at(kBuy, 100).empty());
    EXPECT_EQ(this->levels(kBuy).size(), 1u);
}

// 12. Duplicate add and zero-quantity add are rejected and change nothing.
TYPED_TEST(OrderBookTest, DuplicateAndZeroQuantityAddsAreRejected) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kSell, 101, 5);
    const BookState before = this->state();

    EXPECT_EQ(this->book.add(1, kBuy, 100, 10), BookResult::DuplicateOrder);  // same everything
    EXPECT_EQ(this->book.add(1, kSell, 300, 7), BookResult::DuplicateOrder);  // other side
    EXPECT_EQ(this->book.add(3, kBuy, 100, 0), BookResult::ZeroQuantity);
    EXPECT_EQ(this->book.add(4, kSell, 999, 0), BookResult::ZeroQuantity);  // would be new level

    EXPECT_EQ(this->state(), before);
    this->expect_consistent();
}

// When an add is both a duplicate and zero-quantity, DuplicateOrder wins (documented order).
TYPED_TEST(OrderBookTest, DuplicateIsReportedBeforeZeroQuantity) {
    this->add(1, kBuy, 100, 10);
    EXPECT_EQ(this->book.add(1, kBuy, 100, 0), BookResult::DuplicateOrder);
}

// Removing an unknown id is rejected and changes nothing.
TYPED_TEST(OrderBookTest, RemoveUnknownIdIsRejected) {
    this->add(1, kBuy, 100, 10);
    const BookState before = this->state();

    EXPECT_EQ(this->book.remove(2), BookResult::UnknownOrder);

    EXPECT_EQ(this->state(), before);
    this->expect_consistent();
}

// 13. Emptying a whole side leaves the other side alone.
TYPED_TEST(OrderBookTest, EmptyingOneSide) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 99, 10);
    this->add(3, kSell, 101, 10);

    this->remove(1);
    this->remove(2);

    EXPECT_FALSE(this->book.top().bid.has_value());
    EXPECT_EQ(this->book.top().ask, level(101, 10, 1));
    EXPECT_TRUE(this->levels(kBuy).empty());
}

// 14. Crossed input is accepted: the book reports what it was told.
TYPED_TEST(OrderBookTest, CrossedBookIsAccepted) {
    this->add(1, kBuy, 105, 10);
    this->add(2, kSell, 100, 10);

    EXPECT_EQ(this->book.top(), (TopOfBook{.bid = level(105, 10, 1), .ask = level(100, 10, 1)}));
}

// 15. depth() with room for more levels than exist, and with no room at all.
TYPED_TEST(OrderBookTest, DepthLimits) {
    this->add(1, kBuy, 100, 1);
    this->add(2, kBuy, 99, 1);

    std::vector<LevelView> big(10);
    EXPECT_EQ(this->book.depth(kBuy, big), 2u);

    std::vector<LevelView> one(1);
    EXPECT_EQ(this->book.depth(kBuy, one), 1u);
    EXPECT_EQ(one[0], level(100, 1, 1));

    EXPECT_EQ(this->book.depth(kBuy, std::span<LevelView>{}), 0u);
    EXPECT_EQ(this->book.depth(kSell, big), 0u);
}

// 16. A level's total can exceed 2^32 even though each order's qty fits.
TYPED_TEST(OrderBookTest, LevelTotalAbove32Bits) {
    constexpr Qty kBig = 3'000'000'000;  // fits in 32 bits; two of them do not
    this->add(1, kSell, 100, kBig);
    this->add(2, kSell, 100, kBig);

    EXPECT_EQ(this->book.top().ask, level(100, 2 * kBig, 2));

    this->remove(1);
    EXPECT_EQ(this->book.top().ask, level(100, kBig, 1));
}

// 17. Extreme prices sort correctly at both ends of the range.
TYPED_TEST(OrderBookTest, ExtremePrices) {
    constexpr Price kMax = std::numeric_limits<Price>::max();
    this->add(1, kBuy, 0, 1);
    this->add(2, kBuy, kMax, 1);
    this->add(3, kSell, kMax, 1);
    this->add(4, kSell, 0, 1);

    EXPECT_EQ(this->book.top(), (TopOfBook{.bid = level(kMax, 1, 1), .ask = level(0, 1, 1)}));
    EXPECT_EQ(this->levels(kBuy), (std::vector<LevelView>{level(kMax, 1, 1), level(0, 1, 1)}));
    EXPECT_EQ(this->levels(kSell), (std::vector<LevelView>{level(0, 1, 1), level(kMax, 1, 1)}));
}

// 18. Levels inserted and erased at the front, middle and back of a side.
TYPED_TEST(OrderBookTest, InsertAndEraseLevelsAtEveryPosition) {
    this->add(1, kBuy, 100, 1);
    this->add(2, kBuy, 102, 1);  // new best (front)
    this->add(3, kBuy, 98, 1);   // new worst (back)
    this->add(4, kBuy, 101, 1);  // middle
    EXPECT_EQ(this->levels(kBuy), (std::vector<LevelView>{level(102, 1, 1), level(101, 1, 1),
                                                          level(100, 1, 1), level(98, 1, 1)}));

    this->remove(4);  // middle
    this->remove(2);  // front
    this->remove(3);  // back
    EXPECT_EQ(this->levels(kBuy), (std::vector<LevelView>{level(100, 1, 1)}));
}

// 19. An id can be used again once its order is gone, at a different side and price.
TYPED_TEST(OrderBookTest, IdCanBeReusedAfterRemoval) {
    this->add(7, kBuy, 100, 10);
    this->remove(7);
    this->add(7, kSell, 200, 5);

    EXPECT_EQ(this->book.queue_at(kSell, 200), (std::vector<OrderId>{7}));
    EXPECT_TRUE(this->book.queue_at(kBuy, 100).empty());
    EXPECT_EQ(this->book.order_count(), 1u);
}

// ---- Task 5: execute, cancel, replace ----------------------------------------------------------

// 4. A partial execute reduces the order but keeps its place in the queue.
TYPED_TEST(OrderBookTest, PartialExecuteKeepsQueuePosition) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 100, 20);
    this->add(3, kBuy, 100, 30);

    this->execute(1, 4);

    EXPECT_EQ(this->book.queue_at(kBuy, 100), (std::vector<OrderId>{1, 2, 3}));
    EXPECT_EQ(this->book.top().bid, level(100, 56, 3));
}

// 5. Executing the whole remaining qty removes the order (ITCH sends no delete after a full
//    fill); its level is erased and the next level becomes best.
TYPED_TEST(OrderBookTest, ExactExecuteRemovesOrderAndEmptyLevel) {
    this->add(1, kBuy, 101, 10);
    this->add(2, kBuy, 100, 5);

    this->execute(1, 10);

    EXPECT_EQ(this->book.top().bid, level(100, 5, 1));
    EXPECT_TRUE(this->book.queue_at(kBuy, 101).empty());
    EXPECT_EQ(this->book.order_count(), 1u);
    EXPECT_EQ(this->book.execute(1, 1), BookResult::UnknownOrder);  // really gone
}

// 6. Partial cancel, then cancel to zero.
TYPED_TEST(OrderBookTest, PartialCancelThenCancelToZero) {
    this->add(1, kSell, 200, 10);
    this->add(2, kSell, 200, 5);

    this->cancel(1, 3);
    EXPECT_EQ(this->book.queue_at(kSell, 200), (std::vector<OrderId>{1, 2}));
    EXPECT_EQ(this->book.top().ask, level(200, 12, 2));

    this->cancel(1, 7);
    EXPECT_EQ(this->book.queue_at(kSell, 200), (std::vector<OrderId>{2}));
    EXPECT_EQ(this->book.top().ask, level(200, 5, 1));
}

// 7. Overfill on execute and on cancel is rejected and leaves the book unchanged.
TYPED_TEST(OrderBookTest, OverfillIsRejectedAndChangesNothing) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kSell, 101, 5);

    this->expect_rejected(BookResult::Overfill, [](auto& b) { return b.execute(1, 11); });
    this->expect_rejected(BookResult::Overfill, [](auto& b) { return b.cancel(2, 6); });

    this->execute(1, 10);  // the exact remaining qty is still fine afterwards
    EXPECT_FALSE(this->book.top().bid.has_value());
}

TYPED_TEST(OrderBookTest, ExecuteAndCancelRejectUnknownIdsAndZeroQuantity) {
    this->add(1, kBuy, 100, 10);

    this->expect_rejected(BookResult::UnknownOrder, [](auto& b) { return b.execute(9, 1); });
    this->expect_rejected(BookResult::UnknownOrder, [](auto& b) { return b.cancel(9, 1); });
    this->expect_rejected(BookResult::ZeroQuantity, [](auto& b) { return b.execute(1, 0); });
    this->expect_rejected(BookResult::ZeroQuantity, [](auto& b) { return b.cancel(1, 0); });
}

// Documented precedence: UnknownOrder before ZeroQuantity.
TYPED_TEST(OrderBookTest, ReduceReportsUnknownBeforeZeroQuantity) {
    EXPECT_EQ(this->book.execute(9, 0), BookResult::UnknownOrder);
    EXPECT_EQ(this->book.cancel(9, 0), BookResult::UnknownOrder);
}

// 9. Replace at the same price goes to the back of the queue.
TYPED_TEST(OrderBookTest, ReplaceAtSamePriceGoesToBack) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 100, 20);
    this->add(3, kBuy, 100, 30);

    this->replace(1, 4, 100, 15);

    EXPECT_EQ(this->book.queue_at(kBuy, 100), (std::vector<OrderId>{2, 3, 4}));
    EXPECT_EQ(this->book.top().bid, level(100, 65, 3));
}

// Reusing the same id is allowed, and still loses priority.
TYPED_TEST(OrderBookTest, ReplaceWithSameIdStillLosesPriority) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 100, 20);

    this->replace(1, 1, 100, 10);

    EXPECT_EQ(this->book.queue_at(kBuy, 100), (std::vector<OrderId>{2, 1}));
}

// 10. Replace to a new price keeps the old order's side and erases the emptied level.
TYPED_TEST(OrderBookTest, ReplaceToNewPriceKeepsSide) {
    this->add(1, kSell, 105, 10);
    this->add(2, kSell, 106, 1);

    this->replace(1, 3, 104, 7);

    EXPECT_EQ(this->levels(kSell), (std::vector<LevelView>{level(104, 7, 1), level(106, 1, 1)}));
    EXPECT_TRUE(this->levels(kBuy).empty());
    EXPECT_EQ(this->book.queue_at(kSell, 104), (std::vector<OrderId>{3}));
    EXPECT_EQ(this->book.order_count(), 2u);
}

// 11. Replace with an unknown old id, a live new id, or zero qty changes nothing.
TYPED_TEST(OrderBookTest, ReplaceRejectionsChangeNothing) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 101, 5);

    this->expect_rejected(BookResult::UnknownOrder,
                          [](auto& b) { return b.replace(9, 10, 100, 1); });
    this->expect_rejected(BookResult::DuplicateOrder,
                          [](auto& b) { return b.replace(1, 2, 100, 1); });
    this->expect_rejected(BookResult::ZeroQuantity,
                          [](auto& b) { return b.replace(1, 3, 100, 0); });
}

// Documented precedence: UnknownOrder, then DuplicateOrder, then ZeroQuantity.
TYPED_TEST(OrderBookTest, ReplacePrecedence) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 100, 10);

    EXPECT_EQ(this->book.replace(9, 2, 100, 0), BookResult::UnknownOrder);
    EXPECT_EQ(this->book.replace(1, 2, 100, 0), BookResult::DuplicateOrder);
}

// 16. Executing from a level whose total is above 2^32.
TYPED_TEST(OrderBookTest, ExecuteFromLevelAbove32Bits) {
    constexpr Qty kBig = 3'000'000'000;
    this->add(1, kSell, 100, kBig);
    this->add(2, kSell, 100, kBig);

    this->execute(1, 1'000'000'000);

    EXPECT_EQ(this->book.top().ask, level(100, 5'000'000'000, 2));
}

// 20. Executions interleaved across both sides walk each side's levels independently.
TYPED_TEST(OrderBookTest, InterleavedExecutionsOnBothSides) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 100, 20);
    this->add(3, kBuy, 99, 30);
    this->add(4, kSell, 101, 5);
    this->add(5, kSell, 101, 15);
    this->add(6, kSell, 102, 25);

    this->execute(1, 10);
    EXPECT_EQ(this->book.top(), (TopOfBook{.bid = level(100, 20, 1), .ask = level(101, 20, 2)}));
    this->execute(4, 2);
    EXPECT_EQ(this->book.top().ask, level(101, 18, 2));
    this->execute(2, 20);
    EXPECT_EQ(this->book.top().bid, level(99, 30, 1));
    this->execute(4, 3);
    this->execute(5, 15);

    EXPECT_EQ(this->book.top(), (TopOfBook{.bid = level(99, 30, 1), .ask = level(102, 25, 1)}));
    EXPECT_EQ(this->book.order_count(), 2u);
}

// A book can be moved (BookManager keeps books in a vector), and the moved-to book is intact.
TYPED_TEST(OrderBookTest, MovedBookKeepsEveryOrder) {
    this->add(1, kBuy, 100, 10);
    this->add(2, kBuy, 100, 20);
    this->add(3, kSell, 101, 5);
    const BookState before = this->state();

    this->book = TypeParam(std::move(this->book));

    EXPECT_EQ(this->state(), before);
    this->expect_consistent();
    this->remove(1);  // the id index still points at the right queue entries
    EXPECT_EQ(this->book.queue_at(kBuy, 100), (std::vector<OrderId>{2}));
}

}  // namespace
