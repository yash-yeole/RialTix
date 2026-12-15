// itch::run_feed: counts by type and status, bytes, truncation, prefix runs and the frame
// observer, on hand-built streams read in 7-byte chunks. Field offsets are not tested here
// (parser_test.cpp does that), so these messages are built with the spec constants.

#include "itch/feed.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "event_recorder.hpp"
#include "io/file_reader.hpp"
#include "itch/messages.hpp"
#include "itch/parser.hpp"
#include "test_files.hpp"

namespace {

namespace spec = rialtix::itch::spec;
using rialtix::io::FileReader;
using rialtix::itch::FeedOptions;
using rialtix::itch::FeedStats;
using rialtix::itch::ParseStatus;
using rialtix::itch::run_feed;
using rialtix::test::EventRecorder;
using rialtix::test::TempFile;
using Bytes = std::vector<std::byte>;

// A message of `length` bytes: type byte, then zeros. Add orders get a valid side unless one
// is given.
Bytes message(char type, std::size_t length, char side = 'B') {
    Bytes out(length, std::byte{0});
    if (length > 0) {
        out[0] = static_cast<std::byte>(type);
    }
    if ((type == 'A' || type == 'F') && length > spec::AddOrder::kSide) {
        out[spec::AddOrder::kSide] = static_cast<std::byte>(side);
    }
    return out;
}

void append_frame(Bytes& stream, const Bytes& payload) {
    stream.push_back(static_cast<std::byte>(payload.size() >> 8));
    stream.push_back(static_cast<std::byte>(payload.size() & 0xff));
    stream.insert(stream.end(), payload.begin(), payload.end());
}

std::uint64_t status_count(const FeedStats& stats, ParseStatus status) {
    return stats.by_status[static_cast<std::size_t>(status)];
}

std::uint64_t type_count(const FeedStats& stats, char type) {
    return stats.by_type[static_cast<unsigned char>(type)];
}

// One frame of every status, in this order.
struct MixedStream {
    Bytes bytes;
    std::vector<std::size_t> frame_ends;  // stream offset just past each frame
    std::vector<ParseStatus> statuses;

    MixedStream() {
        add(message('S', 12), ParseStatus::Ignored);
        add(message('R', 39), ParseStatus::Event);
        add(message('A', 36), ParseStatus::Event);
        add(message('H', 25), ParseStatus::Ignored);
        add(message('Z', 10), ParseStatus::UnknownType);
        add(message('A', 35), ParseStatus::BadLength);
        add(Bytes{}, ParseStatus::Empty);
        add(message('A', 36, 'x'), ParseStatus::BadField);
        add(message('D', 19), ParseStatus::Event);
    }

private:
    void add(const Bytes& payload, ParseStatus status) {
        append_frame(bytes, payload);
        frame_ends.push_back(bytes.size());
        statuses.push_back(status);
    }
};

TEST(RunFeed, CountsEveryFrameByTypeAndStatus) {
    const MixedStream stream;
    TempFile file(stream.bytes);
    FileReader reader(file.path(), 7);
    EventRecorder sink;
    FeedStats stats;
    std::vector<std::pair<std::size_t, ParseStatus>> observed;  // payload size, status

    run_feed(reader, sink, stats, FeedOptions{},
             [&observed](std::span<const std::byte> payload, ParseStatus status) {
                 observed.emplace_back(payload.size(), status);
             });

    EXPECT_EQ(stats.messages, 9u);
    EXPECT_EQ(stats.bytes, stream.bytes.size());
    EXPECT_FALSE(stats.truncated_tail);

    EXPECT_EQ(status_count(stats, ParseStatus::Event), 3u);
    EXPECT_EQ(status_count(stats, ParseStatus::Ignored), 2u);
    EXPECT_EQ(status_count(stats, ParseStatus::UnknownType), 1u);
    EXPECT_EQ(status_count(stats, ParseStatus::BadLength), 1u);
    EXPECT_EQ(status_count(stats, ParseStatus::Empty), 1u);
    EXPECT_EQ(status_count(stats, ParseStatus::BadField), 1u);

    EXPECT_EQ(type_count(stats, 'A'), 3u);  // valid, bad length, bad side
    EXPECT_EQ(type_count(stats, 'S'), 1u);
    EXPECT_EQ(type_count(stats, 'R'), 1u);
    EXPECT_EQ(type_count(stats, 'H'), 1u);
    EXPECT_EQ(type_count(stats, 'Z'), 1u);
    EXPECT_EQ(type_count(stats, 'D'), 1u);
    std::uint64_t typed = 0;
    for (const std::uint64_t n : stats.by_type) {
        typed += n;
    }
    EXPECT_EQ(typed, 8u);  // the empty frame has no type byte

    // The sink got exactly the three events, in order.
    ASSERT_EQ(sink.events.size(), 3u);
    EXPECT_TRUE(std::holds_alternative<rialtix::core::InstrumentDirectory>(sink.events[0]));
    EXPECT_TRUE(std::holds_alternative<rialtix::core::AddOrder>(sink.events[1]));
    EXPECT_TRUE(std::holds_alternative<rialtix::core::DeleteOrder>(sink.events[2]));

    // The observer saw every frame, in order, with its status.
    ASSERT_EQ(observed.size(), stream.statuses.size());
    for (std::size_t i = 0; i < observed.size(); ++i) {
        EXPECT_EQ(observed[i].second, stream.statuses[i]) << "frame " << i;
    }
    EXPECT_EQ(observed[6].first, 0u);  // the empty frame

    EXPECT_LE(stats.read_ns, stats.wall_ns);
}

TEST(RunFeed, TruncatedTailIsReportedAndNotParsed) {
    const MixedStream stream;
    Bytes bytes = stream.bytes;
    const Bytes extra = {std::byte{0x00}, std::byte{0x24}, std::byte{'A'}, std::byte{0x00}};
    bytes.insert(bytes.end(), extra.begin(), extra.end());  // a 36-byte A frame, 2 bytes in
    TempFile file(bytes);
    FileReader reader(file.path(), 7);
    EventRecorder sink;
    FeedStats stats;

    run_feed(reader, sink, stats);

    EXPECT_EQ(stats.messages, 9u);
    EXPECT_EQ(stats.bytes, stream.bytes.size());
    EXPECT_TRUE(stats.truncated_tail);
    EXPECT_EQ(stats.tail_bytes, extra.size());
    EXPECT_EQ(sink.events.size(), 3u);
}

TEST(RunFeed, MaxMessagesStopsEarlyWithoutReportingTruncation) {
    const MixedStream stream;
    TempFile file(stream.bytes);
    FileReader reader(file.path(), 7);
    EventRecorder sink;
    FeedStats stats;

    run_feed(reader, sink, stats, FeedOptions{.max_messages = 4});

    EXPECT_EQ(stats.messages, 4u);
    EXPECT_EQ(stats.bytes, stream.frame_ends[3]);
    EXPECT_FALSE(stats.truncated_tail);
    EXPECT_EQ(sink.events.size(), 2u);  // R and A; S and H are ignored
}

TEST(RunFeed, EmptyInput) {
    TempFile file(std::span<const std::byte>{});
    FileReader reader(file.path());
    EventRecorder sink;
    FeedStats stats;

    run_feed(reader, sink, stats);

    EXPECT_EQ(stats.messages, 0u);
    EXPECT_EQ(stats.bytes, 0u);
    EXPECT_FALSE(stats.truncated_tail);
    EXPECT_TRUE(sink.events.empty());
}

}  // namespace
