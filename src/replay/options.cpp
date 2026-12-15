#include "replay/options.hpp"

#include <charconv>
#include <system_error>

using namespace std;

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

}  // namespace

string_view usage() noexcept {
    return "usage: rialtix_replay --file <path | -> [--book v1|v2] [--max-messages N]\n"
           "                      [--checkpoint-every N] [--report <file.json>]\n"
           "       rialtix_replay --version | --help\n"
           "\n"
           "  --file              ITCH 5.0 file to replay; '-' reads stdin\n"
           "  --book              order book implementation (default v1)\n"
           "  --max-messages      stop after N frames (a prefix run)\n"
           "  --checkpoint-every  record the book digest after every N frames\n"
           "  --report            also write the full report as JSON (schema 1)\n"
           "\n"
           "exit codes: 0 ok, 1 usage, 2 input or I/O error, 3 data integrity failure\n";
}

ParsedArgs parse_args(span<const string_view> args) {
    ParsedArgs parsed;
    ReplayOptions& o = parsed.options;
    bool seen_file = false;
    bool seen_book = false;
    bool seen_report = false;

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
            arg != "--checkpoint-every" && arg != "--report") {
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
        } else {  // --report
            once(seen_report);
            if (value.empty()) {
                throw UsageError("--report: empty path");
            }
            o.report_path = value;
        }
    }

    if (!seen_file) {
        throw UsageError("--file is required");
    }
    return parsed;
}

}  // namespace rialtix::replay
