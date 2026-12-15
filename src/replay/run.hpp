#pragma once

// replay::run<Book>: one replay of an ITCH file through BookManager<Book> (docs/DESIGN.md §3).
// Everything lives on this function's stack; the books themselves are on the heap inside
// BookManager. Throws std::system_error if the input cannot be opened or read, or the
// snapshot file cannot be written.
//
// Checkpoints are a loop bound (DESIGN.md §2, decision 5): run_feed is called for N frames at a
// time and the digest is taken between calls, so the timing never includes digest work and a
// run without --checkpoint-every is a single run_feed call.
//
// Snapshots are a sink wrapper (decision 5): with --snapshots, events go through SnapshotSink
// to the same BookManager; without it, straight to the manager, so benchmark runs pay nothing.

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "book/book_manager.hpp"
#include "book/order_book.hpp"
#include "io/file_reader.hpp"
#include "io/page_cache.hpp"
#include "itch/feed.hpp"
#include "itch/parser.hpp"
#include "replay/options.hpp"
#include "replay/report.hpp"
#include "replay/snapshot_sink.hpp"
#include "stats/resources.hpp"

namespace rialtix::replay {

namespace detail {

// An output file written through a 1 MiB stdio buffer. close() reports any write error; the
// destructor only cleans up after an exception.
class OutputFile {
public:
    explicit OutputFile(const std::string& path) : path_(path) {
        file_ = std::fopen(path.c_str(), "wb");
        if (file_ == nullptr) {
            throw std::system_error(errno, std::generic_category(), "cannot create " + path);
        }
        buffer_.resize(std::size_t{1} << 20);
        std::setvbuf(file_, buffer_.data(), _IOFBF, buffer_.size());
    }
    ~OutputFile() {
        if (file_ != nullptr) {
            std::fclose(file_);
        }
    }
    OutputFile(const OutputFile&) = delete;
    OutputFile& operator=(const OutputFile&) = delete;

    std::FILE* get() const noexcept { return file_; }

    void close() {
        const bool failed = std::ferror(file_) != 0;
        const int closed = std::fclose(file_);
        file_ = nullptr;
        if (failed || closed != 0) {
            throw std::system_error(errno, std::generic_category(), "cannot write " + path_);
        }
    }

private:
    std::string path_;
    std::vector<char> buffer_;  // declared before use in setvbuf; outlives the FILE*
    std::FILE* file_ = nullptr;
};

// Feeds the input (or the --max-messages prefix) into `sink`, stopping every
// --checkpoint-every frames to record the books' digest.
template <class Sink, class Manager, class OnFrame>
void feed(io::FileReader& reader, Sink& sink, const Manager& manager, OnFrame on_frame,
          const ReplayOptions& options, ReplayReport& report) {
    const std::uint64_t limit =
        options.max_messages.value_or(std::numeric_limits<std::uint64_t>::max());
    const std::uint64_t step = options.checkpoint_every.value_or(0);
    while (true) {
        const std::uint64_t done = report.feed.messages;
        const std::uint64_t target = step == 0 ? limit : done + std::min(step, limit - done);
        itch::run_feed(reader, sink, report.feed, itch::FeedOptions{.max_messages = target},
                       on_frame);
        const bool reached = report.feed.messages == target;
        if (step != 0 && reached && report.feed.messages % step == 0) {
            report.checkpoints.push_back({.messages = report.feed.messages,
                                          .digest = manager.digest(),
                                          .live_orders = manager.live_orders()});
        }
        if (!reached || target == limit) {
            break;  // end of input, or the requested prefix is done
        }
    }
}

}  // namespace detail

template <book::OrderBook Book>
ReplayReport run(const ReplayOptions& options, std::FILE* anomaly_log = stderr) {
    ReplayReport report;
    report.options = options;
    // Before anything reads the file, so the answer describes the run's starting state.
    report.page_cache_before = io::page_cache_residency(options.file);

    io::FileReader reader(options.file);
    book::BookManager<Book> manager(anomaly_log);

    if (options.snapshots_path.empty()) {
        detail::feed(reader, manager, manager, itch::NoFrameObserver{}, options, report);
    } else {
        detail::OutputFile out(options.snapshots_path);
        SnapshotSink<Book> sink(manager, options.track, options.depth, out.get());
        detail::feed(
            reader, sink, manager,
            [&sink](std::span<const std::byte>, itch::ParseStatus) { sink.end_frame(); }, options,
            report);
        out.close();
        report.snapshots = SnapshotSummary{
            .lines = sink.lines(),
            .symbols = {sink.tracked().begin(), sink.tracked().end()},
        };
    }

    report.bytes_read = reader.bytes_read();
    report.counters = manager.counters();
    report.live_orders = manager.live_orders();
    report.peak_live_orders = manager.peak_live_orders();
    report.digest = manager.digest();
    report.peak_rss_bytes = stats::peak_rss_bytes();
    return report;
}

}  // namespace rialtix::replay
