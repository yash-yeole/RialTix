#pragma once

// EventSink: anything a feed can deliver core events to (docs/DESIGN.md §3). The parser is a
// template over its sink, so every call is resolved at compile time and can be inlined: there
// is no virtual call per message. BookManager, SnapshotSink and LockstepSink all satisfy it.

#include "core/events.hpp"

namespace rialtix::core {

template <class S>
concept EventSink = requires(S& sink, const InstrumentDirectory& directory, const AddOrder& add,
                             const ExecuteOrder& execute, const CancelOrder& cancel,
                             const DeleteOrder& del, const ReplaceOrder& replace) {
    sink.on(directory);
    sink.on(add);
    sink.on(execute);
    sink.on(cancel);
    sink.on(del);
    sink.on(replace);
};

}  // namespace rialtix::core
