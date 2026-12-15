#pragma once

// Command line of rialtix_replay (docs/DESIGN.md §2 decision 1, tasks 13 and 14).
//
//   rialtix_replay --file <path | -> [--book v1|v2] [--max-messages N]
//                  [--checkpoint-every N] [--report <file.json>]
//                  [--track SYM[,SYM...] --snapshots <file> [--depth N]]
//   rialtix_replay --version | --help
//
// Parsing is pure (no I/O), so it is unit-tested directly. A bad command line throws
// UsageError; main() turns that into exit code 1.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rialtix::replay {

enum class BookKind : std::uint8_t { V1, V2 };

constexpr std::string_view to_string(BookKind book) noexcept {
    return book == BookKind::V1 ? "v1" : "v2";
}

// Snapshot depth: levels per side in each snapshot line (docs/itch-notes.md §9).
inline constexpr std::size_t kDefaultDepth = 5;
inline constexpr std::size_t kMaxDepth = 1'000;
// A symbol is 1 to 8 characters (the width of the ITCH stock field).
inline constexpr std::size_t kMaxSymbolLength = 8;

struct ReplayOptions {
    std::string file;                               // a path, or "-" for stdin
    BookKind book = BookKind::V1;                   // --book
    std::optional<std::uint64_t> max_messages;      // --max-messages: a prefix run
    std::optional<std::uint64_t> checkpoint_every;  // --checkpoint-every: digest every N frames
    std::string report_path;                        // --report: JSON report; empty = none
    std::vector<std::string> track;                 // --track: symbols to snapshot, in order
    std::string snapshots_path;                     // --snapshots: snapshot lines; empty = none
    std::size_t depth = kDefaultDepth;              // --depth: levels per side per line

    bool operator==(const ReplayOptions&) const = default;
};

enum class Action : std::uint8_t { Run, Help, Version };

struct ParsedArgs {
    Action action = Action::Run;
    ReplayOptions options;
};

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// `args` excludes the program name. Throws UsageError.
ParsedArgs parse_args(std::span<const std::string_view> args);

std::string_view usage() noexcept;

}  // namespace rialtix::replay
