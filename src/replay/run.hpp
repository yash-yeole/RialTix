#pragma once

// replay::run<Book>: one replay of an ITCH file through BookManager<Book> (docs/DESIGN.md §3).
// Everything lives on this function's stack; the books themselves are on the heap inside
// BookManager. Throws std::system_error if the input cannot be opened or read.
//
// Checkpoints are a loop bound (DESIGN.md §2, decision 5): run_feed is called for N frames at a
// time and the digest is taken between calls, so the timing never includes digest work and a
// run without --checkpoint-every is a single run_feed call.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <limits>

#include "book/book_manager.hpp"
#include "book/order_book.hpp"
#include "io/file_reader.hpp"
#include "io/page_cache.hpp"
#include "itch/feed.hpp"
#include "replay/options.hpp"
#include "replay/report.hpp"
#include "stats/resources.hpp"

namespace rialtix::replay {

template <book::OrderBook Book>
ReplayReport run(const ReplayOptions& options, std::FILE* anomaly_log = stderr) {
    ReplayReport report;
    report.options = options;
    // Before anything reads the file, so the answer describes the run's starting state.
    report.page_cache_before = io::page_cache_residency(options.file);

    io::FileReader reader(options.file);
    book::BookManager<Book> manager(anomaly_log);

    const std::uint64_t limit =
        options.max_messages.value_or(std::numeric_limits<std::uint64_t>::max());
    const std::uint64_t step = options.checkpoint_every.value_or(0);
    while (true) {
        const std::uint64_t done = report.feed.messages;
        const std::uint64_t target = step == 0 ? limit : done + std::min(step, limit - done);
        itch::run_feed(reader, manager, report.feed, itch::FeedOptions{.max_messages = target});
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

    report.bytes_read = reader.bytes_read();
    report.counters = manager.counters();
    report.live_orders = manager.live_orders();
    report.peak_live_orders = manager.peak_live_orders();
    report.digest = manager.digest();
    report.peak_rss_bytes = stats::peak_rss_bytes();
    return report;
}

}  // namespace rialtix::replay
