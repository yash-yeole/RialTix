#pragma once

// OrderBookV1: the straightforward baseline (docs/DESIGN.md §4). Built from standard
// containers only, so it is easy to trust; v2 is later checked against it operation by
// operation. Every add allocates a list node and a hash node, plus a map node when the price
// level is new; that cost is what v2 sets out to remove.
//
// Layout:
//   levels_[side]  std::map<Price, Level>, ascending on both sides:
//                  best bid = last entry, best ask = first entry
//   Level          FIFO std::list of {id, remaining qty} + the level's total quantity
//   orders_        id -> {side, price, list iterator}, so an order is found in O(1)
//                  and then one map lookup finds its level
//
// Anomalies are checked before anything changes, so a rejected call leaves the book exactly
// as it was (DESIGN.md §6). When one call has several problems, the first match in this order
// is reported, and tools/ref_book.py must use the same order:
//   add              DuplicateOrder (id is live), then ZeroQuantity
//   remove           UnknownOrder
//   execute, cancel  UnknownOrder, then ZeroQuantity, then Overfill (qty > remaining)
//   replace          UnknownOrder (old id), then DuplicateOrder (new id live and != old id),
//                    then ZeroQuantity

#include <cstddef>
#include <list>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "book/order_book.hpp"

namespace rialtix::book {

class OrderBookV1 {
public:
    OrderBookV1() = default;

    // Not copyable: a copy's id index would still hold iterators into the original's queues.
    // Moving is safe, because list, map and hash-map nodes change owner without relocating,
    // so every stored iterator stays valid.
    OrderBookV1(const OrderBookV1&) = delete;
    OrderBookV1& operator=(const OrderBookV1&) = delete;
    OrderBookV1(OrderBookV1&&) = default;
    OrderBookV1& operator=(OrderBookV1&&) = default;
    ~OrderBookV1() = default;

    BookResult add(OrderId id, Side side, Price price, Qty qty);
    BookResult remove(OrderId id);

    // Trade (execute) or cancel part of an order. Its queue position is kept; reaching zero
    // removes it, exactly like remove(). Both follow the same rules, so the counters that
    // tell them apart live in BookManager, not here.
    BookResult execute(OrderId id, Qty qty);
    BookResult cancel(OrderId id, Qty qty);

    // Remove old_id and add new_id with old_id's side, at the back of its new level (even at
    // the same price: a replace always loses time priority). new_id may equal old_id.
    BookResult replace(OrderId old_id, OrderId new_id, Price price, Qty qty);

    TopOfBook top() const;
    std::size_t depth(Side side, std::span<LevelView> out) const;
    std::size_t order_count() const { return orders_.size(); }

    // Ids resting at one price, front of the queue first; empty if there is no such level.
    // For tests and debugging: it allocates.
    std::vector<OrderId> queue_at(Side side, Price price) const;

    // "" when every invariant holds, otherwise a description of the first one that fails.
    // Walks the whole book: O(orders). Tests call it after every operation.
    std::string check_invariants() const;

private:
    // Test-only: lets tests/book corrupt the internals on purpose, to prove that
    // check_invariants() notices. Defined only in the test file; production code never uses it.
    friend struct OrderBookV1Corruptor;

    struct Order {
        OrderId id;
        Qty qty;  // remaining
    };
    using Queue = std::list<Order>;

    struct Level {
        Queue queue;
        QtyTotal total = 0;
    };
    using Levels = std::map<Price, Level>;

    struct Locator {
        Side side;
        Price price;
        Queue::iterator it;
    };
    using Index = std::unordered_map<OrderId, Locator>;

    Levels& levels(Side side) { return levels_[static_cast<std::size_t>(side)]; }
    const Levels& levels(Side side) const { return levels_[static_cast<std::size_t>(side)]; }

    // Unchecked building blocks; the public operations validate first, then call these.
    void insert(OrderId id, Side side, Price price, Qty qty);  // at the back of its level
    void erase(Index::iterator found);                         // erases an empty level too
    BookResult reduce(OrderId id, Qty qty);                    // shared by execute and cancel

    // With RIALTIX_CHECK_INVARIANTS (Debug presets), re-checks the one level an operation
    // touched. Cheap enough for a full Debug replay, unlike check_invariants().
    void debug_check_level(Side side, Price price) const;

    Levels levels_[2];
    Index orders_;
};

static_assert(OrderBook<OrderBookV1>);

}  // namespace rialtix::book
