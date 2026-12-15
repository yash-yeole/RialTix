#pragma once

// The OrderBook concept: the interface both book versions implement (docs/DESIGN.md §3).
// v1 (std::map + std::list) and v2 (pool + sorted level vectors) are separate types that
// both satisfy it, so BookManager<Book> and every test are written once and the choice is a
// template argument: one binary, `--book v1|v2`, and no virtual call per operation.
//
// Boundary rule: book/ includes core/ only, never io/ or itch/ (CI enforces this).

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/types.hpp"

namespace rialtix::book {

using core::OrderId;
using core::Price;
using core::Qty;
using core::QtyTotal;
using core::Side;

// Outcome of one book operation. Anything other than Ok is an anomaly, and the book is left
// exactly as it was (validate first, never mutate on an anomaly: DESIGN.md §6, decision 12).
enum class BookResult : std::uint8_t {
    Ok,
    UnknownOrder,    // execute, cancel, remove or replace of an id that is not live
    DuplicateOrder,  // add of a live id, or replace whose new id is live and differs from old
    ZeroQuantity,    // qty 0 on add, replace, execute or cancel
    Overfill,        // execute or cancel of more than the order's remaining qty
};

constexpr std::string_view to_string(BookResult result) noexcept {
    switch (result) {
        case BookResult::Ok:
            return "Ok";
        case BookResult::UnknownOrder:
            return "UnknownOrder";
        case BookResult::DuplicateOrder:
            return "DuplicateOrder";
        case BookResult::ZeroQuantity:
            return "ZeroQuantity";
        case BookResult::Overfill:
            return "Overfill";
    }
    return "?";
}

// One price level as seen from outside the book.
struct LevelView {
    Price price;
    QtyTotal qty;          // total resting quantity at this price
    std::uint32_t orders;  // number of resting orders at this price

    bool operator==(const LevelView&) const = default;
};

// Best bid and best ask; an empty side is nullopt. Bids and asks may cross: the book reports
// what it was told and does not assert (DESIGN.md §7).
struct TopOfBook {
    std::optional<LevelView> bid;
    std::optional<LevelView> ask;

    bool operator==(const TopOfBook&) const = default;
};

// Semantics every implementation must follow:
//   add(id, side, price, qty)          new order at the back of its price level's queue
//   execute(id, qty) / cancel(id, qty) reduce the order; reaching 0 removes it, and an empty
//                                      level is erased. More than remaining -> Overfill.
//   remove(id)                         delete the whole remaining order
//   replace(old_id, new_id, price, qty) remove old_id, add new_id with old_id's side at the
//                                      back of its level, even at the same price
//   top()                              best bid and ask
//   depth(side, out)                   writes up to out.size() levels, best first; returns
//                                      the count written. Never allocates.
//   order_count()                      live orders in this book
//   check_invariants()                 "" if consistent, else a description (tests, debug)
// Both books also offer queue_at(side, price) for tests; it is not part of the concept.
template <class B>
concept OrderBook =
    std::default_initializable<B> && requires(B& book, const B& cbook, OrderId id, Side side,
                                              Price price, Qty qty, std::span<LevelView> out) {
        { book.add(id, side, price, qty) } -> std::same_as<BookResult>;
        { book.execute(id, qty) } -> std::same_as<BookResult>;
        { book.cancel(id, qty) } -> std::same_as<BookResult>;
        { book.remove(id) } -> std::same_as<BookResult>;
        { book.replace(id, id, price, qty) } -> std::same_as<BookResult>;
        { cbook.top() } -> std::same_as<TopOfBook>;
        { cbook.depth(side, out) } -> std::same_as<std::size_t>;
        { cbook.order_count() } -> std::same_as<std::size_t>;
        { cbook.check_invariants() } -> std::same_as<std::string>;
    };

}  // namespace rialtix::book
