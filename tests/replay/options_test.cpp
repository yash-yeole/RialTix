// replay::parse_args: every option, defaults, --help/--version, and each kind of bad command
// line (which must throw UsageError, so main() exits with code 1).

#include "replay/options.hpp"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace {

using rialtix::replay::Action;
using rialtix::replay::BookKind;
using rialtix::replay::parse_args;
using rialtix::replay::ParsedArgs;
using rialtix::replay::UsageError;

ParsedArgs parse(std::initializer_list<std::string_view> args) {
    const std::vector<std::string_view> list(args);
    return parse_args(list);
}

TEST(ReplayOptions, FileAloneTakesDefaults) {
    const ParsedArgs parsed = parse({"--file", "day.itch"});
    EXPECT_EQ(parsed.action, Action::Run);
    EXPECT_EQ(parsed.options.file, "day.itch");
    EXPECT_EQ(parsed.options.book, BookKind::V1);
    EXPECT_FALSE(parsed.options.max_messages.has_value());
    EXPECT_FALSE(parsed.options.checkpoint_every.has_value());
    EXPECT_TRUE(parsed.options.report_path.empty());
}

TEST(ReplayOptions, EveryOptionInAnyOrder) {
    const ParsedArgs parsed = parse({"--report", "out.json", "--checkpoint-every", "1000000",
                                     "--book", "v2", "--max-messages", "10000000", "--file", "-"});
    EXPECT_EQ(parsed.action, Action::Run);
    EXPECT_EQ(parsed.options.file, "-");
    EXPECT_EQ(parsed.options.book, BookKind::V2);
    EXPECT_EQ(parsed.options.max_messages, 10'000'000u);
    EXPECT_EQ(parsed.options.checkpoint_every, 1'000'000u);
    EXPECT_EQ(parsed.options.report_path, "out.json");
}

TEST(ReplayOptions, LargestCountIsAccepted) {
    const ParsedArgs parsed = parse({"--file", "f", "--max-messages", "18446744073709551615"});
    EXPECT_EQ(parsed.options.max_messages, 18'446'744'073'709'551'615u);
}

TEST(ReplayOptions, HelpAndVersionWinWhereverTheyAppear) {
    EXPECT_EQ(parse({"--help"}).action, Action::Help);
    EXPECT_EQ(parse({"-h"}).action, Action::Help);
    EXPECT_EQ(parse({"--version"}).action, Action::Version);
    EXPECT_EQ(parse({"--file", "f", "--version"}).action, Action::Version);
    // Stops at --help, so what follows is not checked.
    EXPECT_EQ(parse({"--help", "--bogus"}).action, Action::Help);
}

TEST(ReplayOptions, MissingFileIsAUsageError) {
    EXPECT_THROW(parse({}), UsageError);
    EXPECT_THROW(parse({"--book", "v1"}), UsageError);
}

TEST(ReplayOptions, UnknownArgumentsAreUsageErrors) {
    EXPECT_THROW(parse({"--file", "f", "--bogus"}), UsageError);
    EXPECT_THROW(parse({"day.itch"}), UsageError);  // a bare path needs --file
    EXPECT_THROW(parse({"--file=f"}), UsageError);
}

TEST(ReplayOptions, OptionWithoutValueIsAUsageError) {
    for (const std::string_view option :
         {"--file", "--book", "--max-messages", "--checkpoint-every", "--report"}) {
        EXPECT_THROW(parse({option}), UsageError) << option;
    }
}

TEST(ReplayOptions, BadValuesAreUsageErrors) {
    EXPECT_THROW(parse({"--file", ""}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--report", ""}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--book", "v3"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--book", "V1"}), UsageError);
    for (const std::string_view bad :
         {"0", "-1", "+5", "12x", "", " 7", "1e6", "0x10", "18446744073709551616"}) {
        EXPECT_THROW(parse({"--file", "f", "--max-messages", bad}), UsageError) << bad;
        EXPECT_THROW(parse({"--file", "f", "--checkpoint-every", bad}), UsageError) << bad;
    }
}

TEST(ReplayOptions, RepeatedOptionsAreUsageErrors) {
    EXPECT_THROW(parse({"--file", "a", "--file", "b"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--book", "v1", "--book", "v1"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--max-messages", "5", "--max-messages", "5"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--checkpoint-every", "5", "--checkpoint-every", "6"}),
                 UsageError);
    EXPECT_THROW(parse({"--file", "f", "--report", "a", "--report", "b"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--track", "A", "--track", "B", "--snapshots", "s"}),
                 UsageError);
    EXPECT_THROW(parse({"--file", "f", "--track", "A", "--snapshots", "s", "--snapshots", "t"}),
                 UsageError);
    EXPECT_THROW(
        parse({"--file", "f", "--track", "A", "--snapshots", "s", "--depth", "3", "--depth", "3"}),
        UsageError);
}

TEST(ReplayOptions, TrackSnapshotsAndDepth) {
    const ParsedArgs parsed =
        parse({"--file", "f", "--track", "AAPL,BRK.A,ZVZZT", "--snapshots", "snap.txt"});
    EXPECT_EQ(parsed.options.track, (std::vector<std::string>{"AAPL", "BRK.A", "ZVZZT"}));
    EXPECT_EQ(parsed.options.snapshots_path, "snap.txt");
    EXPECT_EQ(parsed.options.depth, rialtix::replay::kDefaultDepth);

    const ParsedArgs deep =
        parse({"--depth", "1000", "--snapshots", "s", "--track", "ABCDEFGH", "--file", "f"});
    EXPECT_EQ(deep.options.depth, 1000u);
    EXPECT_EQ(deep.options.track, (std::vector<std::string>{"ABCDEFGH"}));
}

TEST(ReplayOptions, TrackSnapshotsAndDepthErrors) {
    // They go together; --depth needs --snapshots.
    EXPECT_THROW(parse({"--file", "f", "--track", "AAPL"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--snapshots", "s"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--depth", "5"}), UsageError);
    // Snapshots cannot go to stdout, which carries the report.
    EXPECT_THROW(parse({"--file", "f", "--track", "A", "--snapshots", "-"}), UsageError);
    EXPECT_THROW(parse({"--file", "f", "--track", "A", "--snapshots", ""}), UsageError);
    for (const std::string_view depth : {"0", "1001", "x"}) {
        EXPECT_THROW(parse({"--file", "f", "--track", "A", "--snapshots", "s", "--depth", depth}),
                     UsageError)
            << depth;
    }
    for (const std::string_view track :
         {"", ",", "A,", ",A", "A,,B", "ABCDEFGHI", "A B", "A|B", "AAPL,AAPL", "A\tB"}) {
        EXPECT_THROW(parse({"--file", "f", "--track", track, "--snapshots", "s"}), UsageError)
            << "'" << track << "'";
    }
}

}  // namespace
