// replay::SnapshotSink through replay::run<OrderBookV1>: the exact text of docs/itch-notes.md §9
// on hand-built streams, frame indexes that count every frame, depth, tracking by symbol, and
// proof that snapshots leave the books unchanged.

#include <gtest/gtest.h>
#include <unistd.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "book/order_book_v1.hpp"
#include "itch_stream.hpp"
#include "replay/options.hpp"
#include "replay/report.hpp"
#include "replay/run.hpp"
#include "test_files.hpp"

namespace {

using rialtix::book::OrderBookV1;
using rialtix::replay::ReplayOptions;
using rialtix::replay::ReplayReport;
using rialtix::replay::TrackedSymbol;
using rialtix::test::ItchStream;
using rialtix::test::TempFile;
using Bytes = ItchStream::Bytes;

// A snapshot file in the temp directory, removed on destruction.
class OutputPath {
public:
    OutputPath() {
        static int counter = 0;
        path_ = std::filesystem::temp_directory_path() /
                ("rialtix_snapshots_" + std::to_string(::getpid()) + "_" +
                 std::to_string(counter++) + ".txt");
    }
    ~OutputPath() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    OutputPath(const OutputPath&) = delete;
    OutputPath& operator=(const OutputPath&) = delete;

    const std::filesystem::path& path() const { return path_; }
    std::string read() const {
        std::ifstream in(path_, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

private:
    std::filesystem::path path_;
};

ReplayReport replay(const ItchStream& stream, std::vector<std::string> track,
                    const std::filesystem::path& out, std::size_t depth = 5,
                    std::optional<std::uint64_t> checkpoint_every = {}) {
    TempFile file(stream.bytes());
    ReplayOptions options;
    options.file = file.path().string();
    options.track = std::move(track);
    options.snapshots_path = out.string();
    options.depth = depth;
    options.checkpoint_every = checkpoint_every;
    return rialtix::replay::run<OrderBookV1>(options, nullptr);
}

// Appends one expected line.
void expect_line(std::string& text, std::uint64_t index, std::string_view symbol, std::uint64_t ts,
                 std::string_view bids, std::string_view asks) {
    text += std::to_string(index) + "|" + std::string(symbol) + "|" + std::to_string(ts) + "|" +
            std::string(bids) + "|" + std::string(asks) + "\n";
}

TEST(Snapshots, OneLineAfterEveryOrderMessageForATrackedSymbol) {
    ItchStream s;
    std::string expected;
    s.system('O');                     // frame 0
    s.directory(1, "AAPL");            // 1
    s.directory(2, "MSFT");            // 2
    s.counted_only('H', 25, 1);        // 3: counted, no line
    s.add(1, 1, 'B', 100, 1'500'000);  // 4
    expect_line(expected, 4, "AAPL", s.last_timestamp(), "1500000:100:1", "");
    s.add(2, 2, 'S', 10, 400'000);    // 5: MSFT, not tracked
    s.add(1, 3, 'S', 50, 1'510'000);  // 6
    expect_line(expected, 6, "AAPL", s.last_timestamp(), "1500000:100:1", "1510000:50:1");
    s.add(1, 4, 'B', 20, 1'500'000);  // 7: same level, 2 orders
    expect_line(expected, 7, "AAPL", s.last_timestamp(), "1500000:120:2", "1510000:50:1");
    s.execute(1, 1, 30);  // 8
    expect_line(expected, 8, "AAPL", s.last_timestamp(), "1500000:90:2", "1510000:50:1");
    s.cancel(1, 3, 50);  // 9: empties the asks
    expect_line(expected, 9, "AAPL", s.last_timestamp(), "1500000:90:2", "");
    s.remove(1, 99);  // 10: UnknownOrder
    expect_line(expected, 10, "AAPL", s.last_timestamp(), "1500000:90:2", "");
    s.replace(1, 4, 5, 25, 1'499'000);  // 11
    expect_line(expected, 11, "AAPL", s.last_timestamp(), "1500000:70:1,1499000:25:1", "");
    s.raw(Bytes(10, std::byte{'Z'}));  // 12: UnknownType
    s.remove(1, 1);                    // 13
    expect_line(expected, 13, "AAPL", s.last_timestamp(), "1499000:25:1", "");
    s.system('C');  // 14

    const OutputPath out;
    const ReplayReport r = replay(s, {"AAPL"}, out.path());

    EXPECT_EQ(out.read(), expected);
    ASSERT_TRUE(r.snapshots.has_value());
    EXPECT_EQ(r.snapshots->lines, 8u);
    ASSERT_EQ(r.snapshots->symbols.size(), 1u);
    EXPECT_EQ(r.snapshots->symbols[0], (TrackedSymbol{.symbol = "AAPL", .locate = 1, .lines = 8}));
}

TEST(Snapshots, SeveralSymbolsFollowFrameOrder) {
    ItchStream s;
    std::string expected;
    s.directory(7, "MSFT").directory(9, "BRK.A");  // frames 0, 1
    s.add(9, 1, 'S', 3, 2'000'000'000);            // 2: the largest Price(4)
    expect_line(expected, 2, "BRK.A", s.last_timestamp(), "", "2000000000:3:1");
    s.add(7, 2, 'B', 100, 1'000'000);  // 3
    expect_line(expected, 3, "MSFT", s.last_timestamp(), "1000000:100:1", "");
    s.add(9, 3, 'B', 1, 1'999'990'000);  // 4
    expect_line(expected, 4, "BRK.A", s.last_timestamp(), "1999990000:1:1", "2000000000:3:1");

    const OutputPath out;
    const ReplayReport r = replay(s, {"MSFT", "BRK.A", "NOPE"}, out.path());

    EXPECT_EQ(out.read(), expected);
    ASSERT_TRUE(r.snapshots.has_value());
    EXPECT_EQ(r.snapshots->lines, 3u);
    ASSERT_EQ(r.snapshots->symbols.size(), 3u);  // in --track order
    EXPECT_EQ(r.snapshots->symbols[0], (TrackedSymbol{.symbol = "MSFT", .locate = 7, .lines = 1}));
    EXPECT_EQ(r.snapshots->symbols[1], (TrackedSymbol{.symbol = "BRK.A", .locate = 9, .lines = 2}));
    EXPECT_EQ(r.snapshots->symbols[2],
              (TrackedSymbol{.symbol = "NOPE", .locate = std::nullopt, .lines = 0}));
}

TEST(Snapshots, DepthLimitsLevelsPerSideBestFirst) {
    ItchStream s;
    s.directory(1, "X");
    s.add(1, 1, 'B', 1, 100).add(1, 2, 'B', 2, 103).add(1, 3, 'B', 3, 101).add(1, 4, 'B', 4, 102);
    s.add(1, 5, 'S', 5, 205).add(1, 6, 'S', 6, 204).add(1, 7, 'S', 7, 206);

    const OutputPath out;
    replay(s, {"X"}, out.path(), 2);

    const std::string text = out.read();
    const std::string last = text.substr(text.rfind('\n', text.size() - 2) + 1);
    EXPECT_EQ(last,
              "7|X|" + std::to_string(s.last_timestamp()) + "|103:2:1,102:4:1|204:6:1,205:5:1\n");
}

TEST(Snapshots, TrackingFollowsTheLocatesCurrentSymbol) {
    ItchStream s;
    std::string expected;
    s.directory(1, "OLD");      // 0
    s.add(1, 1, 'B', 10, 500);  // 1
    expect_line(expected, 1, "OLD", s.last_timestamp(), "500:10:1", "");
    s.directory(1, "OLD");  // 2: repeated R, still tracked
    s.remove(1, 1);         // 3
    expect_line(expected, 3, "OLD", s.last_timestamp(), "", "");
    s.directory(1, "NEW");      // 4: symbol changed
    s.add(1, 2, 'S', 10, 600);  // 5: no longer OLD

    const OutputPath out;
    const ReplayReport r = replay(s, {"OLD"}, out.path());

    EXPECT_EQ(out.read(), expected);
    EXPECT_EQ(r.snapshots->symbols[0].lines, 2u);
}

TEST(Snapshots, LeaveTheBooksExactlyAsAPlainReplay) {
    ItchStream s;
    s.system('O').directory(1, "AAPL").directory(2, "MSFT");
    for (std::uint64_t id = 1; id <= 40; ++id) {
        s.add(static_cast<std::uint16_t>(1 + id % 2), id, id % 3 == 0 ? 'S' : 'B',
              static_cast<std::uint32_t>(10 * id), static_cast<std::uint32_t>(1'000 + id % 7));
    }
    for (std::uint64_t id = 1; id <= 40; id += 3) {
        s.execute(static_cast<std::uint16_t>(1 + id % 2), id, 5);
    }
    s.system('C');
    TempFile file(s.bytes());

    ReplayOptions plain_options;
    plain_options.file = file.path().string();
    const ReplayReport plain = rialtix::replay::run<OrderBookV1>(plain_options, nullptr);

    const OutputPath one_pass;
    const ReplayReport snap = replay(s, {"AAPL", "MSFT"}, one_pass.path());
    const OutputPath segmented;
    const ReplayReport checked = replay(s, {"AAPL", "MSFT"}, segmented.path(), 5, 7);

    EXPECT_EQ(snap.digest, plain.digest);
    EXPECT_TRUE(snap.counters == plain.counters);
    EXPECT_EQ(snap.feed.messages, plain.feed.messages);
    EXPECT_EQ(snap.live_orders, plain.live_orders);
    EXPECT_EQ(snap.snapshots->lines, 40u + 14u);  // every add and execute is on a tracked locate
    // Checkpoints split the feed into calls; the frame index carries on across them.
    EXPECT_EQ(segmented.read(), one_pass.read());
    EXPECT_EQ(checked.digest, plain.digest);
}

TEST(Snapshots, AppearInTheJsonReport) {
    ItchStream s;
    s.directory(1, "AAPL").add(1, 1, 'B', 10, 100);
    const OutputPath out;
    const std::string json = rialtix::replay::to_json(replay(s, {"AAPL", "ZZZZ"}, out.path(), 3));

    for (const std::string_view key :
         {"\"track\": [\n      \"AAPL\",\n      \"ZZZZ\"\n    ]", "\"depth\": 3",
          "\"snapshots\": {\n    \"lines\": 1,", "\"symbol\": \"AAPL\",\n        \"locate\": 1,",
          "\"symbol\": \"ZZZZ\",\n        \"locate\": null,"}) {
        EXPECT_NE(json.find(key), std::string::npos) << key << "\n" << json;
    }
}

TEST(Snapshots, AbsentFromTheJsonReportWithoutTheOption) {
    TempFile file(ItchStream{}.directory(1, "AAPL").bytes());
    ReplayOptions options;
    options.file = file.path().string();
    const std::string json =
        rialtix::replay::to_json(rialtix::replay::run<OrderBookV1>(options, nullptr));
    EXPECT_NE(json.find("\"track\": []"), std::string::npos);
    EXPECT_NE(json.find("\"depth\": null"), std::string::npos);
    EXPECT_NE(json.find("\"snapshots\": null,\n  \"checkpoints\""), std::string::npos);
}

TEST(Snapshots, UnwritablePathThrows) {
    ItchStream s;
    s.directory(1, "AAPL");
    EXPECT_THROW(replay(s, {"AAPL"}, "/nonexistent-dir/snapshots.txt"), std::system_error);
}

}  // namespace
