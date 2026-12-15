#pragma once

// itch::parse_message: one ITCH 5.0 message in, at most one core event out (docs/DESIGN.md §3,
// docs/itch-notes.md §4-§8).
//
// The input is a frame payload from next_frame(): the message bytes without the length prefix.
// The type byte and the exact length are checked first, so every later read is in bounds.
// Then the fields the book needs are decoded with load_be and passed to sink.on(event).
// Nothing allocates and nothing is copied except the decoded values. There is no virtual call:
// the sink is a template parameter, so the compiler can inline sink.on() into the switch.
//
// Not done here, on purpose:
// - Book-level checks (unknown order id, locate 0, a locate with no R yet) belong to
//   BookManager and the books (itch-notes §7).
// - S event-code tracking belongs to the feed loop: S returns Ignored, and the feed reads the
//   code at spec::SystemEvent::kEventCode.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/endian.hpp"
#include "core/event_sink.hpp"
#include "core/events.hpp"
#include "core/types.hpp"
#include "itch/messages.hpp"

namespace rialtix::itch {

enum class ParseStatus : std::uint8_t {
    Event,        // a book message, decoded and passed to the sink
    Ignored,      // S, or a counted-only type, with the correct length: no event
    Empty,        // a frame of length 0
    UnknownType,  // type byte is not an ITCH 5.0 message type
    BadLength,    // length differs from the type's fixed length
    BadField,     // a field the book cannot accept: side byte not 'B' or 'S'
};

inline constexpr std::size_t kParseStatusCount = 6;

[[nodiscard]] constexpr std::string_view to_string(ParseStatus status) noexcept {
    switch (status) {
        case ParseStatus::Event:
            return "Event";
        case ParseStatus::Ignored:
            return "Ignored";
        case ParseStatus::Empty:
            return "Empty";
        case ParseStatus::UnknownType:
            return "UnknownType";
        case ParseStatus::BadLength:
            return "BadLength";
        case ParseStatus::BadField:
            return "BadField";
    }
    return "?";
}

namespace detail {

[[nodiscard]] inline core::InstrumentId locate(const std::byte* message) noexcept {
    return core::load_be<std::uint16_t>(message + spec::kLocateOffset);
}

[[nodiscard]] inline core::Timestamp timestamp(const std::byte* message) noexcept {
    return core::load_be<std::uint64_t, spec::kTimestampSize>(message + spec::kTimestampOffset);
}

[[nodiscard]] inline core::OrderId order_ref(const std::byte* message,
                                             std::size_t offset) noexcept {
    return core::load_be<std::uint64_t>(message + offset);
}

// Shares and prices are 4-byte integers on the wire.
[[nodiscard]] inline std::uint32_t u32(const std::byte* message, std::size_t offset) noexcept {
    return core::load_be<std::uint32_t>(message + offset);
}

}  // namespace detail

// Decodes one message and, for a book message, calls sink.on() exactly once. Any status other
// than Event means the sink was not called.
template <core::EventSink Sink>
[[nodiscard]] ParseStatus parse_message(std::span<const std::byte> message, Sink& sink) {
    if (message.empty()) [[unlikely]] {
        return ParseStatus::Empty;
    }
    const char type = std::to_integer<char>(message[spec::kTypeOffset]);
    const std::size_t length = spec::message_length(type);
    if (length == 0) [[unlikely]] {
        return ParseStatus::UnknownType;
    }
    if (message.size() != length) [[unlikely]] {
        return ParseStatus::BadLength;
    }

    // From here on, every offset below is inside the message: its length was checked above.
    const std::byte* const p = message.data();
    switch (type) {
        case spec::AddOrder::kType:
        case spec::AddOrderMpid::kType: {  // F decodes like A; its MPID attribution is dropped
            using L = spec::AddOrder;
            const char side_byte = std::to_integer<char>(p[L::kSide]);
            core::Side side = core::Side::Buy;
            if (side_byte == 'B') {
                side = core::Side::Buy;
            } else if (side_byte == 'S') {
                side = core::Side::Sell;
            } else [[unlikely]] {
                return ParseStatus::BadField;
            }
            sink.on(core::AddOrder{.instrument = detail::locate(p),
                                   .side = side,
                                   .price = detail::u32(p, L::kPrice),
                                   .ts = detail::timestamp(p),
                                   .id = detail::order_ref(p, L::kOrderRef),
                                   .qty = detail::u32(p, L::kShares)});
            return ParseStatus::Event;
        }
        case spec::OrderExecuted::kType:
        case spec::OrderExecutedWithPrice::kType: {  // C's print price and printable flag dropped
            using L = spec::OrderExecuted;
            sink.on(core::ExecuteOrder{.instrument = detail::locate(p),
                                       .ts = detail::timestamp(p),
                                       .id = detail::order_ref(p, L::kOrderRef),
                                       .qty = detail::u32(p, L::kExecuted)});
            return ParseStatus::Event;
        }
        case spec::OrderCancel::kType: {
            using L = spec::OrderCancel;
            sink.on(core::CancelOrder{.instrument = detail::locate(p),
                                      .ts = detail::timestamp(p),
                                      .id = detail::order_ref(p, L::kOrderRef),
                                      .qty = detail::u32(p, L::kCancelled)});
            return ParseStatus::Event;
        }
        case spec::OrderDelete::kType: {
            using L = spec::OrderDelete;
            sink.on(core::DeleteOrder{.instrument = detail::locate(p),
                                      .ts = detail::timestamp(p),
                                      .id = detail::order_ref(p, L::kOrderRef)});
            return ParseStatus::Event;
        }
        case spec::OrderReplace::kType: {
            using L = spec::OrderReplace;
            sink.on(core::ReplaceOrder{.instrument = detail::locate(p),
                                       .price = detail::u32(p, L::kPrice),
                                       .ts = detail::timestamp(p),
                                       .old_id = detail::order_ref(p, L::kOriginalRef),
                                       .new_id = detail::order_ref(p, L::kNewRef),
                                       .qty = detail::u32(p, L::kShares)});
            return ParseStatus::Event;
        }
        case spec::StockDirectory::kType: {
            core::Symbol symbol{};
            for (std::size_t i = 0; i < symbol.chars.size(); ++i) {
                symbol.chars[i] = std::to_integer<char>(p[spec::StockDirectory::kStock + i]);
            }
            sink.on(core::InstrumentDirectory{
                .instrument = detail::locate(p), .symbol = symbol, .ts = detail::timestamp(p)});
            return ParseStatus::Event;
        }
        default:
            return ParseStatus::Ignored;  // S and the counted-only types (itch-notes §5)
    }
}

}  // namespace rialtix::itch
