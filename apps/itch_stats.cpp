// rialtix_itch_stats: one pass over an ITCH 5.0 file. Counts every message type, times the
// parse, and checks the whole day for data integrity (docs/DESIGN.md task 11, gate V.2):
//
//   1. framing and lengths: no Empty, UnknownType, BadLength or BadField frames
//   2. the input ends on a frame boundary (no truncated tail)
//   3. the stock field of every A/F equals the symbol its locate got from R
//   4. S event codes arrive in the order O S Q M E C
//   5. the last message is S with event code C (End of Messages)
//   6. timestamps never decrease
//
// Usage: rialtix_itch_stats [--parse-only] [--max-messages N] <file | ->
//   --parse-only     no checks 3-6: measures parse-only throughput (DESIGN.md §9.1)
//   --max-messages   read only the first N frames; checks that need the whole day are skipped
// Exit codes (DESIGN.md §2): 0 all checks pass, 1 usage, 2 input/IO error, 3 a check failed.

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/endian.hpp"
#include "core/events.hpp"
#include "core/types.hpp"
#include "io/file_reader.hpp"
#include "itch/feed.hpp"
#include "itch/messages.hpp"
#include "itch/parser.hpp"
#include "rialtix/build_info.hpp"
#include "stats/clock.hpp"

using namespace std;
namespace core = rialtix::core;
namespace itch = rialtix::itch;
namespace spec = rialtix::itch::spec;

namespace {

constexpr int kExitOk = 0;
constexpr int kExitUsage = 1;
constexpr int kExitInput = 2;
constexpr int kExitCheckFailed = 3;

constexpr string_view kUsage =
    "usage: rialtix_itch_stats [--parse-only] [--max-messages N] <file | ->\n";

struct Options {
    string input;
    bool parse_only = false;
    uint64_t max_messages = numeric_limits<uint64_t>::max();
};

// ---- Output helpers ------------------------------------------------------------------------

string with_commas(uint64_t value) {
    string digits = to_string(value);
    string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i != 0 && (digits.size() - i) % 3 == 0) {
            out += ',';
        }
        out += digits[i];
    }
    return out;
}

string printable(char c) {
    if (c >= 0x20 && c < 0x7f) {
        return string(1, c);
    }
    char hex[8];
    snprintf(hex, sizeof hex, "0x%02x", static_cast<unsigned char>(c));
    return hex;
}

string_view type_name(char type) {
    switch (type) {
        case 'S':
            return "System Event";
        case 'R':
            return "Stock Directory";
        case 'H':
            return "Stock Trading Action";
        case 'Y':
            return "Reg SHO Restriction";
        case 'L':
            return "Market Participant Position";
        case 'V':
            return "MWCB Decline Level";
        case 'W':
            return "MWCB Status";
        case 'K':
            return "IPO Quoting Period Update";
        case 'J':
            return "LULD Auction Collar";
        case 'h':
            return "Operational Halt";
        case 'A':
            return "Add Order";
        case 'F':
            return "Add Order with MPID";
        case 'E':
            return "Order Executed";
        case 'C':
            return "Order Executed with Price";
        case 'X':
            return "Order Cancel";
        case 'D':
            return "Order Delete";
        case 'U':
            return "Order Replace";
        case 'P':
            return "Trade (non-cross)";
        case 'Q':
            return "Cross Trade";
        case 'B':
            return "Broken Trade";
        case 'I':
            return "NOII";
        case 'N':
            return "Retail Interest (RPII)";
        case 'O':
            return "Direct Listing with Capital Raise";
        default:
            return "(not an ITCH 5.0 type)";
    }
}

