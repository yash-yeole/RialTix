#pragma once

// BookManager<Book>: the EventSink that owns one order book per instrument (docs/DESIGN.md §3,
// §6). It routes each event to the book for its locate, keeps the symbol table, counts every
// result, and writes the first few anomalies of each kind to a log.
//
// Policy (docs/itch-notes.md §6-§7):
// - 65,536 books, one per possible locate, so routing is one index with no bounds check.
// - An order event with locate 0 is skipped and counted (NoInstrument).
// - An order event for a locate with no R yet is counted (UndefinedInstrument) and still applied.
// - A repeated R with the same symbol is a no-op; with a different symbol it is counted
//   (SymbolChanged) and the new symbol is recorded. The book is never reset by an R.
// - Every book result is counted per operation. Crossed or locked books are counted after each
//   accepted add or replace (the only operations that can create a cross), never prevented.
//
// Templates, not virtual calls: BookManager<OrderBookV1> and BookManager<OrderBookV2> are
// separate types, and the compiler inlines every book operation into on().

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <vector>

#include "book/order_book.hpp"
#include "core/event_sink.hpp"
#include "core/events.hpp"
#include "core/types.hpp"

namespace rialtix::book {

// The book operation an order event becomes.
enum class Operation : std::uint8_t { Add, Execute, Cancel, Delete, Replace };
inline constexpr std::size_t kOperationCount = 5;

constexpr std::string_view to_string(Operation op) noexcept {
    switch (op) {
        case Operation::Add:
            return "add";
        case Operation::Execute:
            return "execute";
        case Operation::Cancel:
            return "cancel";
        case Operation::Delete:
            return "delete";
        case Operation::Replace:
            return "replace";
    }
    return "?";
}

inline constexpr std::size_t kBookResultCount = 5;
static_assert(static_cast<std::size_t>(BookResult::Overfill) + 1 == kBookResultCount);

// Everything that is logged. The first four mirror the non-Ok BookResults.
enum class Anomaly : std::uint8_t {
    UnknownOrder,
    DuplicateOrder,
    ZeroQuantity,
    Overfill,
    NoInstrument,
    UndefinedInstrument,
    SymbolChanged,
    Crossed,
    Locked,
};
inline constexpr std::size_t kAnomalyCount = 9;

constexpr std::string_view to_string(Anomaly anomaly) noexcept {
    switch (anomaly) {
        case Anomaly::UnknownOrder:
            return "UnknownOrder";
        case Anomaly::DuplicateOrder:
            return "DuplicateOrder";
        case Anomaly::ZeroQuantity:
            return "ZeroQuantity";
        case Anomaly::Overfill:
            return "Overfill";
        case Anomaly::NoInstrument:
            return "NoInstrument";
        case Anomaly::UndefinedInstrument:
            return "UndefinedInstrument";
        case Anomaly::SymbolChanged:
            return "SymbolChanged";
        case Anomaly::Crossed:
            return "Crossed";
        case Anomaly::Locked:
            return "Locked";
    }
    return "?";
}

struct BookCounters {
    // results[operation][result] for every order event that reached a book.
    std::array<std::array<std::uint64_t, kBookResultCount>, kOperationCount> results{};
    std::uint64_t no_instrument = 0;         // order events with locate 0: skipped
    std::uint64_t undefined_instrument = 0;  // order events for a locate with no R yet: applied
    std::uint64_t directories = 0;           // R messages that bound a new locate
    std::uint64_t directory_repeats = 0;     // R for a bound locate with the same symbol: no-op
    std::uint64_t symbol_changes = 0;        // R for a bound locate with a different symbol
    std::uint64_t crossed = 0;               // accepted adds/replaces that left best bid > best ask
    std::uint64_t locked = 0;  // accepted adds/replaces that left best bid == best ask

    std::uint64_t result(Operation op, BookResult r) const noexcept {
        return results[static_cast<std::size_t>(op)][static_cast<std::size_t>(r)];
    }

