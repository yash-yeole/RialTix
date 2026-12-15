#pragma once

// EventRecorder: a test sink that keeps every core event it receives, in order. A sink built on
// std::variant is for tests only (DESIGN.md §6, decision 3); the real sinks have one on() per
// event type. Also gives GoogleTest a readable form of each event for failure messages.

#include <ostream>
#include <string_view>
#include <variant>
#include <vector>

#include "core/event_sink.hpp"
#include "core/events.hpp"
#include "core/types.hpp"

namespace rialtix::core {

inline std::string_view side_name(Side side) {
    return side == Side::Buy ? "Buy" : "Sell";
}

inline void PrintTo(const InstrumentDirectory& e, std::ostream* os) {
    *os << "InstrumentDirectory{instrument=" << e.instrument << ", symbol='"
        << std::string_view(e.symbol.chars.data(), e.symbol.chars.size()) << "', ts=" << e.ts
        << '}';
}

inline void PrintTo(const AddOrder& e, std::ostream* os) {
    *os << "AddOrder{instrument=" << e.instrument << ", side=" << side_name(e.side)
        << ", price=" << e.price << ", ts=" << e.ts << ", id=" << e.id << ", qty=" << e.qty << '}';
}

inline void PrintTo(const ExecuteOrder& e, std::ostream* os) {
    *os << "ExecuteOrder{instrument=" << e.instrument << ", ts=" << e.ts << ", id=" << e.id
        << ", qty=" << e.qty << '}';
}

inline void PrintTo(const CancelOrder& e, std::ostream* os) {
    *os << "CancelOrder{instrument=" << e.instrument << ", ts=" << e.ts << ", id=" << e.id
        << ", qty=" << e.qty << '}';
}

inline void PrintTo(const DeleteOrder& e, std::ostream* os) {
    *os << "DeleteOrder{instrument=" << e.instrument << ", ts=" << e.ts << ", id=" << e.id << '}';
}

inline void PrintTo(const ReplaceOrder& e, std::ostream* os) {
    *os << "ReplaceOrder{instrument=" << e.instrument << ", price=" << e.price << ", ts=" << e.ts
        << ", old_id=" << e.old_id << ", new_id=" << e.new_id << ", qty=" << e.qty << '}';
}

}  // namespace rialtix::core

namespace rialtix::test {

using AnyEvent = std::variant<core::InstrumentDirectory, core::AddOrder, core::ExecuteOrder,
                              core::CancelOrder, core::DeleteOrder, core::ReplaceOrder>;

struct EventRecorder {
    std::vector<AnyEvent> events;

    template <class Event>
    void on(const Event& event) {
        events.emplace_back(event);
    }
};

static_assert(core::EventSink<EventRecorder>);

}  // namespace rialtix::test
