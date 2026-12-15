#pragma once

// What one replay produced (docs/DESIGN.md §9.1, task 13): a text summary for people and a
// JSON report, `"schema": 1`, for tools and the Phase 2 service.
//
// Exit codes (DESIGN.md §2, decision 1): 0 ok, 1 usage, 2 input or I/O error, 3 data integrity
// failure. A report only decides between 0 and 3: data integrity fails on a truncated tail or
// any frame the parser rejects (Empty, UnknownType, BadLength, BadField). Book anomalies
// (UnknownOrder, ...) are counted and reported but do not change the exit code: the policy is
// "count and explain", not "fail".
//
// Schema 1 (every key is always present; values are null where they do not apply):
//   schema, tool,
//   build      {git_commit, build_type, compiler, cxx_flags, sanitizers, invariants}
//   options    {file, book, max_messages, checkpoint_every, track: [...], snapshots, depth}
//   status     {exit_code, data_ok, truncated_tail, tail_bytes, parse_errors}
//   input      {bytes_read, page_cache_before: {resident_bytes, file_bytes, resident_fraction}}
//   timing     {clock: "monotonic_raw", total_wall_ns, read_ns, compute_ns,
//               throughput_messages_per_s, read_throughput_bytes_per_s}
//   messages   {total, bytes, by_type: {"A": n, ...}, by_status: {"Event": n, ...}}
//   book       {live_orders, peak_live_orders, digest, results: {"add": {"Ok": n, ...}, ...},
//               no_instrument, undefined_instrument, directories, directory_repeats,
//               symbol_changes, crossed, locked}
//   resources  {peak_rss_bytes}
//   snapshots  null, or {lines, symbols: [{symbol, locate (null if never defined), lines}, ...]}
//   checkpoints [{messages, digest, live_orders}, ...]
// The track/snapshots/depth options and the snapshots section were added in task 14, before
// anything read schema 1.
// Digests are strings ("0x" + 16 hex digits): JSON numbers lose precision above 2^53 in many
// readers.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "book/book_manager.hpp"
#include "core/types.hpp"
#include "io/page_cache.hpp"
#include "itch/feed.hpp"
#include "replay/options.hpp"

namespace rialtix::replay {

inline constexpr int kExitOk = 0;
inline constexpr int kExitUsage = 1;
inline constexpr int kExitInput = 2;
inline constexpr int kExitDataIntegrity = 3;

struct Checkpoint {
    std::uint64_t messages = 0;
    std::uint64_t digest = 0;
    std::uint64_t live_orders = 0;
};

// One --track symbol and what the snapshot run found for it.
struct TrackedSymbol {
    std::string symbol;
    std::optional<core::InstrumentId> locate;  // from the symbol's R message; nullopt if none came
    std::uint64_t lines = 0;                   // snapshot lines written for it

    bool operator==(const TrackedSymbol&) const = default;
};

struct SnapshotSummary {
    std::uint64_t lines = 0;
    std::vector<TrackedSymbol> symbols;  // in --track order
};

struct ReplayReport {
    ReplayOptions options;
    std::optional<io::PageCacheResidency> page_cache_before;  // nullopt for stdin or a pipe
    std::uint64_t bytes_read = 0;
    itch::FeedStats feed;
    book::BookCounters counters;
    std::uint64_t live_orders = 0;
    std::uint64_t peak_live_orders = 0;
    std::uint64_t digest = 0;
    std::vector<Checkpoint> checkpoints;
    std::optional<SnapshotSummary> snapshots;  // set when --snapshots was given
    std::uint64_t peak_rss_bytes = 0;

    std::uint64_t compute_ns() const noexcept {
        return feed.wall_ns > feed.read_ns ? feed.wall_ns - feed.read_ns : 0;
    }
    // Frames the parser rejected: Empty, UnknownType, BadLength, BadField.
    std::uint64_t parse_errors() const noexcept;
    bool data_ok() const noexcept { return parse_errors() == 0 && !feed.truncated_tail; }
    int exit_code() const noexcept { return data_ok() ? kExitOk : kExitDataIntegrity; }
};

// The JSON report, schema 1, pretty-printed, ending in a newline.
std::string to_json(const ReplayReport& report);

// Writes to_json() to `path` through a temporary file and a rename, so a reader never sees a
// half-written report. Throws std::system_error on failure.
void write_json_file(const ReplayReport& report, const std::filesystem::path& path);

// The human-readable summary.
void write_text(const ReplayReport& report, std::FILE* out);

// Build information, one item per line (for --version).
void write_version(std::FILE* out);

// True if this build's timings may be used as benchmarks: a Release build with no sanitizers
// and no invariant checks (DESIGN.md §9.2).
bool is_benchmark_build() noexcept;

}  // namespace rialtix::replay
