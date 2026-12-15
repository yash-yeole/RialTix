#include "book/order_book_v1.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <string>

// Fine in a .cpp (it affects this file only); headers always spell out std::. Note that
// to_string must stay std::to_string here: inside rialtix::book, an unqualified to_string
// finds our own to_string(BookResult) first and never looks at std's.
using namespace std;

namespace rialtix::book {

namespace {

LevelView view(Price price, QtyTotal total, size_t orders) {
    return LevelView{.price = price, .qty = total, .orders = static_cast<uint32_t>(orders)};
}

const char* side_name(Side side) {
    return side == Side::Buy ? "bid" : "ask";
}

// Invariant failures are bugs in the book, never bad input, so they stop the program at once
// with the place they were found. Works with or without NDEBUG.
[[maybe_unused]] [[noreturn]] void invariant_failed(const char* what, Side side, Price price) {
    fprintf(stderr, "OrderBookV1 invariant failed at %s level %u: %s\n", side_name(side),
            static_cast<unsigned>(price), what);
    abort();
}

}  // namespace

// ---- Public operations: validate, then call the unchecked building blocks -------------------

BookResult OrderBookV1::add(OrderId id, Side side, Price price, Qty qty) {
    if (orders_.contains(id)) {
        return BookResult::DuplicateOrder;
    }
    if (qty == 0) {
        return BookResult::ZeroQuantity;
    }
    insert(id, side, price, qty);
    return BookResult::Ok;
}

BookResult OrderBookV1::remove(OrderId id) {
    const auto found = orders_.find(id);
    if (found == orders_.end()) {
        return BookResult::UnknownOrder;
    }
    erase(found);
    return BookResult::Ok;
}

BookResult OrderBookV1::execute(OrderId id, Qty qty) {
    return reduce(id, qty);
}

BookResult OrderBookV1::cancel(OrderId id, Qty qty) {
    return reduce(id, qty);
}

BookResult OrderBookV1::replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
    const auto found = orders_.find(old_id);
    if (found == orders_.end()) {
        return BookResult::UnknownOrder;
    }
    if (new_id != old_id && orders_.contains(new_id)) {
        return BookResult::DuplicateOrder;
    }
    if (qty == 0) {
        return BookResult::ZeroQuantity;
    }

    const Side side = found->second.side;  // the new order keeps the old order's side
    erase(found);                          // first, so new_id == old_id is free again
    insert(new_id, side, price, qty);      // at the back: priority is always lost
    return BookResult::Ok;
}

// ---- Queries ---------------------------------------------------------------------------------

TopOfBook OrderBookV1::top() const {
    TopOfBook result;
    if (const Levels& bids = levels(Side::Buy); !bids.empty()) {
        const auto& [price, level] = *bids.rbegin();
        result.bid = view(price, level.total, level.queue.size());
    }
    if (const Levels& asks = levels(Side::Sell); !asks.empty()) {
        const auto& [price, level] = *asks.begin();
        result.ask = view(price, level.total, level.queue.size());
    }
    return result;
}

size_t OrderBookV1::depth(Side side, span<LevelView> out) const {
    const Levels& side_levels = levels(side);
    size_t written = 0;
    if (side == Side::Buy) {  // best bid is the highest price: walk from the back
        for (auto it = side_levels.rbegin(); it != side_levels.rend() && written < out.size();
             ++it) {
            out[written++] = view(it->first, it->second.total, it->second.queue.size());
        }
    } else {  // best ask is the lowest price: walk from the front
        for (auto it = side_levels.begin(); it != side_levels.end() && written < out.size(); ++it) {
            out[written++] = view(it->first, it->second.total, it->second.queue.size());
        }
    }
    return written;
}

vector<OrderId> OrderBookV1::queue_at(Side side, Price price) const {
    vector<OrderId> ids;
    const Levels& side_levels = levels(side);
    if (const auto it = side_levels.find(price); it != side_levels.end()) {
        for (const Order& order : it->second.queue) {
            ids.push_back(order.id);
        }
    }
    return ids;
}

