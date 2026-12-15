// rialtix_replay: replays an ITCH 5.0 file through the order books and reports counts, timing,
// the final book digest and peak memory (docs/DESIGN.md §2 decision 1, §9.1, task 13).
//
// stdout: the text report. stderr: anomaly lines (the first 20 of each kind), notes, errors.
// --report also writes the JSON report (schema 1). Exit codes: 0 ok, 1 usage, 2 input or I/O
// error, 3 data integrity failure (rejected frames or a truncated tail).

#include <cstdio>
#include <exception>
#include <string_view>
#include <vector>

#include "book/order_book_v1.hpp"
#include "replay/options.hpp"
#include "replay/report.hpp"
#include "replay/run.hpp"

using namespace std;
namespace replay = rialtix::replay;

namespace {

void print(FILE* out, string_view text) {
    fwrite(text.data(), 1, text.size(), out);
}

}  // namespace

int main(int argc, char** argv) {
    const vector<string_view> args(argv + (argc > 0 ? 1 : 0), argv + argc);

    replay::ParsedArgs parsed;
    try {
        parsed = replay::parse_args(args);
    } catch (const replay::UsageError& e) {
        fprintf(stderr, "error: %s\n\n", e.what());
        print(stderr, replay::usage());
        return replay::kExitUsage;
    }
    if (parsed.action == replay::Action::Help) {
        print(stdout, replay::usage());
        return replay::kExitOk;
    }
    if (parsed.action == replay::Action::Version) {
        replay::write_version(stdout);
        return replay::kExitOk;
    }

    const replay::ReplayOptions& options = parsed.options;
    if (options.book == replay::BookKind::V2) {
        fprintf(stderr, "error: --book v2 is not built yet (Phase 1 tasks 20-21)\n");
        return replay::kExitUsage;
    }
    if (!replay::is_benchmark_build()) {
        fprintf(stderr,
                "note: not a benchmark build (Debug, sanitizers or invariant checks): "
                "timings are for information only\n");
    }

    replay::ReplayReport report;
    try {
        report = replay::run<rialtix::book::OrderBookV1>(options);
    } catch (const exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return replay::kExitInput;
    }

    replay::write_text(report, stdout);
    fflush(stdout);
    if (report.snapshots) {
        for (const replay::TrackedSymbol& t : report.snapshots->symbols) {
            if (!t.locate) {
                fprintf(stderr, "warning: --track %s: no R message defines this symbol\n",
                        t.symbol.c_str());
            }
        }
    }
    if (!options.report_path.empty()) {
        try {
            replay::write_json_file(report, options.report_path);
        } catch (const exception& e) {
            fprintf(stderr, "error: %s\n", e.what());
            return replay::kExitInput;
        }
    }
    return report.exit_code();
}
