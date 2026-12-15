// replay::run<OrderBookV1> end to end on small hand-built ITCH streams, and the JSON report.
// Field offsets are tested in parser_test.cpp, so these streams are built with the spec
// constants.

#include <gtest/gtest.h>
#include <unistd.h>

#include <cstddef>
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
#include "itch/messages.hpp"
#include "replay/options.hpp"
#include "replay/report.hpp"
#include "replay/run.hpp"
#include "test_files.hpp"

namespace {

namespace spec = rialtix::itch::spec;
using rialtix::book::BookResult;
using rialtix::book::Operation;
using rialtix::book::OrderBookV1;
using rialtix::replay::kExitDataIntegrity;
using rialtix::replay::kExitOk;
using rialtix::replay::ReplayOptions;
using rialtix::replay::ReplayReport;
using rialtix::test::Pipe;
using rialtix::test::TempFile;
using Bytes = std::vector<std::byte>;

// Builds a framed ITCH stream; every message gets the next timestamp.
class ItchStream {
public:
    ItchStream& system(char code) {
        Bytes m = start(spec::SystemEvent::kType, spec::SystemEvent::kLength, 0);
        m[spec::SystemEvent::kEventCode] = static_cast<std::byte>(code);
        return finish(m);
    }
    ItchStream& directory(std::uint16_t locate, std::string_view symbol) {
        Bytes m = start(spec::StockDirectory::kType, spec::StockDirectory::kLength, locate);
        for (std::size_t i = 0; i < 8; ++i) {
            m[spec::StockDirectory::kStock + i] =
                static_cast<std::byte>(i < symbol.size() ? symbol[i] : ' ');
        }
        return finish(m);
    }
    ItchStream& add(std::uint16_t locate, std::uint64_t id, char side, std::uint32_t qty,
                    std::uint32_t price) {
        Bytes m = start(spec::AddOrder::kType, spec::AddOrder::kLength, locate);
        put(m, spec::AddOrder::kOrderRef, id, 8);
        m[spec::AddOrder::kSide] = static_cast<std::byte>(side);
        put(m, spec::AddOrder::kShares, qty, 4);
        put(m, spec::AddOrder::kPrice, price, 4);
        return finish(m);
    }
    ItchStream& execute(std::uint16_t locate, std::uint64_t id, std::uint32_t qty) {
        Bytes m = start(spec::OrderExecuted::kType, spec::OrderExecuted::kLength, locate);
        put(m, spec::OrderExecuted::kOrderRef, id, 8);
        put(m, spec::OrderExecuted::kExecuted, qty, 4);
        return finish(m);
    }
    ItchStream& cancel(std::uint16_t locate, std::uint64_t id, std::uint32_t qty) {
        Bytes m = start(spec::OrderCancel::kType, spec::OrderCancel::kLength, locate);
        put(m, spec::OrderCancel::kOrderRef, id, 8);
        put(m, spec::OrderCancel::kCancelled, qty, 4);
        return finish(m);
    }
    ItchStream& remove(std::uint16_t locate, std::uint64_t id) {
        Bytes m = start(spec::OrderDelete::kType, spec::OrderDelete::kLength, locate);
        put(m, spec::OrderDelete::kOrderRef, id, 8);
        return finish(m);
    }
    ItchStream& replace(std::uint16_t locate, std::uint64_t old_id, std::uint64_t new_id,
                        std::uint32_t qty, std::uint32_t price) {
        Bytes m = start(spec::OrderReplace::kType, spec::OrderReplace::kLength, locate);
        put(m, spec::OrderReplace::kOriginalRef, old_id, 8);
        put(m, spec::OrderReplace::kNewRef, new_id, 8);
        put(m, spec::OrderReplace::kShares, qty, 4);
        put(m, spec::OrderReplace::kPrice, price, 4);
        return finish(m);
    }
    // Any payload, framed as it is (for rejected frames).
    ItchStream& raw(const Bytes& payload) { return finish(payload); }
    // The first bytes of a frame and nothing more: a truncated tail.
    ItchStream& cut(std::size_t n) {
        const Bytes prefix = {std::byte{0x00}, std::byte{0x13}, std::byte{'D'}, std::byte{0x00}};
        bytes_.insert(bytes_.end(), prefix.begin(),
                      prefix.begin() + static_cast<std::ptrdiff_t>(n));
        return *this;
    }