    bool operator==(const BookCounters&) const = default;
};

namespace detail {

// 64-bit FNV-1a, fed with fixed-width little-endian integers.
class Fnv1a {
public:
    void add(std::uint64_t value, std::size_t bytes) noexcept {
        for (std::size_t i = 0; i < bytes; ++i) {
            hash_ ^= (value >> (8 * i)) & 0xff;
            hash_ *= 0x100000001b3ULL;
        }
    }
    std::uint64_t value() const noexcept { return hash_; }

private:
    std::uint64_t hash_ = 0xcbf29ce484222325ULL;
};

// The symbol without its right padding: "CFG-D   " -> "CFG-D".
inline std::string_view trimmed(const core::Symbol& symbol) noexcept {
    std::string_view text(symbol.chars.data(), symbol.chars.size());
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return text;
}

}  // namespace detail

template <OrderBook Book>
class BookManager {
public:
    static constexpr std::size_t kInstruments = 65'536;  // every uint16 locate
    static constexpr std::size_t kDefaultLogLimit = 20;

    // anomaly_log: where the first `log_limit` anomalies of each kind are written, one line
    // each; nullptr writes nothing. Counting never depends on the log.
    explicit BookManager(std::FILE* anomaly_log = stderr, std::size_t log_limit = kDefaultLogLimit)
        : books_(kInstruments),
          symbols_(kInstruments),
          bound_(kInstruments, 0),
          log_(anomaly_log),
          log_limit_(log_limit) {}

    // Owns every book: neither copyable nor movable, so a reference to a book stays valid.
    BookManager(const BookManager&) = delete;
    BookManager& operator=(const BookManager&) = delete;
    BookManager(BookManager&&) = delete;
    BookManager& operator=(BookManager&&) = delete;
    ~BookManager() = default;

    // ---- EventSink ---------------------------------------------------------------------------

    void on(const core::InstrumentDirectory& e) {
        if (e.instrument == 0) [[unlikely]] {
            ++counters_.no_instrument;
            log_directory(Anomaly::NoInstrument, e, nullptr);
            return;
        }
        core::Symbol& known = symbols_[e.instrument];
        if (!bound_[e.instrument]) {
            bound_[e.instrument] = 1;
            known = e.symbol;
            ++counters_.directories;
        } else if (known == e.symbol) {
            ++counters_.directory_repeats;  // a re-sent R (once in the 2019 file): nothing to do
        } else [[unlikely]] {
            ++counters_.symbol_changes;
            log_directory(Anomaly::SymbolChanged, e, &known);
            known = e.symbol;
        }
    }

    void on(const core::AddOrder& e) {
        apply({Operation::Add, e.instrument, e.ts, e.id, 0, e.price, e.qty},
              [&e](Book& book) { return book.add(e.id, e.side, e.price, e.qty); });
    }

    void on(const core::ExecuteOrder& e) {
        apply({Operation::Execute, e.instrument, e.ts, e.id, 0, 0, e.qty},
              [&e](Book& book) { return book.execute(e.id, e.qty); });
    }

    void on(const core::CancelOrder& e) {
        apply({Operation::Cancel, e.instrument, e.ts, e.id, 0, 0, e.qty},
              [&e](Book& book) { return book.cancel(e.id, e.qty); });
    }

    void on(const core::DeleteOrder& e) {
        apply({Operation::Delete, e.instrument, e.ts, e.id, 0, 0, 0},
              [&e](Book& book) { return book.remove(e.id); });
    }

    void on(const core::ReplaceOrder& e) {
        apply({Operation::Replace, e.instrument, e.ts, e.old_id, e.new_id, e.price, e.qty},
              [&e](Book& book) { return book.replace(e.old_id, e.new_id, e.price, e.qty); });
    }

    // ---- Queries -----------------------------------------------------------------------------

    const Book& book(core::InstrumentId instrument) const noexcept { return books_[instrument]; }

    // The symbol bound to a locate by R, or nullopt if no R has arrived for it.
    std::optional<core::Symbol> symbol(core::InstrumentId instrument) const {
        if (!bound_[instrument]) {
            return std::nullopt;
        }
        return symbols_[instrument];
    }

