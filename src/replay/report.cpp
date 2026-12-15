#include "replay/report.hpp"

#include <cerrno>
#include <cinttypes>
#include <cstddef>
#include <fstream>
#include <string_view>
#include <system_error>

#include "rialtix/build_info.hpp"
#include "stats/clock.hpp"

using namespace std;
namespace bi = rialtix::build_info;

// to_string must stay std::to_string in this file: inside rialtix::replay, an unqualified
// to_string finds replay::to_string(BookKind) first and never looks at std's.

namespace rialtix::replay {

namespace {

using itch::ParseStatus;

constexpr ParseStatus kParseErrors[] = {ParseStatus::Empty, ParseStatus::UnknownType,
                                        ParseStatus::BadLength, ParseStatus::BadField};

double ratio(uint64_t numerator, uint64_t denominator) {
    return denominator == 0 ? 0.0
                            : static_cast<double>(numerator) / static_cast<double>(denominator);
}

string hex_digest(uint64_t digest) {
    char text[24];
    snprintf(text, sizeof text, "0x%016" PRIx64, digest);
    return text;
}

// "A" for a printable type byte, "0x00" otherwise.
string type_key(size_t type) {
    if (type >= 0x20 && type < 0x7f) {
        return string(1, static_cast<char>(type));
    }
    char text[8];
    snprintf(text, sizeof text, "0x%02zx", type);
    return text;
}

string with_commas(uint64_t value) {
    const string digits = std::to_string(value);
    string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i != 0 && (digits.size() - i) % 3 == 0) {
            out += ',';
        }
        out += digits[i];
    }
    return out;
}

// ---- A minimal pretty-printing JSON writer ---------------------------------------------------

class Json {
public:
    string take() {
        out_ += '\n';
        return std::move(out_);
    }

    void begin_object(string_view key = {}) { open(key, '{'); }
    void end_object() { close('}'); }
    void begin_array(string_view key = {}) { open(key, '['); }
    void end_array() { close(']'); }

    void value(string_view key, string_view text) {
        prefix(key);
        quoted(text);
    }
    void value(string_view key, const char* text) { value(key, string_view(text)); }
    void value(string_view key, const string& text) { value(key, string_view(text)); }
    void value(string_view key, uint64_t number) {
        prefix(key);
        out_ += std::to_string(number);
    }
    void value(string_view key, int number) {
        prefix(key);
        out_ += std::to_string(number);
    }
    void value(string_view key, bool flag) {
        prefix(key);
        out_ += flag ? "true" : "false";
    }
    void value(string_view key, double number) {
        prefix(key);
        char text[32];
        snprintf(text, sizeof text, "%.6g", number);  // callers never pass NaN or infinity
        out_ += text;
    }
    void null(string_view key) {
        prefix(key);
        out_ += "null";
    }

private:
    void open(string_view key, char bracket) {
        prefix(key);
        out_ += bracket;
        first_.push_back(true);
    }

    void close(char bracket) {
        const bool empty = first_.back();
        first_.pop_back();
        if (!empty) {
            newline();
        }
        out_ += bracket;
    }

    // Comma, newline and indentation before a new element; then the key, if inside an object.
    void prefix(string_view key) {
        if (!first_.empty()) {
            if (!first_.back()) {
                out_ += ',';
            }
            first_.back() = false;
            newline();
        }
        if (!key.empty()) {
            quoted(key);
            out_ += ": ";
        }
    }

    void newline() {
        out_ += '\n';
        out_.append(2 * first_.size(), ' ');
    }

    void quoted(string_view text) {
        out_ += '"';
        for (const char c : text) {
            switch (c) {
                case '"':
                    out_ += "\\\"";
                    break;
                case '\\':
                    out_ += "\\\\";
                    break;
                case '\n':
                    out_ += "\\n";
                    break;
                case '\t':
                    out_ += "\\t";
                    break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) {
                        char escaped[8];
                        snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(c));
                        out_ += escaped;
                    } else {
                        out_ += c;
                    }
            }
        }
        out_ += '"';
    }

    string out_;
    vector<bool> first_;  // per open container: no element written yet
};

}  // namespace