// ---- Unchecked building blocks ---------------------------------------------------------------

void OrderBookV1::insert(OrderId id, Side side, Price price, Qty qty) {
    Level& level = levels(side)[price];  // creates the level if the price is new
    level.queue.push_back(Order{.id = id, .qty = qty});
    level.total += qty;
    orders_.emplace(id, Locator{.side = side, .price = price, .it = prev(level.queue.end())});
    debug_check_level(side, price);
}

void OrderBookV1::erase(Index::iterator found) {
    const Locator loc = found->second;
    Levels& side_levels = levels(loc.side);
    const auto level_it = side_levels.find(loc.price);
    assert(level_it != side_levels.end());
    Level& level = level_it->second;

    level.total -= loc.it->qty;
    level.queue.erase(loc.it);
    if (level.queue.empty()) {
        side_levels.erase(level_it);
    }
    orders_.erase(found);
    debug_check_level(loc.side, loc.price);
}

BookResult OrderBookV1::reduce(OrderId id, Qty qty) {
    const auto found = orders_.find(id);
    if (found == orders_.end()) {
        return BookResult::UnknownOrder;
    }
    if (qty == 0) {
        return BookResult::ZeroQuantity;
    }
    const Locator& loc = found->second;
    Order& order = *loc.it;
    if (qty > order.qty) {
        return BookResult::Overfill;  // nothing changed: the order stays exactly as it was
    }
    if (qty == order.qty) {
        erase(found);  // a full fill has no separate delete message in ITCH
        return BookResult::Ok;
    }

    const auto level_it = levels(loc.side).find(loc.price);
    assert(level_it != levels(loc.side).end());
    order.qty -= qty;  // stays where it is in the queue
    level_it->second.total -= qty;
    debug_check_level(loc.side, loc.price);
    return BookResult::Ok;
}

// ---- Consistency checks ----------------------------------------------------------------------

string OrderBookV1::check_invariants() const {
    size_t orders_in_levels = 0;

    for (const Side side : {Side::Buy, Side::Sell}) {
        for (const auto& [price, level] : levels(side)) {
            const string where = string(side_name(side)) + " level " + std::to_string(price);
            if (level.queue.empty()) {
                return where + ": empty level was not erased";
            }

            QtyTotal sum = 0;
            for (auto it = level.queue.begin(); it != level.queue.end(); ++it) {
                const string order = where + ", order " + std::to_string(it->id);
                if (it->qty == 0) {
                    return order + ": zero quantity";
                }
                sum += it->qty;

                const auto found = orders_.find(it->id);
                if (found == orders_.end()) {
                    return order + ": missing from the id index";
                }
                const Locator& loc = found->second;
                if (loc.side != side || loc.price != price || loc.it != it) {
                    return order + ": id index points elsewhere";
                }
            }
            if (sum != level.total) {
                return where + ": total " + std::to_string(level.total) + " != sum of orders " +
                       std::to_string(sum);
            }
            orders_in_levels += level.queue.size();
        }
    }

    if (orders_in_levels != orders_.size()) {
        return "id index has " + std::to_string(orders_.size()) + " orders, levels hold " +
               std::to_string(orders_in_levels);
    }
    return {};
}

void OrderBookV1::debug_check_level([[maybe_unused]] Side side,
                                    [[maybe_unused]] Price price) const {
#ifdef RIALTIX_CHECK_INVARIANTS
    const Levels& side_levels = levels(side);
    const auto it = side_levels.find(price);
    if (it == side_levels.end()) {
        return;  // erased: nothing left to check
    }
    const Level& level = it->second;
    if (level.queue.empty()) {
        invariant_failed("empty level was not erased", side, price);
    }
    QtyTotal sum = 0;
    for (const Order& order : level.queue) {
        if (order.qty == 0) {
            invariant_failed("resting order with zero quantity", side, price);
        }
        sum += order.qty;
    }
    if (sum != level.total) {
        invariant_failed("level total out of step with its orders", side, price);
    }
#endif
}

}  // namespace rialtix::book