    // The locate whose symbol is `name` (without padding, e.g. "AAPL"); a linear scan, meant
    // for start-up lookups such as --track, not for the hot path.
    std::optional<core::InstrumentId> find(std::string_view name) const {
        if (name.empty() || name.size() > core::Symbol{}.chars.size()) {
            return std::nullopt;
        }
        for (std::size_t i = 1; i < kInstruments; ++i) {
            if (bound_[i] && detail::trimmed(symbols_[i]) == name) {
                return static_cast<core::InstrumentId>(i);
            }
        }
        return std::nullopt;
    }

    const BookCounters& counters() const noexcept { return counters_; }
    std::size_t live_orders() const noexcept { return live_; }
    std::size_t peak_live_orders() const noexcept { return peak_; }

    // A fingerprint of every book's visible state: equal books give equal digests, whatever
    // path led there. 64-bit FNV-1a over each non-empty book in locate order: locate (2 bytes),
    // order count (8), then for bids and then asks the level count (8) and every level best
    // first as price (4), total qty (8), orders (4); integers little-endian. It covers depth,
    // not queue order. O(levels): call it at checkpoints and at the end, never per message.
    std::uint64_t digest() const {
        detail::Fnv1a hash;
        std::vector<LevelView> levels(1024);
        for (std::size_t i = 0; i < kInstruments; ++i) {
            const Book& book = books_[i];
            if (book.order_count() == 0) {
                continue;
            }
            hash.add(i, 2);
            hash.add(book.order_count(), 8);
            for (const Side side : {Side::Buy, Side::Sell}) {
                std::size_t count = book.depth(side, levels);
                while (count == levels.size()) {  // the buffer may have cut the side short
                    levels.resize(levels.size() * 2);
                    count = book.depth(side, levels);
                }
                hash.add(count, 8);
                for (std::size_t j = 0; j < count; ++j) {
                    hash.add(levels[j].price, 4);
                    hash.add(levels[j].qty, 8);
                    hash.add(levels[j].orders, 4);
                }
            }
        }
        return hash.value();
    }

private:
    // What an order event asked for, kept for counting and the anomaly log.
    struct Trace {
        Operation op;
        core::InstrumentId instrument;
        core::Timestamp ts;
        OrderId id;      // the order, or the old order for a replace
        OrderId new_id;  // replace only
        Price price;     // add and replace only
        Qty qty;         // all but delete
    };

    template <class Operate>
    void apply(const Trace& t, Operate&& operate) {
        if (t.instrument == 0) [[unlikely]] {
            ++counters_.no_instrument;
            log_order(Anomaly::NoInstrument, t);
            return;
        }
        if (!bound_[t.instrument]) [[unlikely]] {
            ++counters_.undefined_instrument;
            log_order(Anomaly::UndefinedInstrument, t);  // and still applied
        }

        Book& book = books_[t.instrument];
        const std::size_t before = book.order_count();
        const BookResult result = operate(book);
        ++counters_.results[static_cast<std::size_t>(t.op)][static_cast<std::size_t>(result)];
        if (result != BookResult::Ok) [[unlikely]] {
            log_order(anomaly_of(result), t);
            return;
        }

        // live_ includes this book's `before`, so this never goes below zero.
        live_ = live_ + book.order_count() - before;
        peak_ = std::max(peak_, live_);

        if (t.op == Operation::Add || t.op == Operation::Replace) {
            check_crossing(book, t);
        }
    }

    void check_crossing(const Book& book, const Trace& t) {
        const TopOfBook top = book.top();
        if (!top.bid || !top.ask) {
            return;
        }
        if (top.bid->price > top.ask->price) [[unlikely]] {
            ++counters_.crossed;
            log_order(Anomaly::Crossed, t, top.bid->price, top.ask->price);
        } else if (top.bid->price == top.ask->price) [[unlikely]] {
            ++counters_.locked;
            log_order(Anomaly::Locked, t, top.bid->price, top.ask->price);
        }
    }