uint64_t ReplayReport::parse_errors() const noexcept {
    uint64_t total = 0;
    for (const ParseStatus status : kParseErrors) {
        total += feed.by_status[static_cast<size_t>(status)];
    }
    return total;
}

bool is_benchmark_build() noexcept {
    return bi::build_type == "Release" && !bi::sanitizers && !bi::invariants;
}

string to_json(const ReplayReport& r) {
    Json j;
    j.begin_object();
    j.value("schema", 1);
    j.value("tool", "rialtix_replay");

    j.begin_object("build");
    j.value("git_commit", bi::git_commit);
    j.value("build_type", bi::build_type);
    j.value("compiler", bi::compiler);
    j.value("cxx_flags", bi::cxx_flags);
    j.value("sanitizers", bi::sanitizers);
    j.value("invariants", bi::invariants);
    j.end_object();

    j.begin_object("options");
    j.value("file", r.options.file);
    j.value("book", to_string(r.options.book));
    if (r.options.max_messages) {
        j.value("max_messages", *r.options.max_messages);
    } else {
        j.null("max_messages");
    }
    if (r.options.checkpoint_every) {
        j.value("checkpoint_every", *r.options.checkpoint_every);
    } else {
        j.null("checkpoint_every");
    }
    j.begin_array("track");
    for (const string& symbol : r.options.track) {
        j.value({}, symbol);
    }
    j.end_array();
    if (r.options.snapshots_path.empty()) {
        j.null("snapshots");
        j.null("depth");
    } else {
        j.value("snapshots", r.options.snapshots_path);
        j.value("depth", static_cast<uint64_t>(r.options.depth));
    }
    j.end_object();

    j.begin_object("status");
    j.value("exit_code", r.exit_code());
    j.value("data_ok", r.data_ok());
    j.value("truncated_tail", r.feed.truncated_tail);
    j.value("tail_bytes", r.feed.tail_bytes);
    j.value("parse_errors", r.parse_errors());
    j.end_object();

    j.begin_object("input");
    j.value("bytes_read", r.bytes_read);
    if (r.page_cache_before) {
        j.begin_object("page_cache_before");
        j.value("resident_bytes", r.page_cache_before->resident_bytes);
        j.value("file_bytes", r.page_cache_before->file_bytes);
        j.value("resident_fraction",
                ratio(r.page_cache_before->resident_bytes, r.page_cache_before->file_bytes));
        j.end_object();
    } else {
        j.null("page_cache_before");
    }
    j.end_object();

    j.begin_object("timing");
    j.value("clock", stats::MonotonicRawClock::kName);
    j.value("total_wall_ns", r.feed.wall_ns);
    j.value("read_ns", r.feed.read_ns);
    j.value("compute_ns", r.compute_ns());
    j.value("throughput_messages_per_s", ratio(r.feed.messages, r.compute_ns()) * 1e9);
    j.value("read_throughput_bytes_per_s", ratio(r.bytes_read, r.feed.read_ns) * 1e9);
    j.end_object();

    j.begin_object("messages");
    j.value("total", r.feed.messages);
    j.value("bytes", r.feed.bytes);
    j.begin_object("by_type");
    for (size_t type = 0; type < r.feed.by_type.size(); ++type) {
        if (r.feed.by_type[type] != 0) {
            j.value(type_key(type), r.feed.by_type[type]);
        }
    }
    j.end_object();
    j.begin_object("by_status");
    for (size_t s = 0; s < itch::kParseStatusCount; ++s) {
        j.value(itch::to_string(static_cast<ParseStatus>(s)), r.feed.by_status[s]);
    }
    j.end_object();
    j.end_object();

    j.begin_object("book");
    j.value("live_orders", r.live_orders);
    j.value("peak_live_orders", r.peak_live_orders);
    j.value("digest", hex_digest(r.digest));
    j.begin_object("results");
    for (size_t op = 0; op < book::kOperationCount; ++op) {
        j.begin_object(book::to_string(static_cast<book::Operation>(op)));
        for (size_t res = 0; res < book::kBookResultCount; ++res) {
            j.value(book::to_string(static_cast<book::BookResult>(res)),
                    r.counters.results[op][res]);
        }
        j.end_object();
    }
    j.end_object();
    j.value("no_instrument", r.counters.no_instrument);
    j.value("undefined_instrument", r.counters.undefined_instrument);
    j.value("directories", r.counters.directories);
    j.value("directory_repeats", r.counters.directory_repeats);
    j.value("symbol_changes", r.counters.symbol_changes);
    j.value("crossed", r.counters.crossed);
    j.value("locked", r.counters.locked);
    j.end_object();

    j.begin_object("resources");
    j.value("peak_rss_bytes", r.peak_rss_bytes);
    j.end_object();

    if (r.snapshots) {
        j.begin_object("snapshots");
        j.value("lines", r.snapshots->lines);
        j.begin_array("symbols");
        for (const TrackedSymbol& t : r.snapshots->symbols) {
            j.begin_object();
            j.value("symbol", t.symbol);
            if (t.locate) {
                j.value("locate", static_cast<uint64_t>(*t.locate));
            } else {
                j.null("locate");
            }
            j.value("lines", t.lines);
            j.end_object();
        }
        j.end_array();
        j.end_object();
    } else {
        j.null("snapshots");
    }

    j.begin_array("checkpoints");
    for (const Checkpoint& c : r.checkpoints) {
        j.begin_object();
        j.value("messages", c.messages);
        j.value("digest", hex_digest(c.digest));
        j.value("live_orders", c.live_orders);
        j.end_object();
    }
    j.end_array();

    j.end_object();
    return j.take();
}

