#include "replay/options.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>

using namespace std;

// to_string must stay std::to_string in this file: inside rialtix::replay, an unqualified
// to_string finds replay::to_string(BookKind) first and never looks at std's.

namespace rialtix::replay {

namespace {

uint64_t positive_number(string_view option, string_view text) {
    uint64_t value = 0;
    const auto [end, error] = from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != errc{} || end != text.data() + text.size() || value == 0) {
        throw UsageError(string(option) + ": not a positive whole number: '" + string(text) + "'");
    }
    return value;
}

// "AAPL,MSFT" -> {"AAPL", "MSFT"}. Each symbol is 1 to 8 printable characters other than space,
// comma and '|' (the snapshot field separator), compared exactly (ITCH symbols are upper case);
// a repeat is an error.
vector<string> symbol_list(string_view text) {
    vector<string> symbols;
    size_t start = 0;
    while (true) {
        const size_t comma = text.find(',', start);
        const string_view item =
            text.substr(start, comma == string_view::npos ? string_view::npos : comma - start);
        if (item.empty() || item.size() > kMaxSymbolLength) {
            throw UsageError("--track: each symbol must be 1 to " +
                             std::to_string(kMaxSymbolLength) + " characters: '" + string(text) +
                             "'");
        }
        for (const char c : item) {
            if (c <= ' ' || c > '~' || c == '|') {
                throw UsageError("--track: symbol '" + string(item) +
                                 "' has a space, '|' or a non-printable character");
            }
        }
        if (find(symbols.begin(), symbols.end(), item) != symbols.end()) {
            throw UsageError("--track: symbol '" + string(item) + "' given twice");
        }
        symbols.emplace_back(item);
        if (comma == string_view::npos) {
            return symbols;
        }
        start = comma + 1;
    }
}

}  // namespace

string_view usage() noexcept {
    return "usage: rialtix_replay --file <path | -> [--book v1|v2] [--max-messages N]\n"
           "                      [--checkpoint-every N] [--report <file.json>]\n"
           "                      [--track SYM[,SYM...] --snapshots <file> [--depth N]]\n"
           "       rialtix_replay --version | --help\n"
           "\n"
           "  --file              ITCH 5.0 file to replay; '-' reads stdin\n"
           "  --book              order book implementation (default v1)\n"
           "  --max-messages      stop after N frames (a prefix run)\n"
           "  --checkpoint-every  record the book digest after every N frames\n"
           "  --report            also write the full report as JSON (schema 1)\n"
           "  --track             symbols to snapshot (needs --snapshots)\n"
           "  --snapshots         write a snapshot line after every order message for a tracked\n"
           "                      symbol (format: docs/itch-notes.md section 9)\n"
           "  --depth             levels per side in each snapshot line (default 5, max 1000)\n"
           "\n"
           "exit codes: 0 ok, 1 usage, 2 input or I/O error, 3 data integrity failure\n";
}

ParsedArgs parse_args(span<const string_view> args) {
    ParsedArgs parsed;
    ReplayOptions& o = parsed.options;
    bool seen_file = false;
    bool seen_book = false;
    bool seen_report = false;
    bool seen_track = false;
    bool seen_snapshots = false;
    bool seen_depth = false;

    for (size_t i = 0; i < args.size(); ++i) {
        const string_view arg = args[i];
        if (arg == "--help" || arg == "-h") {
            parsed.action = Action::Help;
            return parsed;
        }
        if (arg == "--version") {
            parsed.action = Action::Version;
            return parsed;
        }

        // Every other option takes exactly one value.
        if (arg != "--file" && arg != "--book" && arg != "--max-messages" &&
            arg != "--checkpoint-every" && arg != "--report" && arg != "--track" &&
            arg != "--snapshots" && arg != "--depth") {
            throw UsageError("unknown argument '" + string(arg) + "'");
        }
        if (i + 1 == args.size()) {
            throw UsageError(string(arg) + " needs a value");
        }
        const string_view value = args[++i];
        const auto once = [&arg](bool& seen) {
            if (seen) {
                throw UsageError(string(arg) + " given twice");
            }
            seen = true;
        };

        if (arg == "--file") {
            once(seen_file);
            if (value.empty()) {
                throw UsageError("--file: empty path");
            }
            o.file = value;
        } else if (arg == "--book") {
            once(seen_book);
            if (value == "v1") {
                o.book = BookKind::V1;
            } else if (value == "v2") {
                o.book = BookKind::V2;
            } else {
                throw UsageError("--book must be v1 or v2, not '" + string(value) + "'");
            }
        } else if (arg == "--max-messages") {
            if (o.max_messages) {
                throw UsageError("--max-messages given twice");
            }
            o.max_messages = positive_number(arg, value);
        } else if (arg == "--checkpoint-every") {
            if (o.checkpoint_every) {
                throw UsageError("--checkpoint-every given twice");
            }
            o.checkpoint_every = positive_number(arg, value);
        } else if (arg == "--report") {
            once(seen_report);
            if (value.empty()) {
                throw UsageError("--report: empty path");
            }
            o.report_path = value;
        } else if (arg == "--track") {
            once(seen_track);
            o.track = symbol_list(value);
        } else if (arg == "--snapshots") {
            once(seen_snapshots);
            if (value.empty() || value == "-") {
                throw UsageError("--snapshots needs a file path (stdout carries the report)");
            }
            o.snapshots_path = value;
        } else {  // --depth
            once(seen_depth);
            const uint64_t depth = positive_number(arg, value);
            if (depth > kMaxDepth) {
                throw UsageError("--depth: at most " + std::to_string(kMaxDepth));
            }
            o.depth = static_cast<size_t>(depth);
        }
    }

    if (!seen_file) {
        throw UsageError("--file is required");
    }
    if (seen_track != seen_snapshots) {
        throw UsageError("--track and --snapshots go together");
    }
    if (seen_depth && !seen_snapshots) {
        throw UsageError("--depth applies to --snapshots only");
    }
    return parsed;
}

}  // namespace rialtix::replay