    static Anomaly anomaly_of(BookResult result) noexcept {
        switch (result) {
            case BookResult::UnknownOrder:
                return Anomaly::UnknownOrder;
            case BookResult::DuplicateOrder:
                return Anomaly::DuplicateOrder;
            case BookResult::ZeroQuantity:
                return Anomaly::ZeroQuantity;
            case BookResult::Overfill:
            case BookResult::Ok:  // never passed in
                break;
        }
        return Anomaly::Overfill;
    }

    // True if this occurrence of `kind` should be written. The occurrence after the limit
    // writes one "suppressed" line instead.
    bool should_log(Anomaly kind) {
        if (log_ == nullptr) {
            return false;
        }
        std::size_t& written = logged_[static_cast<std::size_t>(kind)];
        if (written > log_limit_) {
            return false;
        }
        const std::string_view name = to_string(kind);
        if (written++ == log_limit_) {
            std::fprintf(log_, "anomaly %.*s: further reports suppressed after %zu\n",
                         static_cast<int>(name.size()), name.data(), log_limit_);
            return false;
        }
        return true;
    }

    // One line: anomaly <Kind> <operation> locate=<n> ts=<ns> id=<id> [new_id=] [price=] [qty=]
    // [bid= ask=]
    void log_order(Anomaly kind, const Trace& t, Price bid = 0, Price ask = 0) {
        if (!should_log(kind)) {
            return;
        }
        const std::string_view name = to_string(kind);
        const std::string_view op = to_string(t.op);
        std::fprintf(log_, "anomaly %.*s %.*s locate=%u ts=%llu id=%llu",
                     static_cast<int>(name.size()), name.data(), static_cast<int>(op.size()),
                     op.data(), static_cast<unsigned>(t.instrument),
                     static_cast<unsigned long long>(t.ts), static_cast<unsigned long long>(t.id));
        if (t.op == Operation::Replace) {
            std::fprintf(log_, " new_id=%llu", static_cast<unsigned long long>(t.new_id));
        }
        if (t.op == Operation::Add || t.op == Operation::Replace) {
            std::fprintf(log_, " price=%u", static_cast<unsigned>(t.price));
        }
        if (t.op != Operation::Delete) {
            std::fprintf(log_, " qty=%llu", static_cast<unsigned long long>(t.qty));
        }
        if (kind == Anomaly::Crossed || kind == Anomaly::Locked) {
            std::fprintf(log_, " bid=%u ask=%u", static_cast<unsigned>(bid),
                         static_cast<unsigned>(ask));
        }
        std::fputc('\n', log_);
    }

    // One line: anomaly <Kind> directory locate=<n> ts=<ns> symbol=<new> [was=<old>]
    void log_directory(Anomaly kind, const core::InstrumentDirectory& e,
                       const core::Symbol* previous) {
        if (!should_log(kind)) {
            return;
        }
        const std::string_view name = to_string(kind);
        const std::string_view now = detail::trimmed(e.symbol);
        std::fprintf(log_, "anomaly %.*s directory locate=%u ts=%llu symbol=%.*s",
                     static_cast<int>(name.size()), name.data(),
                     static_cast<unsigned>(e.instrument), static_cast<unsigned long long>(e.ts),
                     static_cast<int>(now.size()), now.data());
        if (previous != nullptr) {
            const std::string_view was = detail::trimmed(*previous);
            std::fprintf(log_, " was=%.*s", static_cast<int>(was.size()), was.data());
        }
        std::fputc('\n', log_);
    }

    std::vector<Book> books_;            // indexed by locate
    std::vector<core::Symbol> symbols_;  // indexed by locate; valid where bound_ is set
    std::vector<std::uint8_t> bound_;    // 1 once an R has arrived for the locate
    BookCounters counters_;
    std::size_t live_ = 0;
    std::size_t peak_ = 0;

    std::FILE* log_;
    std::size_t log_limit_;
    std::array<std::size_t, kAnomalyCount> logged_{};
};

}  // namespace rialtix::book