    const Bytes& bytes() const { return bytes_; }
    std::uint64_t frames() const { return frames_; }

private:
    static void put(Bytes& m, std::size_t offset, std::uint64_t value, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) {
            m[offset + i] = static_cast<std::byte>((value >> (8 * (size - 1 - i))) & 0xff);
        }
    }
    Bytes start(char type, std::size_t length, std::uint16_t locate) {
        Bytes m(length, std::byte{0});
        m[spec::kTypeOffset] = static_cast<std::byte>(type);
        put(m, spec::kLocateOffset, locate, 2);
        put(m, spec::kTimestampOffset, ++timestamp_, spec::kTimestampSize);
        return m;
    }
    ItchStream& finish(const Bytes& payload) {
        bytes_.push_back(static_cast<std::byte>(payload.size() >> 8));
        bytes_.push_back(static_cast<std::byte>(payload.size() & 0xff));
        bytes_.insert(bytes_.end(), payload.begin(), payload.end());
        ++frames_;
        return *this;
    }

    Bytes bytes_;
    std::uint64_t frames_ = 0;
    std::uint64_t timestamp_ = 34'200'000'000'000;  // 09:30
};

// Two instruments and every book operation; 12 frames, 10 of them events. At the end three
// orders are live (4 and 2 on locate 1, 5 on locate 2), and three were live at most.
ItchStream small_day() {
    ItchStream s;
    s.system('O')
        .directory(1, "AAPL")
        .directory(2, "MSFT")
        .add(1, 1, 'B', 100, 1'500'000)
        .add(1, 2, 'S', 50, 1'510'000)
        .add(2, 3, 'B', 10, 400'000)
        .execute(1, 1, 30)
        .cancel(1, 2, 10)
        .replace(1, 1, 4, 80, 1'500'100)
        .remove(2, 3)
        .add(2, 5, 'S', 20, 401'000)
        .system('C');
    return s;
}

ReplayReport replay(const std::filesystem::path& file, std::optional<std::uint64_t> max = {},
                    std::optional<std::uint64_t> every = {}) {
    ReplayOptions options;
    options.file = file.string();
    options.max_messages = max;
    options.checkpoint_every = every;
    return rialtix::replay::run<OrderBookV1>(options, nullptr);
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

TEST(ReplayRun, ReportsCountsBookStateAndResources) {
    const ItchStream day = small_day();
    TempFile file(day.bytes());

    const ReplayReport r = replay(file.path());

    EXPECT_EQ(r.feed.messages, day.frames());
    EXPECT_EQ(r.feed.bytes, day.bytes().size());
    EXPECT_EQ(r.bytes_read, day.bytes().size());
    EXPECT_EQ(r.feed.by_type[static_cast<unsigned char>('A')], 4u);
    EXPECT_EQ(r.feed.by_type[static_cast<unsigned char>('S')], 2u);
    EXPECT_EQ(r.parse_errors(), 0u);
    EXPECT_TRUE(r.data_ok());
    EXPECT_EQ(r.exit_code(), kExitOk);

    EXPECT_EQ(r.counters.result(Operation::Add, BookResult::Ok), 4u);
    EXPECT_EQ(r.counters.result(Operation::Execute, BookResult::Ok), 1u);
    EXPECT_EQ(r.counters.result(Operation::Cancel, BookResult::Ok), 1u);
    EXPECT_EQ(r.counters.result(Operation::Replace, BookResult::Ok), 1u);
    EXPECT_EQ(r.counters.result(Operation::Delete, BookResult::Ok), 1u);
    EXPECT_EQ(r.counters.directories, 2u);
    EXPECT_EQ(r.live_orders, 3u);
    EXPECT_EQ(r.peak_live_orders, 3u);
    EXPECT_NE(r.digest, 0u);
    EXPECT_TRUE(r.checkpoints.empty());

    ASSERT_TRUE(r.page_cache_before.has_value());
    EXPECT_EQ(r.page_cache_before->file_bytes, day.bytes().size());
    EXPECT_GT(r.peak_rss_bytes, 0u);
    EXPECT_LE(r.feed.read_ns, r.feed.wall_ns);
    EXPECT_EQ(r.compute_ns(), r.feed.wall_ns - r.feed.read_ns);
}

TEST(ReplayRun, CheckpointsMatchPrefixRunsAndChangeNothingElse) {
    const ItchStream day = small_day();
    TempFile file(day.bytes());

    const ReplayReport plain = replay(file.path());
    const ReplayReport checked = replay(file.path(), std::nullopt, 4);

    ASSERT_EQ(checked.checkpoints.size(), 3u);  // after frames 4, 8 and 12
    for (std::size_t i = 0; i < checked.checkpoints.size(); ++i) {
        const auto& c = checked.checkpoints[i];
        EXPECT_EQ(c.messages, 4 * (i + 1));
        const ReplayReport prefix = replay(file.path(), c.messages);
        EXPECT_EQ(c.digest, prefix.digest) << "checkpoint " << i;
        EXPECT_EQ(c.live_orders, prefix.live_orders) << "checkpoint " << i;
    }
    EXPECT_EQ(checked.checkpoints.back().digest, checked.digest);

    // Feeding in segments gives the same result as one pass.
    EXPECT_EQ(checked.digest, plain.digest);
    EXPECT_TRUE(checked.counters == plain.counters);
    EXPECT_EQ(checked.feed.messages, plain.feed.messages);
    EXPECT_EQ(checked.feed.bytes, plain.feed.bytes);
    EXPECT_EQ(checked.feed.by_type, plain.feed.by_type);
    EXPECT_EQ(checked.feed.by_status, plain.feed.by_status);
    EXPECT_EQ(checked.live_orders, plain.live_orders);
    EXPECT_EQ(checked.peak_live_orders, plain.peak_live_orders);
    EXPECT_EQ(checked.bytes_read, plain.bytes_read);
}

TEST(ReplayRun, CheckpointsStopAtMaxMessages) {
    TempFile file(small_day().bytes());

    const ReplayReport r = replay(file.path(), 10, 4);

    EXPECT_EQ(r.feed.messages, 10u);
    ASSERT_EQ(r.checkpoints.size(), 2u);
    EXPECT_EQ(r.checkpoints[0].messages, 4u);
    EXPECT_EQ(r.checkpoints[1].messages, 8u);
    EXPECT_EQ(r.exit_code(), kExitOk);
}

TEST(ReplayRun, CheckpointLongerThanTheInputRecordsNothing) {
    TempFile file(small_day().bytes());
    const ReplayReport r = replay(file.path(), std::nullopt, 1'000);
    EXPECT_EQ(r.feed.messages, 12u);
    EXPECT_TRUE(r.checkpoints.empty());
}

TEST(ReplayRun, PrefixRunIsNotATruncation) {
    TempFile file(small_day().bytes());

    const ReplayReport r = replay(file.path(), 5);

    EXPECT_EQ(r.feed.messages, 5u);
    EXPECT_FALSE(r.feed.truncated_tail);
    EXPECT_EQ(r.exit_code(), kExitOk);
    EXPECT_EQ(r.live_orders, 2u);  // orders 1 and 2
}

TEST(ReplayRun, TruncatedTailFailsDataIntegrity) {
    ItchStream day = small_day();
    day.cut(3);
    TempFile file(day.bytes());

    const ReplayReport r = replay(file.path());

    EXPECT_EQ(r.feed.messages, 12u);
    EXPECT_TRUE(r.feed.truncated_tail);
    EXPECT_EQ(r.feed.tail_bytes, 3u);
    EXPECT_FALSE(r.data_ok());
    EXPECT_EQ(r.exit_code(), kExitDataIntegrity);
}

TEST(ReplayRun, RejectedFrameFailsDataIntegrity) {
    ItchStream day = small_day();
    day.raw(Bytes(10, std::byte{'Z'}));  // unknown type
    TempFile file(day.bytes());

    const ReplayReport r = replay(file.path());

    EXPECT_EQ(r.parse_errors(), 1u);
    EXPECT_FALSE(r.feed.truncated_tail);
    EXPECT_EQ(r.exit_code(), kExitDataIntegrity);
}

TEST(ReplayRun, BookAnomaliesAreCountedButDoNotFailTheRun) {
    ItchStream day = small_day();
    day.remove(1, 99).execute(1, 4, 1'000);  // unknown order; overfill
    TempFile file(day.bytes());

    const ReplayReport r = replay(file.path());

    EXPECT_EQ(r.counters.result(Operation::Delete, BookResult::UnknownOrder), 1u);
    EXPECT_EQ(r.counters.result(Operation::Execute, BookResult::Overfill), 1u);
    EXPECT_EQ(r.exit_code(), kExitOk);
}

TEST(ReplayRun, ReadsAPipeLikeAFile) {
    const ItchStream day = small_day();
    TempFile file(day.bytes());
    const ReplayReport from_file = replay(file.path());

    Pipe pipe;  // the whole stream fits in the pipe buffer, so no writer thread is needed
    pipe.write_in_pieces(day.bytes(), {5, 17, 3});
    pipe.close_write();
    const ReplayReport from_pipe = replay(pipe.read_path());

    EXPECT_FALSE(from_pipe.page_cache_before.has_value());
    EXPECT_EQ(from_pipe.feed.messages, from_file.feed.messages);
    EXPECT_EQ(from_pipe.digest, from_file.digest);
    EXPECT_TRUE(from_pipe.counters == from_file.counters);
    EXPECT_EQ(from_pipe.exit_code(), kExitOk);
}

TEST(ReplayRun, MissingFileThrows) {
    const auto missing = std::filesystem::temp_directory_path() / "rialtix_no_such_file.itch";
    EXPECT_THROW(replay(missing), std::system_error);
}

TEST(ReplayJson, HasSchemaOneAndEverySection) {
    TempFile file(small_day().bytes());
    const std::string json = rialtix::replay::to_json(replay(file.path(), std::nullopt, 4));

    EXPECT_EQ(json.rfind("{\n  \"schema\": 1,\n  \"tool\": \"rialtix_replay\",", 0), 0u);
    EXPECT_EQ(json.substr(json.size() - 2), "}\n");
    for (const std::string_view key : {"\"build\": {",
                                       "\"options\": {",
                                       "\"status\": {",
                                       "\"input\": {",
                                       "\"timing\": {",
                                       "\"messages\": {",
                                       "\"book\": {",
                                       "\"resources\": {",
                                       "\"checkpoints\": [",
                                       "\"total_wall_ns\": ",
                                       "\"read_ns\": ",
                                       "\"compute_ns\": ",
                                       "\"throughput_messages_per_s\": ",
                                       "\"peak_rss_bytes\": ",
                                       "\"peak_live_orders\": 3",
                                       "\"exit_code\": 0",
                                       "\"data_ok\": true",
                                       "\"max_messages\": null",
                                       "\"checkpoint_every\": 4",
                                       "\"book\": \"v1\"",
                                       "\"page_cache_before\": {",
                                       "\"A\": 4",
                                       "\"Event\": 10",
                                       "\"add\": {",
                                       "\"Overfill\": 0",
                                       "\"clock\": \"monotonic_raw\"",
                                       "\"git_commit\": "}) {
        EXPECT_NE(json.find(key), std::string::npos) << key;
    }
    // Digests are 0x + 16 hex digits, as strings.
    const std::size_t digest = json.find("\"digest\": \"0x");
    ASSERT_NE(digest, std::string::npos);
    EXPECT_EQ(json[digest + 13 + 16], '"');
}

TEST(ReplayJson, NullsEmptyArraysAndEscapes) {
    ReplayReport r;
    r.options.file = "odd \"name\"\\with\nbreak";
    const std::string json = rialtix::replay::to_json(r);

    EXPECT_NE(json.find(R"("file": "odd \"name\"\\with\nbreak")"), std::string::npos);
    EXPECT_NE(json.find("\"page_cache_before\": null"), std::string::npos);
    EXPECT_NE(json.find("\"checkpoints\": []"), std::string::npos);
    EXPECT_NE(json.find("\"by_type\": {}"), std::string::npos);
    EXPECT_NE(json.find("\"checkpoint_every\": null"), std::string::npos);
}

TEST(ReplayJson, WriteJsonFileWritesTheSameTextAndNoTempFile) {
    TempFile input(small_day().bytes());
    const ReplayReport r = replay(input.path());
    const auto path = std::filesystem::temp_directory_path() /
                      ("rialtix_report_" + std::to_string(::getpid()) + ".json");

    rialtix::replay::write_json_file(r, path);

    EXPECT_EQ(read_file(path), rialtix::replay::to_json(r));
    auto temporary = path;
    temporary += ".tmp";
    EXPECT_FALSE(std::filesystem::exists(temporary));
    std::filesystem::remove(path);
}

TEST(ReplayJson, WriteJsonFileFailsOnABadDirectory) {
    const ReplayReport r;
    EXPECT_THROW(rialtix::replay::write_json_file(r, "/nonexistent-dir/report.json"),
                 std::system_error);
}

}  // namespace
