#pragma once

// Framing of Nasdaq's ITCH sample files (docs/itch-notes.md §1): each message is preceded by
// its length as a 2-byte big-endian integer that does not count the prefix itself.
//
//   [len hi][len lo][message: len bytes][len hi][len lo][message] ...
//
// next_frame() only looks at bytes: it copies nothing, allocates nothing and knows nothing
// about message types. Checking that a length suits its type is the parser's job.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/endian.hpp"

namespace rialtix::itch {

inline constexpr std::size_t kLengthPrefixSize = 2;

struct Frame {
    std::span<const std::byte> payload;  // the message itself; may be empty (length 0)
    std::size_t wire_size;               // prefix + payload: how many bytes to consume
};

// The frame at the front of `buffer`, or nullopt if the buffer does not yet hold a complete
// frame (fewer than 2 bytes, or fewer than 2 + length). At end of input, nullopt with a
// non-empty buffer means the input ends inside a frame: a truncated tail.
[[nodiscard]] constexpr std::optional<Frame> next_frame(
    std::span<const std::byte> buffer) noexcept {
    if (buffer.size() < kLengthPrefixSize) {
        return std::nullopt;
    }
    const std::size_t length = core::load_be<std::uint16_t>(buffer.data());
    if (buffer.size() - kLengthPrefixSize < length) {
        return std::nullopt;
    }
    return Frame{.payload = buffer.subspan(kLengthPrefixSize, length),
                 .wire_size = kLengthPrefixSize + length};
}

}  // namespace rialtix::itch
