#pragma once

// Core events: what a feed adapter emits and a sink consumes (docs/DESIGN.md §4).
// They are plain values with no pointers into the read buffer, so a sink may keep a copy.
//
// Field order is chosen for size, not for reading order. Each struct puts its small fields
// (instrument, side, price) together in the first 8 bytes, then the 8-byte fields. Written in
// "header order" (instrument, ts, ...), ReplaceOrder would pad to 48 bytes instead of 40.
// Designated initializers must follow this order: AddOrder{.instrument = 1, .side = ..., ...}.

#include <type_traits>

#include "core/types.hpp"

namespace rialtix::core {

// A new instrument for the day (ITCH: R, Stock Directory).
struct InstrumentDirectory {
    InstrumentId instrument;
    Symbol symbol;
    Timestamp ts;

    bool operator==(const InstrumentDirectory&) const = default;
};

// A new resting order (ITCH: A and F; F's MPID attribution is dropped).
struct AddOrder {
    InstrumentId instrument;
    Side side;
    Price price;
    Timestamp ts;
    OrderId id;
    Qty qty;

    bool operator==(const AddOrder&) const = default;
};

// Part or all of a resting order traded (ITCH: E and C; C's print price is dropped, because
// the book changes by quantity only).
struct ExecuteOrder {
    InstrumentId instrument;
    Timestamp ts;
    OrderId id;
    Qty qty;

    bool operator==(const ExecuteOrder&) const = default;
};

// Part of a resting order cancelled (ITCH: X).
struct CancelOrder {
    InstrumentId instrument;
    Timestamp ts;
    OrderId id;
    Qty qty;

    bool operator==(const CancelOrder&) const = default;
};

// The whole remaining order removed (ITCH: D).
struct DeleteOrder {
    InstrumentId instrument;
    Timestamp ts;
    OrderId id;

    bool operator==(const DeleteOrder&) const = default;
};

// Cancel old_id and add new_id at a new price and size (ITCH: U). There is no side: the new
// order inherits the old order's side, and it always loses time priority.
struct ReplaceOrder {
    InstrumentId instrument;
    Price price;
    Timestamp ts;
    OrderId old_id;
    OrderId new_id;
    Qty qty;

    bool operator==(const ReplaceOrder&) const = default;
};

// Layout budget (DESIGN.md §5: an event decodes into at most 40 bytes on the stack).
static_assert(sizeof(InstrumentDirectory) == 24);
static_assert(sizeof(AddOrder) == 32);
static_assert(sizeof(ExecuteOrder) == 32);
static_assert(sizeof(CancelOrder) == 32);
static_assert(sizeof(DeleteOrder) == 24);
static_assert(sizeof(ReplaceOrder) == 40);

// Plain values: copying one is a memcpy, and it owns nothing.
static_assert(std::is_trivially_copyable_v<InstrumentDirectory>);
static_assert(std::is_trivially_copyable_v<AddOrder>);
static_assert(std::is_trivially_copyable_v<ExecuteOrder>);
static_assert(std::is_trivially_copyable_v<CancelOrder>);
static_assert(std::is_trivially_copyable_v<DeleteOrder>);
static_assert(std::is_trivially_copyable_v<ReplaceOrder>);

}  // namespace rialtix::core
