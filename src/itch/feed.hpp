#pragma once

// itch::run_feed: the loop that drives FileReader -> next_frame -> parse_message -> sink, and
// counts what it saw (docs/DESIGN.md §3, §9.1).
//
// Timing (DESIGN.md §9.1), with stats::MonotonicRawClock (CLOCK_MONOTONIC_RAW; steady_clock
// ran 10% fast in this project's WSL guest, see stats/clock.hpp):
// - wall_ns: from just before the first refill() to the end of the loop.
// - read_ns: the sum of time inside refill(), i.e. read() plus the tail move. It is the only
//   I/O in the loop, so compute time = wall_ns - read_ns.
// The clock is read twice per refill (once per ~1 MiB), never per message.
//
// Resumable: every count and time in FeedStats is added to, and `max_messages` is a total. A
// caller can feed in segments (replay checkpoints: feed N, take a digest, feed N more) by calling
// again with the same reader and stats and a higher limit; time between calls is not counted.
//
// Extension of the DESIGN sketch: an optional frame observer, called after parse_message with
// every complete frame's payload and status. Tools that check raw fields the parser drops
// (itch_stats reads S event codes and the A/F stock field) use it; the default observer does
// nothing and compiles away.

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

#include "core/event_sink.hpp"
#include "io/file_reader.hpp"
#include "itch/framing.hpp"
#include "itch/parser.hpp"
#include "stats/clock.hpp"

namespace rialtix::itch {

struct FeedStats {
    std::uint64_t messages = 0;                // complete frames, whatever their status
    std::uint64_t bytes = 0;                   // bytes of complete frames, length prefixes included
    std::uint64_t read_ns = 0;                 // time inside refill()
    std::uint64_t wall_ns = 0;                 // inside run_feed, summed over calls
    std::array<std::uint64_t, 256> by_type{};  // frames per type byte (an empty frame has none)
    std::array<std::uint64_t, kParseStatusCount> by_status{};
    bool truncated_tail = false;   // input ended inside a frame
    std::uint64_t tail_bytes = 0;  // bytes of that incomplete frame
};

struct FeedOptions {
    // Stop after this many frames: a prefix run. Leftover input is then not a truncation.
    std::uint64_t max_messages = std::numeric_limits<std::uint64_t>::max();
};

struct NoFrameObserver {
    void operator()(std::span<const std::byte>, ParseStatus) const noexcept {}
};

template <core::EventSink Sink, class OnFrame = NoFrameObserver>
    requires std::invocable<OnFrame&, std::span<const std::byte>, ParseStatus>
void run_feed(io::FileReader& reader, Sink& sink, FeedStats& stats, const FeedOptions& options = {},
              OnFrame on_frame = {}) {
    using Clock = stats::MonotonicRawClock;
    using stats::elapsed_ns;

    const auto start = Clock::now();
    bool end_of_input = false;
    while (true) {
        // Take every complete frame in the buffer, then consume them in one step.
        const std::span<const std::byte> buffered = reader.buffered();
        std::size_t used = 0;
        while (stats.messages < options.max_messages) {
            const auto frame = next_frame(buffered.subspan(used));
            if (!frame) {
                break;
            }
            const ParseStatus status = parse_message(frame->payload, sink);
            ++stats.messages;
            ++stats.by_status[static_cast<std::size_t>(status)];
            if (!frame->payload.empty()) {
                ++stats.by_type[std::to_integer<std::size_t>(frame->payload[0])];
            }
            on_frame(frame->payload, status);
            used += frame->wire_size;
        }
        reader.consume(used);
        stats.bytes += used;

        if (stats.messages >= options.max_messages) {
            break;  // prefix run: whatever is left is not examined
        }
        const auto read_start = Clock::now();
        const bool got_more = reader.refill();
        stats.read_ns += elapsed_ns(read_start, Clock::now());
        if (!got_more) {
            end_of_input = true;
            break;
        }
    }
    stats.wall_ns += elapsed_ns(start, Clock::now());

    if (end_of_input && !reader.buffered().empty()) {
        stats.truncated_tail = true;
        stats.tail_bytes = reader.buffered().size();
    }
}

}  // namespace rialtix::itch