void write_json_file(const ReplayReport& report, const filesystem::path& path) {
    const string json = to_json(report);
    filesystem::path temporary = path;
    temporary += ".tmp";
    {
        ofstream out(temporary, ios::binary | ios::trunc);
        out.write(json.data(), static_cast<streamsize>(json.size()));
        out.close();
        if (!out) {
            throw system_error(errno, generic_category(),
                               "cannot write report " + temporary.string());
        }
    }
    filesystem::rename(temporary, path);  // throws filesystem_error, a system_error
}

void write_text(const ReplayReport& r, FILE* out) {
    const auto line = [out](const char* label, const string& text) {
        fprintf(out, "%-18s %s\n", label, text.c_str());
    };
    const double wall_s = static_cast<double>(r.feed.wall_ns) / 1e9;
    const double read_s = static_cast<double>(r.feed.read_ns) / 1e9;
    const double compute_s = static_cast<double>(r.compute_ns()) / 1e9;
    char text[128];

    fprintf(out, "rialtix_replay  book %s  commit %s  %s  %s\n",
            string(to_string(r.options.book)).c_str(), string(bi::git_commit).c_str(),
            string(bi::build_type).c_str(), string(bi::compiler).c_str());
    line("input", r.options.file == "-" ? "stdin" : r.options.file);
    if (r.page_cache_before) {
        snprintf(
            text, sizeof text,
            "%.2f GB of %.2f GB resident before the run (%.0f%%; this machine's cache only)",
            static_cast<double>(r.page_cache_before->resident_bytes) / 1e9,
            static_cast<double>(r.page_cache_before->file_bytes) / 1e9,
            100.0 * ratio(r.page_cache_before->resident_bytes, r.page_cache_before->file_bytes));
        line("page cache", text);
    } else {
        line("page cache", "unknown (not a regular file)");
    }
    line("messages", with_commas(r.feed.messages) + " (" + with_commas(r.feed.bytes) + " bytes)");
    line("clock", string(stats::MonotonicRawClock::kName));
    snprintf(text, sizeof text, "%8.3f s", wall_s);
    line("total_wall_time", text);
    snprintf(text, sizeof text, "%8.3f s   (%.0f MB/s)", read_s,
             read_s > 0 ? static_cast<double>(r.bytes_read) / 1e6 / read_s : 0.0);
    line("read_time", text);
    snprintf(text, sizeof text, "%8.3f s", compute_s);
    line("compute_time", text);
    snprintf(text, sizeof text, "%8.1f M messages/s of compute_time",
             compute_s > 0 ? static_cast<double>(r.feed.messages) / 1e6 / compute_s : 0.0);
    line("throughput", text);

    fprintf(out, "\nBook\n");
    line("  live orders", with_commas(r.live_orders) + " at the end");
    line("  peak live orders", with_commas(r.peak_live_orders));
    snprintf(text, sizeof text, "%.1f MiB", static_cast<double>(r.peak_rss_bytes) / 1048576.0);
    line("  peak RSS", text);
    line("  digest", hex_digest(r.digest));
    line("  checkpoints", std::to_string(r.checkpoints.size()));

    fprintf(out, "\nBook results       %15s %15s %15s %15s %15s\n", "Ok", "UnknownOrder",
            "DuplicateOrder", "ZeroQuantity", "Overfill");
    for (size_t op = 0; op < book::kOperationCount; ++op) {
        fprintf(out, "  %-16s", string(book::to_string(static_cast<book::Operation>(op))).c_str());
        for (size_t res = 0; res < book::kBookResultCount; ++res) {
            fprintf(out, " %15s", with_commas(r.counters.results[op][res]).c_str());
        }
        fputc('\n', out);
    }

    const book::BookCounters& c = r.counters;
    fprintf(out, "\nInstruments\n");
    line("  directories", with_commas(c.directories) + " (repeats " +
                              with_commas(c.directory_repeats) + ", symbol changes " +
                              with_commas(c.symbol_changes) + ")");
    line("  no instrument", with_commas(c.no_instrument) + " (locate 0: skipped)");
    line("  undefined", with_commas(c.undefined_instrument) + " (no R yet: applied)");
    line("  crossed / locked", with_commas(c.crossed) + " / " + with_commas(c.locked));

    if (r.snapshots) {
        fprintf(out, "\nSnapshots\n");
        line("  file",
             r.options.snapshots_path + " (depth " + std::to_string(r.options.depth) + ")");
        line("  lines", with_commas(r.snapshots->lines));
        for (const TrackedSymbol& t : r.snapshots->symbols) {
            const string label = "  " + t.symbol;
            line(label.c_str(), t.locate ? "locate " + std::to_string(*t.locate) + ", " +
                                               with_commas(t.lines) + " lines"
                                         : string("never defined by an R message: no lines"));
        }
    }

    fprintf(out, "\nData\n");
    fprintf(out, "  [%s] no rejected frames (Empty, UnknownType, BadLength, BadField: %s)\n",
            r.parse_errors() == 0 ? "PASS" : "FAIL", with_commas(r.parse_errors()).c_str());
    if (r.feed.truncated_tail) {
        fprintf(out, "  [FAIL] input ends inside a frame (%s bytes left)\n",
                with_commas(r.feed.tail_bytes).c_str());
    } else {
        fprintf(out, "  [PASS] input ends on a frame boundary\n");
    }
    fprintf(out, "\nresult  %s (exit %d)\n", r.data_ok() ? "OK" : "DATA INTEGRITY FAILURE",
            r.exit_code());
}

void write_version(FILE* out) {
    fprintf(out, "rialtix_replay\n");
    fprintf(out, "commit      %s\n", string(bi::git_commit).c_str());
    fprintf(out, "build type  %s\n", string(bi::build_type).c_str());
    fprintf(out, "compiler    %s\n", string(bi::compiler).c_str());
    fprintf(out, "flags       %s\n", string(bi::cxx_flags).c_str());
    fprintf(out, "sanitizers  %s\n", bi::sanitizers ? "on" : "off");
    fprintf(out, "invariants  %s\n", bi::invariants ? "on" : "off");
    fprintf(out, "report      schema 1\n");
}

}  // namespace rialtix::replay