// 34200123456789 -> "09:30:00.123456789"
string time_of_day(uint64_t ns) {
    const uint64_t seconds = ns / 1'000'000'000;
    char text[32];
    snprintf(text, sizeof text, "%02llu:%02llu:%02llu.%09llu",
             static_cast<unsigned long long>(seconds / 3600),
             static_cast<unsigned long long>(seconds / 60 % 60),
             static_cast<unsigned long long>(seconds % 60),
             static_cast<unsigned long long>(ns % 1'000'000'000));
    return text;
}

string symbol_text(const core::Symbol& symbol) {
    string text(symbol.chars.begin(), symbol.chars.end());
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    return text;
}

// ---- Sinks ---------------------------------------------------------------------------------

// Receives every event and does nothing: what is left is the cost of framing and parsing.
struct NullSink {
    template <class Event>
    void on(const Event&) noexcept {}
};

// Checks 3-6. As a sink it learns each locate's symbol from the parser's decoded R events; as
// a frame observer it reads the raw fields the parser drops (S event codes, A/F stock field)
// and every message's timestamp.
class DayChecker {
public:
    DayChecker() : symbols_(kLocates), bound_(kLocates, false) {}

    void on(const core::InstrumentDirectory& e) {
        ++directories_;
        if (bound_[e.instrument] && directory_rebinds_++ == 0) {
            // run_feed calls the sink before the observer, so this frame's index is next_index_.
            first_rebind_ = {next_index_, e.instrument, symbols_[e.instrument], e.symbol};
        }
        bound_[e.instrument] = true;
        symbols_[e.instrument] = e.symbol;
        max_locate_ = max<unsigned>(max_locate_, e.instrument);
    }

    template <class Event>
    void on(const Event&) noexcept {}

    void on_frame(span<const byte> m, itch::ParseStatus status) {
        index_ = next_index_++;  // position in the file, counting every frame
        // Only well-formed frames have a header to read; the others are counted by run_feed.
        if (status != itch::ParseStatus::Event && status != itch::ParseStatus::Ignored) {
            return;
        }
        const char type = to_integer<char>(m[spec::kTypeOffset]);
        const uint64_t ts =
            core::load_be<uint64_t, spec::kTimestampSize>(m.data() + spec::kTimestampOffset);

        if (frames_ == 0) {
            first_ts_ = ts;
        } else if (ts < last_ts_) {
            if (ts_decreases_++ == 0) {
                first_decrease_ = {index_, last_ts_, ts};
            }
        }
        last_ts_ = ts;
        ++frames_;
        last_type_ = type;
        last_code_ = '\0';

        if (type == spec::SystemEvent::kType) {
            last_code_ = to_integer<char>(m[spec::SystemEvent::kEventCode]);
            s_codes_ += last_code_;
        } else if (type == spec::AddOrder::kType || type == spec::AddOrderMpid::kType) {
            check_stock(m);
        }
    }

    void report(bool whole_day, bool& all_passed) const {
        printf("\nInstruments\n");
        printf("  R messages                 %s\n", with_commas(directories_).c_str());
        printf("  R rebinding a locate       %s\n", with_commas(directory_rebinds_).c_str());
        if (directory_rebinds_ != 0) {
            printf("         first: frame %s, locate %u, was '%s', now '%s'\n",
                   with_commas(first_rebind_.frame).c_str(), first_rebind_.locate,
                   symbol_text(first_rebind_.expected).c_str(),
                   symbol_text(first_rebind_.found).c_str());
        }
        printf("  highest locate             %u\n", max_locate_);
        printf("  first timestamp            %s\n", time_of_day(first_ts_).c_str());
        printf("  last timestamp             %s\n", time_of_day(last_ts_).c_str());

        const uint64_t adds = stock_matches_ + stock_mismatches_ + adds_without_directory_;
        const bool stock_ok = stock_mismatches_ == 0 && adds_without_directory_ == 0;
        verdict(stock_ok, all_passed,
                "A/F stock field equals its locate's R symbol: " + with_commas(stock_matches_) +
                    " of " + with_commas(adds) + " (" + with_commas(adds_without_directory_) +
                    " with no R before them)");
        if (stock_mismatches_ != 0) {
            printf("         first mismatch: frame %s, locate %u, R says '%s', A/F says '%s'\n",
                   with_commas(first_mismatch_.frame).c_str(), first_mismatch_.locate,
                   symbol_text(first_mismatch_.expected).c_str(),
                   symbol_text(first_mismatch_.found).c_str());
        }

        const bool ts_ok = ts_decreases_ == 0;
        verdict(ts_ok, all_passed,
                "timestamps never decrease (" + with_commas(ts_decreases_) + " decreases)");
        if (!ts_ok) {
            printf("         first decrease: frame %s, %s after %s\n",
                   with_commas(first_decrease_.frame).c_str(),
                   time_of_day(first_decrease_.to).c_str(),
                   time_of_day(first_decrease_.from).c_str());
        }

        if (!whole_day) {
            printf("  [SKIP] S event order and last message (prefix run)\n");
            return;
        }
        verdict(s_codes_ == "OSQMEC", all_passed,
                "S events in order O S Q M E C (seen: " + spaced(s_codes_) + ")");
        verdict(last_type_ == 'S' && last_code_ == 'C', all_passed,
                "last message is S with event code C (seen: " + printable(last_type_) +
                    (last_type_ == 'S' ? " " + printable(last_code_) : string()) + ")");
    }

private:
    static constexpr size_t kLocates = 65'536;

    // A symbol that differs from what was expected (for a rebind: the old and the new symbol).
    struct Mismatch {
        uint64_t frame = 0;
        unsigned locate = 0;
        core::Symbol expected{};
        core::Symbol found{};
    };
    struct Decrease {
        uint64_t frame = 0;
        uint64_t from = 0;
        uint64_t to = 0;
    };

    void check_stock(span<const byte> m) {
        const auto locate = core::load_be<uint16_t>(m.data() + spec::kLocateOffset);
        if (!bound_[locate]) {
            ++adds_without_directory_;
            return;
        }
        core::Symbol found{};
        memcpy(found.chars.data(), m.data() + spec::AddOrder::kStock, found.chars.size());
        if (found == symbols_[locate]) {
            ++stock_matches_;
        } else if (stock_mismatches_++ == 0) {
            first_mismatch_ = {index_, locate, symbols_[locate], found};
        }
    }

    static string spaced(const string& codes) {
        string out;
        for (const char c : codes) {
            if (!out.empty()) {
                out += ' ';
            }
            out += printable(c);
        }
        return out.empty() ? "none" : out;
    }

    static void verdict(bool ok, bool& all_passed, const string& text) {
        printf("  [%s] %s\n", ok ? "PASS" : "FAIL", text.c_str());
        all_passed = all_passed && ok;
    }

    vector<core::Symbol> symbols_;
    vector<bool> bound_;
    uint64_t directories_ = 0;
    uint64_t directory_rebinds_ = 0;
    Mismatch first_rebind_;
    unsigned max_locate_ = 0;

    uint64_t next_index_ = 0;
    uint64_t index_ = 0;   // file position of the frame being checked
    uint64_t frames_ = 0;  // well-formed frames seen
    uint64_t first_ts_ = 0;
    uint64_t last_ts_ = 0;
    uint64_t ts_decreases_ = 0;
    Decrease first_decrease_;

    string s_codes_;
    char last_type_ = '\0';
    char last_code_ = '\0';

    uint64_t stock_matches_ = 0;
    uint64_t stock_mismatches_ = 0;
    uint64_t adds_without_directory_ = 0;
    Mismatch first_mismatch_;
};

// ---- Report --------------------------------------------------------------------------------

void print_header(const Options& options) {
    namespace bi = rialtix::build_info;
    printf("rialtix_itch_stats  commit %.*s  %.*s  %.*s\n", static_cast<int>(bi::git_commit.size()),
           bi::git_commit.data(), static_cast<int>(bi::build_type.size()), bi::build_type.data(),
           static_cast<int>(bi::compiler.size()), bi::compiler.data());
    printf("input   %s\n", options.input == "-" ? "stdin" : options.input.c_str());
    printf("mode    %s%s\n", options.parse_only ? "parse-only" : "parse + checks",
           options.max_messages == numeric_limits<uint64_t>::max()
               ? ""
               : (", first " + with_commas(options.max_messages) + " frames").c_str());
}

void print_feed(const itch::FeedStats& s) {
    const double wall_s = static_cast<double>(s.wall_ns) / 1e9;
    const double read_s = static_cast<double>(s.read_ns) / 1e9;
    const double compute_s = wall_s - read_s;
    printf("\nmessages         %s\n", with_commas(s.messages).c_str());
    printf("bytes            %s\n", with_commas(s.bytes).c_str());
    printf("clock            %s\n", string(rialtix::stats::MonotonicRawClock::kName).c_str());
    printf("total_wall_time  %8.3f s\n", wall_s);
    printf("read_time        %8.3f s   (%.0f MB/s)\n", read_s,
           read_s > 0 ? static_cast<double>(s.bytes) / 1e6 / read_s : 0.0);
    printf("compute_time     %8.3f s\n", compute_s);
    printf("throughput       %8.1f M messages/s of compute_time\n",
           compute_s > 0 ? static_cast<double>(s.messages) / 1e6 / compute_s : 0.0);

    printf("\nMessages by type\n");
    for (size_t t = 0; t < s.by_type.size(); ++t) {
        if (s.by_type[t] != 0) {
            const char type = static_cast<char>(t);
            printf("  %-4s %-34.*s %15s\n", printable(type).c_str(),
                   static_cast<int>(type_name(type).size()), type_name(type).data(),
                   with_commas(s.by_type[t]).c_str());
        }
    }

    printf("\nParser statuses\n");
    for (size_t i = 0; i < itch::kParseStatusCount; ++i) {
        const string_view name = itch::to_string(static_cast<itch::ParseStatus>(i));
        printf("  %-12.*s %15s\n", static_cast<int>(name.size()), name.data(),
               with_commas(s.by_status[i]).c_str());
    }
}

// Checks 1 and 2, from run_feed's own counts.
void check_framing(const itch::FeedStats& s, bool& all_passed) {
    using itch::ParseStatus;
    const auto count = [&s](ParseStatus status) {
        return s.by_status[static_cast<size_t>(status)];
    };
    const uint64_t bad = count(ParseStatus::Empty) + count(ParseStatus::UnknownType) +
                         count(ParseStatus::BadLength) + count(ParseStatus::BadField);
    printf("\nChecks\n");
    printf("  [%s] no Empty, UnknownType, BadLength or BadField frames (%s found)\n",
           bad == 0 ? "PASS" : "FAIL", with_commas(bad).c_str());
    printf("  [%s] input ends on a frame boundary%s\n", s.truncated_tail ? "FAIL" : "PASS",
           s.truncated_tail ? (" (truncated: " + with_commas(s.tail_bytes) + " bytes left)").c_str()
                            : "");
    all_passed = all_passed && bad == 0 && !s.truncated_tail;
}

// ---- Arguments -----------------------------------------------------------------------------

// Returns false on a usage error (message already printed).
bool parse_args(int argc, char** argv, Options& options) {
    const span<char*> args(argv + 1, static_cast<size_t>(argc - 1));
    for (size_t i = 0; i < args.size(); ++i) {
        const string_view arg = args[i];
        if (arg == "--parse-only") {
            options.parse_only = true;
        } else if (arg == "--max-messages") {
            if (i + 1 == args.size()) {
                fprintf(stderr, "--max-messages needs a number\n%.*s",
                        static_cast<int>(kUsage.size()), kUsage.data());
                return false;
            }
            const string_view value = args[++i];
            const auto [end, error] =
                from_chars(value.data(), value.data() + value.size(), options.max_messages);
            if (error != errc{} || end != value.data() + value.size() ||
                options.max_messages == 0) {
                fprintf(stderr, "--max-messages: not a positive number: %s\n", args[i]);
                return false;
            }
        } else if (arg.size() > 1 && arg.starts_with("-")) {
            fprintf(stderr, "unknown option %s\n%.*s", args[i], static_cast<int>(kUsage.size()),
                    kUsage.data());
            return false;
        } else if (options.input.empty()) {
            options.input = arg;
        } else {
            fprintf(stderr, "only one input file\n%.*s", static_cast<int>(kUsage.size()),
                    kUsage.data());
            return false;
        }
    }
    if (options.input.empty()) {
        fprintf(stderr, "%.*s", static_cast<int>(kUsage.size()), kUsage.data());
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    if (argc == 2 && (string_view(argv[1]) == "--help" || string_view(argv[1]) == "-h")) {
        printf("%.*s", static_cast<int>(kUsage.size()), kUsage.data());
        return kExitOk;
    }
    if (!parse_args(argc, argv, options)) {
        return kExitUsage;
    }

    try {
        rialtix::io::FileReader reader(options.input);
        itch::FeedStats stats;
        const itch::FeedOptions feed_options{.max_messages = options.max_messages};
        const bool whole_day = options.max_messages == numeric_limits<uint64_t>::max();

        print_header(options);
        bool all_passed = true;
        if (options.parse_only) {
            NullSink sink;
            itch::run_feed(reader, sink, stats, feed_options);
            print_feed(stats);
            check_framing(stats, all_passed);
        } else {
            // Heap: the symbol table is 512 KiB.
            const auto checker = make_unique<DayChecker>();
            itch::run_feed(reader, *checker, stats, feed_options,
                           [&checker](span<const byte> payload, itch::ParseStatus status) {
                               checker->on_frame(payload, status);
                           });
            print_feed(stats);
            check_framing(stats, all_passed);
            checker->report(whole_day, all_passed);
        }
        printf("\nresult  %s\n", all_passed ? "PASS" : "FAIL");
        return all_passed ? kExitOk : kExitCheckFailed;
    } catch (const exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return kExitInput;
    }
}
