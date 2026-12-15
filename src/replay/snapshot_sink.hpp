#pragma once

// replay::SnapshotSink<Book>: the text output that the Python reference book is compared
// against (docs/DESIGN.md §6 decision 11, task 14). The format is docs/itch-notes.md §9:
//
//   <index>|<symbol>|<timestamp>|<bids>|<asks>
//   2817364|AAPL|34200012345678|1500100:200:2,1500000:100:1|1500200:300:1
//
// - One line after every order message (A F E C X D U) whose locate is tracked, including
//   messages the book rejects as anomalies (the line then repeats the unchanged book).
// - `index` counts every frame of the file from 0: book, counted-only and rejected frames.
// - Each side lists up to `depth` levels, best first, as price:qty:orders joined by ','; an
//   empty side is an empty field.
//
// It wraps a BookManager: every event goes to the manager first, so the books are exactly the
// ones a plain replay builds. The sink sees events, not frames, so run_feed's frame observer
// must call end_frame() once after every frame; that is what makes `index` count frames the
// parser drops. Lines are built in one reused string and written through the caller's
// buffered FILE*; nothing is allocated per line.
//
// A tracked symbol is matched against R (Stock Directory) messages, so a symbol whose R never
// arrives produces no lines; tracked() reports it with no locate.

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "book/book_manager.hpp"
#include "book/order_book.hpp"
#include "core/events.hpp"
#include "core/types.hpp"
#include "replay/report.hpp"

namespace rialtix::replay {

template <book::OrderBook Book>
class SnapshotSink {
public:
    // `symbols` must be distinct (parse_args guarantees it). `out` stays owned by the caller.
    SnapshotSink(book::BookManager<Book>& manager, std::span<const std::string> symbols,
                 std::size_t depth, std::FILE* out)
        : manager_(manager),
          slot_(book::BookManager<Book>::kInstruments, kNone),
          levels_(depth),
          out_(out) {
        for (const std::string& symbol : symbols) {
            tracked_.push_back(TrackedSymbol{.symbol = symbol, .locate = {}, .lines = 0});
        }
        line_.reserve(64 + depth * 2 * 40);
    }

    SnapshotSink(const SnapshotSink&) = delete;
    SnapshotSink& operator=(const SnapshotSink&) = delete;

    // ---- EventSink ---------------------------------------------------------------------------

    void on(const core::InstrumentDirectory& e) {
        manager_.on(e);
        if (e.instrument == 0) {
            return;  // not an instrument (BookManager counts it)
        }
        // Follow the locate's current symbol, as BookManager does: a repeated R changes
        // nothing, and a changed symbol (none in the 2019 file) moves tracking with it.
        const std::string_view name = book::detail::trimmed(e.symbol);
        std::int32_t slot = kNone;
        for (std::size_t i = 0; i < tracked_.size(); ++i) {
            if (tracked_[i].symbol == name) {
                slot = static_cast<std::int32_t>(i);
                if (!tracked_[i].locate) {
                    tracked_[i].locate = e.instrument;
                }
                break;
            }
        }
        slot_[e.instrument] = slot;
    }

    void on(const core::AddOrder& e) {
        manager_.on(e);
        note(e.instrument, e.ts);
    }
    void on(const core::ExecuteOrder& e) {
        manager_.on(e);
        note(e.instrument, e.ts);
    }
    void on(const core::CancelOrder& e) {
        manager_.on(e);
        note(e.instrument, e.ts);
    }
    void on(const core::DeleteOrder& e) {
        manager_.on(e);
        note(e.instrument, e.ts);
    }
    void on(const core::ReplaceOrder& e) {
        manager_.on(e);
        note(e.instrument, e.ts);
    }

    // ---- Frame boundary ----------------------------------------------------------------------

    // Call once after every frame, whatever it held: writes the pending line, if any, and
    // moves on to the next frame index.
    void end_frame() {
        if (pending_slot_ != kNone) [[unlikely]] {
            write_line();
            pending_slot_ = kNone;
        }
        ++index_;
    }

    // ---- Results -----------------------------------------------------------------------------

    std::span<const TrackedSymbol> tracked() const noexcept { return tracked_; }
    std::uint64_t lines() const noexcept { return lines_; }
    std::uint64_t frames() const noexcept { return index_; }

private:
    static constexpr std::int32_t kNone = -1;

    void note(core::InstrumentId instrument, core::Timestamp ts) {
        const std::int32_t slot = slot_[instrument];
        if (slot != kNone) [[unlikely]] {
            pending_slot_ = slot;
            pending_locate_ = instrument;
            pending_ts_ = ts;
        }
    }

    void append(std::uint64_t value) {
        char digits[24];
        const auto result = std::to_chars(digits, digits + sizeof digits, value);
        line_.append(digits, result.ptr);
    }

    void append_side(const Book& book, core::Side side) {
        const std::size_t count = book.depth(side, levels_);
        for (std::size_t i = 0; i < count; ++i) {
            if (i != 0) {
                line_ += ',';
            }
            append(levels_[i].price);
            line_ += ':';
            append(levels_[i].qty);
            line_ += ':';
            append(levels_[i].orders);
        }
    }

    void write_line() {
        TrackedSymbol& tracked = tracked_[static_cast<std::size_t>(pending_slot_)];
        const Book& book = manager_.book(pending_locate_);
        line_.clear();
        append(index_);
        line_ += '|';
        line_ += tracked.symbol;
        line_ += '|';
        append(pending_ts_);
        line_ += '|';
        append_side(book, core::Side::Buy);
        line_ += '|';
        append_side(book, core::Side::Sell);
        line_ += '\n';
        std::fwrite(line_.data(), 1, line_.size(), out_);  // errors are checked at close
        ++tracked.lines;
        ++lines_;
    }

    book::BookManager<Book>& manager_;
    std::vector<TrackedSymbol> tracked_;
    std::vector<std::int32_t> slot_;  // per locate: index into tracked_, or kNone
    std::vector<book::LevelView> levels_;
    std::string line_;
    std::FILE* out_;

    std::uint64_t index_ = 0;  // index of the frame being processed
    std::uint64_t lines_ = 0;
    std::int32_t pending_slot_ = kNone;
    core::InstrumentId pending_locate_ = 0;
    core::Timestamp pending_ts_ = 0;
};

}  // namespace rialtix::replay
