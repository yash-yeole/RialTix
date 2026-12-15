# RialTix — Design & Implementation Plan (revision 3)

## Context

RialTix is a resume project for C++ roles at quant/trading firms. It is a C++20 Nasdaq TotalView-ITCH 5.0 feed handler and limit order book:
- It replays a full trading day from Nasdaq's free sample file and rebuilds every stock's book.
- It proves the book correct against an independent Python reference.
- It makes the book measurably faster with one optimisation round.

You write every core line (book, parser, BookManager, Python reference) with my guidance and review. I generate the boilerplate. The repo currently holds only `docs/PROJECT_DESCRIPTION.md.md` and its PDF. Once approved, this plan is saved as `docs/DESIGN.md`.

**Settled with you:**
- v2 price levels: a sorted contiguous array of live levels, with the best price at the back.
- The Ubuntu-24.04 WSL distro lives on D:. The repo stays at `D:\PROJECTS\RialTix` and is built from WSL (`/mnt/d/PROJECTS/RialTix`). Build output (`~/rialtix-build/`) and market data (`~/rialtix-data/`) live on WSL's own disk. Measured on the skeleton, a one-file rebuild takes ~2 s this way and ~8.5 s with the build output on D:. The ~11 GB data file is never read through `/mnt/d`, which would distort `read_time`.
- RialTix is built in three phases (§P). Phase 1 is the C++ engine and must stand on its own.

**Revision 2 changes, from your review:**
1. **v2 allocations, corrected.** `IndexPool` removes per-order list-node allocations by reusing slots. Sorted level vectors remove per-level tree-node allocations. The per-book `std::unordered_map` **still allocates one node per insert and may rehash**. Pool and level vectors grow (amortised) until they reach their peak size. heaptrack measures allocations per message (§9).
2. **Final message, corrected.** It is a System Event message (type `S`) whose event code at offset 11 is `C` (End of Messages). Docs and acceptance criteria now say so.
3. **I/O timing.** Results now report `total_wall_time`, `read_time` and `compute_time`, with exact definitions (§9). The plan no longer assumes reads hit physical disk: page-cache residency is measured before every run.
4. **TSC is now validated before use** (§9.3). Facts found today:
   - All 20 vCPUs report `constant_tsc nonstop_tsc tsc_reliable tsc_known_freq`.
   - The WSL2 kernel (6.18) clocksource is `tsc` (2,803.199 MHz), so `steady_clock` also reads the TSC underneath.

   A Phase 1 experiment compares TSC and `steady_clock` on real replay work. TSC is kept only if it passes explicit criteria; otherwise `steady_clock` is used.
5. **Overfill policy changed to yours.** Record the anomaly and leave the book unchanged. The rule is now uniform: every anomaly is rejected before mutation, in v1, v2 and Python.
6. **v2 trade-offs are measured, not assumed.** Benchmarks cover shallow-to-deep operations against book depth. Real-data histograms record how deep operations actually land. The README documents where v2 loses.
7. **New:** Phase 2 deployment design (§P2) and Phase 3 live-data investigation (§P3). Four cheap Phase 1 decisions keep both phases additive (§P.2).

**Revision 3 changes, from your second review.** Architecture and scope are unchanged; these are targeted fixes only.
1. **Clock validation no longer subtracts timer overhead from percentiles.** Raw percentiles and the overhead distribution are reported side by side, and the clock is chosen on stability, monotonicity, elapsed-time agreement and overhead (§9.3).
2. **No hosting commitment before Phase 1 measures full-day peak RSS.** Every stock's book is kept regardless of how many symbols a job shows; a sizing rule picks the instance (§P2.4).
3. **Job service details:** rate limits and duplicate-job collapsing, a cache key that includes the dataset checksums and engine commit, restart behaviour, a JSON Lines progress protocol on stderr, and an exact BBO-sampling definition (§P2.2).
4. **Disk rechecked:** the raw file is ≈ 11.25 GB (gzip trailer plus a decompressed sample), about 22 GB in total; both copies are kept (§P2.3).
5. **Data licensing:** no explicit licence for the sample files was found. The data stays private, the public UI shows limited derived results, and the demo is gated until Nasdaq confirms in writing (§P2.5).
6. **Phase 3 spike made concrete:** a per-venue snapshot, buffer, gap and resync procedure, verified by checksum or an independent snapshot. A recorded replay (Milestone A) comes before a live, continuously maintained book (Milestone B), and they are claimed separately (§P3).
7. **Final decisions and remaining uncertainties** are listed at the end.

---

## P. Phases

### P.1 Order and rationale

| Phase | Goal | Effort | Gate to start the next phase |
|---|---|---|---|
| 1 | C++ engine: ITCH replay, v1, correctness, v2, benchmarks, CLI | ≈ 47 h (3 weeks plus 2–3 days, or apply the cut list) | Tag `v1.0`: all §V gates green |
| 2 | Public web demo: backend fetches the data, runs replay jobs, shows results | ≈ 16.5 h (1.5–2 weeks) | Public URL works; service results equal CLI results |
| 3 | Live data: investigate, then (if feasible) one order-level live adapter | Spike ≈ 6 h, then ≈ 10 h | Spike verdict written |

**The order is right.**
- A deployed demo is worthless until the engine is correct and measured.
- Live integration needs adapter, resync and decimal-scaling work, which is easier on a stable, tested core.
- Deploying the historical replay first gives you a public link for applications sooner.

### P.2 Phase 1 decisions that prevent refactors later

These are all small, and Phase 1 includes them:
1. **The CLI is the service's only entry point.** `rialtix_replay` writes a versioned JSON report (`"schema": 1`) and uses documented exit codes: 0 OK, 1 usage, 2 input/IO, 3 data-integrity failure such as truncation. The service runs it as a subprocess, so the engine never links any web code.
2. **`FileReader` reads any file descriptor.** `--file -` reads stdin, and nothing depends on seeking or knowing the file size. The server can stream `pigz -dc file.gz | rialtix_replay --file -`, and there is still no gzip code in C++.
3. **`Qty = std::uint64_t` from day 1.** This costs nothing in layout: v2's `Order` stays 32 B and v1's 16 B because of alignment padding. Later, crypto sizes scaled to integer lots (e.g. 1e-8 BTC) will fit. `Price` stays `uint32_t`, and adapters scale prices per instrument and reject values that don't fit.
4. **`stats/clock.hpp` hides the clock choice.** Since task 13 it holds `MonotonicRawClock` (`CLOCK_MONOTONIC_RAW`), which every Linux build can use, ARM included; task 17 decides whether TSC is added for per-message latency. `steady_clock` is not used for measurements: in this WSL guest it runs 10% fast (§9.3).
5. **Features that add work live in `replay/` only.** Snapshots, progress, stop-at-time and sampling are sink wrappers or loop bounds there. The parser and books never see them, and benchmark commands use none of them.

Deliberately **not** in Phase 1: HTTP, Docker, threads, WebSockets, JSON libraries.

---

# Phase 1 — Core engine

## 1. Requirements restated

Read one full day of Nasdaq TotalView-ITCH 5.0 from a decompressed binary file or stdin. Decode the 2-byte length framing, the 11-byte header and big-endian fields. Apply `R A F E C X D U` to per-stock books with price-time priority, and count all other types. Query best bid/ask and top-N depth at any point. Never crash on bad input: count it, log the first few, and continue.

Correctness rests on five things:
- unit tests;
- parser tests built from spec bytes;
- debug invariants;
- an independent Python reference;
- v1/v2 parity.

Then measure throughput, latency, memory and allocations repeatably, optimise once (v2), and publish with CI, a README and one before/after graph.

**Assumptions** (✔ = verified 2026-12-14):
- ✔ **Data.** `01302019.NASDAQ_ITCH50.gz` is at emi.nasdaq.com: 4,764,426,091 bytes, and the server supports range requests (`Accept-Ranges: bytes`). An md5 file is listed beside it, but the server returns 404 for it (checked 2026-12-15). Integrity is therefore checked by exact size plus gzip's built-in CRC32 over the whole decompressed stream (`pigz -t`), and we record our own sha256. Uncompressed size is **≈ 11.25 GB**: the gzip trailer gives the size mod 2³², and a decompressed 64 MB sample (ratio ≈ 2.5) selects 11.25 GB over the 15.5 GB alternative. Task 7 confirms the exact size.
- ✔ **Spec** (ITCH 5.0, revision Apr 2023):
  - Integers are big-endian and unsigned; alpha fields are space-padded.
  - Price(4) maxes out at 2,000,000,000.
  - Timestamps are nanoseconds since midnight.
  - Locates start at 1; 0 means not stock-specific.
  - Order refs are day-unique.
  - Order Delete can arrive after End of System hours.
  - The last message is always `S` with event code `C`.
- ✔ **Machine.** i7-13650HX, hybrid (6 P-cores + 8 E-cores, 20 threads). WSL2 2.7.11, which supports `wsl --manage --move`. WSL sees 7.8 GB RAM. D: has 74 GB free.
- Replay is single-threaded from the start of the file, and slices are prefixes.
- The book holds displayed Nasdaq orders only; `P`/`Q` trades don't touch it. It is Nasdaq's book, not the NBBO.

## 2. Clarifying decisions

Already decided:
- Sorted level array for v2.
- WSL on D:.
- Overfill leaves the book unchanged.
- Three phases.

Defaults, which you can override at approval:
- Public GitHub repo from day 1, MIT license.
- Colocated `src/<component>/` layout.
- Phase 1 runs past 3 weeks by 2–3 days rather than cutting scope. The cut list in §11 is the alternative.

## 3. Architecture

```
 .itch file / stdin ─read()─▶ io::FileReader ─span─▶ itch::next_frame ─span─▶ itch::parse_message ─┐
                              (1 MiB buffer,           (2-byte length,          (switch on type,    │ core events
                               tail carry-over)         zero-copy)               big-endian decode)  │ (const&)
                                                                                                      ▼
                      Sink: BookManager<Book> | SnapshotSink | LockstepSink   (all satisfy EventSink)
                                                                                                      ▼
                      books_[locate]: OrderBookV1 | OrderBookV2              (both satisfy OrderBook)
                                                                                                      ▼
                      top()/depth() → snapshot lines, digests, RunReport (text + JSON schema 1)
```

**Boundary rule.** Only `io/` and `itch/` know about files and Nasdaq; `core/` and `book/` never include them, and a CI grep enforces this. To add another source, write a new `src/<source>/` with its own framing, parser and feed loop that emit the same core events. Books and BookManager stay unchanged.

| Component | Dir | Responsibility | Source-specific |
|---|---|---|---|
| core | `src/core` | Types, event structs, `EventSink` concept, `load_be` | no |
| io | `src/io` | Sequential chunked reading from any fd | no |
| itch | `src/itch` | Spec constants, framing, parser, feed loop, message counts | **yes** |
| book | `src/book` | `OrderBook` concept, v1, v2, `IndexPool`, `BookManager<Book>`, snapshot format, digest | no |
| stats | `src/stats` | `Clock` (TSC or steady), latency histogram, peak RSS, `RunReport` | no |
| replay | `src/replay` | Glue: options, `run<Book>()`, `SnapshotSink`, `LockstepSink` | yes |
| apps | `apps/` | Thin `main`s: `rialtix_replay`, `rialtix_itch_stats`, `rialtix_parity`, `rialtix_clock_probe` | — |

### Interface sketches (signatures only)

```cpp
// core/types.hpp
using Price = std::uint32_t;  using Qty = std::uint64_t;  using QtyTotal = std::uint64_t;
using OrderId = std::uint64_t;  using InstrumentId = std::uint16_t;  using Timestamp = std::uint64_t; // source-defined ns
enum class Side : std::uint8_t { Buy, Sell };
struct Symbol { std::array<char, 8> chars; bool operator==(const Symbol&) const = default; };
// core/endian.hpp — byte-wise loads: no reinterpret_cast, no alignment or aliasing UB; N = 6 for timestamps
template <std::unsigned_integral T, std::size_t N = sizeof(T)> constexpr T load_be(const std::byte* p) noexcept;
// core/event_sink.hpp
template <class S> concept EventSink = requires(S& s) {
  s.on(std::declval<const InstrumentDirectory&>()); s.on(std::declval<const AddOrder&>());
  s.on(std::declval<const ExecuteOrder&>());        s.on(std::declval<const CancelOrder&>());
  s.on(std::declval<const DeleteOrder&>());         s.on(std::declval<const ReplaceOrder&>()); };

// io/file_reader.hpp — owns the fd (RAII) and one buffer; spans are valid until the next refill(); works for pipes
class FileReader { public:
  explicit FileReader(const std::filesystem::path&, std::size_t chunk = 1 << 20);  // "-" = stdin; throws std::system_error
  std::span<const std::byte> buffered() const noexcept;  void consume(std::size_t) noexcept;
  bool refill();                     // moves the unconsumed tail to the front, read()s more; false at EOF
  std::uint64_t bytes_read() const noexcept; };

// itch/framing.hpp, itch/parser.hpp, itch/feed.hpp
struct Frame { std::span<const std::byte> payload; std::size_t wire_size; };
std::optional<Frame> next_frame(std::span<const std::byte>) noexcept;            // nullopt = need more bytes
enum class ParseStatus : std::uint8_t { Event, Ignored, Empty, UnknownType, BadLength, BadField };
template <EventSink Sink> ParseStatus parse_message(std::span<const std::byte>, Sink&);
struct FeedStats { std::uint64_t messages, bytes, read_ns, wall_ns; std::array<std::uint64_t,256> by_type;
                   std::array<std::uint64_t,6> by_status; bool truncated_tail; };
struct FeedOptions { std::uint64_t max_messages = UINT64_MAX; stats::LatencyRecorder* latency = nullptr; };
template <EventSink Sink> void run_feed(io::FileReader&, Sink&, FeedStats&, const FeedOptions&);

// book/order_book.hpp
enum class BookResult : std::uint8_t { Ok, UnknownOrder, DuplicateOrder, ZeroQuantity, Overfill };
struct LevelView { Price price; QtyTotal qty; std::uint32_t orders; bool operator==(const LevelView&) const = default; };
struct TopOfBook { std::optional<LevelView> bid, ask; };
template <class B> concept OrderBook = std::default_initializable<B> &&
  requires(B& b, const B& cb, OrderId id, Side s, Price p, Qty q, std::span<LevelView> out) {
  { b.add(id, s, p, q) } -> std::same_as<BookResult>;   { b.execute(id, q) } -> std::same_as<BookResult>;
  { b.cancel(id, q) } -> std::same_as<BookResult>;      { b.remove(id) } -> std::same_as<BookResult>;
  { b.replace(id, id, p, q) } -> std::same_as<BookResult>;
  { cb.top() } -> std::same_as<TopOfBook>;              { cb.depth(s, out) } -> std::same_as<std::size_t>; // no allocation
  { cb.order_count() } -> std::same_as<std::size_t>;    { cb.check_invariants() } -> std::same_as<std::string>; }; // "" = OK
// Both books also expose test/debug-only: std::vector<OrderId> queue_at(Side, Price) const;

// book/book_manager.hpp — satisfies EventSink; routes by locate; counts everything
template <OrderBook Book> class BookManager { public:
  BookManager();                                   // 65,536 books: every uint16 locate is valid, no bounds check
  void on(const AddOrder&); /* …one on() per event… */
  const Book& book(InstrumentId) const;  std::optional<InstrumentId> find(std::string_view) const;
  const BookCounters& counters() const;  std::size_t live_orders() const;  std::size_t peak_live_orders() const; };

// stats/clock.hpp — MonotonicRawClock (CLOCK_MONOTONIC_RAW, a std::chrono clock) since task 13;
// a TSC Clock is added only if the §9.3 experiment passes
struct Clock { static std::uint64_t now() noexcept; static double ns_per_tick(); };
```

**Ownership.**
- Events are plain values with no pointers into the buffer.
- `BookManager` owns `std::vector<Book>(65536)`, the symbol table and counters.
- Each book owns its orders, levels and lookup.
- Apps keep everything on the stack of `run<Book>()`. There is no `shared_ptr` anywhere.

**Errors.**
- The hot path returns enums, which are counted per type and operation.
- The first 20 of each anomaly kind go to stderr with type, locate, timestamp and ids.
- Exceptions are used only at startup.
- Data never asserts. Asserts guard internal invariants in Debug only.

## 4. Data model

**Events** (`core/events.hpp`) are exchange-agnostic and default `operator==`:

| Event | Fields | From ITCH |
|---|---|---|
| InstrumentDirectory | instrument, ts, symbol | R |
| AddOrder | instrument, ts, id, side, price, qty | A, F (MPID dropped) |
| ExecuteOrder | instrument, ts, id, qty | E, C (C's print price dropped) |
| CancelOrder | instrument, ts, id, qty | X |
| DeleteOrder | instrument, ts, id | D |
| ReplaceOrder | instrument, ts, old_id, new_id, price, qty | U (side comes from the old order) |

**Verified ITCH layouts** (header: type@0/1, locate@1/2, tracking@3/2, ts@5/6). You transcribe these into `itch/messages.hpp` and `docs/itch-notes.md`.

| Type | Length | Fields (offset/size) |
|---|---|---|
| S | 12 | event_code@11/1 (`O S Q M E C`; `C` = End of Messages, always last) |
| R | 39 | stock@11/8 |
| A | 36 | ref@11/8, side@19/1, shares@20/4, stock@24/8, price@32/4 |
| F | 40 | same as A + attribution@36/4 |
| E | 31 | ref@11/8, executed@19/4, match@23/8 |
| C | 36 | ref@11/8, executed@19/4, match@23/8, printable@31/1, exec_price@32/4 |
| X | 23 | ref@11/8, cancelled@19/4 |
| D | 19 | ref@11/8 |
| U | 35 | old_ref@11/8, new_ref@19/8, shares@27/4, price@31/4 |
| Counted only | — | H 25, Y 20, L 26, V 35, W 12, K 28, J 35, h 21, P 44, Q 40, B 19, I 50, N 20, O 48 (added 2023) |

**v1:**
```cpp
struct Order { OrderId id; Qty qty; };                                        // 16 B
struct Level { std::list<Order> queue; QtyTotal total = 0; };
struct Locator { Side side; Price price; std::list<Order>::iterator it; };
std::map<Price, Level> levels_[2];          // both ascending: best bid = last, best ask = first (one type, no comparator templates)
std::unordered_map<OrderId, Locator> orders_;
```
Each add makes a list-node and hash-node allocation, plus a map node when the level is new.

**v2:**
```cpp
struct Order { OrderId id; Qty qty; Price price; std::uint32_t prev, next; Side side; };   // 32 B, 2 per cache line
struct Level { Price price; std::uint32_t count; QtyTotal total; std::uint32_t head, tail; }; // 24 B
IndexPool<Order> pool_;                     // std::vector<Order> + free-index stack; slots reused
std::vector<Level> levels_[2];              // sorted, best at back: bids ascending, asks descending
std::unordered_map<OrderId, std::uint32_t> index_;  // id → slot; STILL allocates a node per insert and may rehash
```
How the main operations work:
- **Find a level:** linear scan from the back, i.e. from the top of the book.
- **Insert or erase a level:** moves only the levels better than the touched one.
- **`top()`:** `back()`.
- **Orders** store their price, not a level index.
- **Links** are indices, never pointers, so vector growth can't leave anything dangling.

**Cost model, to be measured rather than assumed.** Let k = distance of the touched level from the top and L = levels on that side.

| Operation | v1 (`std::map`) | v2 (sorted vector) |
|---|---|---|
| Find a level | O(log L), pointer-chasing | O(k) contiguous scan |
| Insert or erase a level | O(log L) + allocate or free | O(k) `memmove` |
| `top()` | O(1) | O(1) |

v2 should win when k is small and can lose for deep operations on deep books. §9.5 measures where they cross over.

## 5. Data flow and copies

1. `read()` copies page cache or pipe data → the 1 MiB buffer. This is the only copy of raw bytes, and it is timed as `read_time`.
2. The tail carry-over moves ≤ 50 B per refill.
3. Framing returns a view, with no copy.
4. Parsing decodes into a ≤ 40 B stack event; the decode itself is the copy.
5. The sink takes the event by `const&`.
6. The book makes a pool write (v2), list and map nodes (v1), and a hash node (both).
7. Output happens only in snapshot, parity or checkpoint paths, into a reused `std::string` and buffered stream.

## 6. Key design decisions

| # | Decision | Recommendation | Why (alternatives rejected) |
|---|---|---|---|
| 1 | File reading | Chunked POSIX `read()`, 1 MiB, tail carry-over, any fd including stdin | I/O is confined to `refill()`, so it can be timed separately, and stdin enables streaming from gzip. `mmap` puts page faults inside timed regions and can't read pipes. Per-message ifstream adds overhead. The whole file doesn't fit in WSL RAM. |
| 2 | Decoding | `load_be<T, N>` byte-wise shifts | A struct overlay is UB-prone. Shifts compile to `movbe`/`bswap`. |
| 3 | Dispatch | `switch` on the type byte + template sink (`EventSink` concept) | Zero virtual calls, and inlined. A variant-based `RecordingSink` is used only in tests. |
| 4 | v1/v2 interface | Concept + templates; one binary, `--book v1\|v2` | Identical flags for both books, and no virtual call per operation. |
| 5 | Order lookup | Per-book `std::unordered_map` | Routing by locate is free, and books are self-contained. An array indexed by order ref is a measured future step. |
| 6 | v1 levels | One ascending `std::map` per side | One type, no comparator templates. |
| 7 | v2 levels | Sorted vector, best at back | No tick math, range limits, fallback path or per-stock sizing. The depth trade-off is measured (§9.5). |
| 8 | v2 orders | Per-book `IndexPool`, 32-bit indices | Removes per-order node allocations, with no global capacity guess. It does **not** make v2 allocation-free, because of hash-map nodes. |
| 9 | Books container | `std::vector<Book>(65536)` | A `uint16` locate is always in range. About 10 MB empty. |
| 10 | Latency timing | Per-message timing into a histogram, in a separate run from throughput; TSC only if validated | Batch timing hides the tail. The clock choice is decided by data (§9.3). |
| 11 | Correctness output | Text snapshots for Python; in-process lockstep for v1/v2; checkpoint digests | Each catches a different failure early. |
| 12 | Anomalies | One policy table: **validate first, never mutate on an anomaly** | Deterministic across v1, v2 and Python, and bugs stay visible. Live-feed recovery belongs to resync (Phase 3), not to guessing. |

**Anomaly policy** (`docs/itch-notes.md`, applied by v1, v2 and `ref_book.py`):

| Case | Result | Book effect |
|---|---|---|
| add: id already live; replace: new_id live and ≠ old_id | DuplicateOrder | none |
| qty 0 on add, replace, execute or cancel | ZeroQuantity | none |
| execute/cancel/remove/replace: id not live | UnknownOrder | none |
| execute/cancel: qty > remaining | **Overfill** | **none** (order stays as it was) |
| execute/cancel: qty == remaining | Ok | order removed; empty level erased |
| replace (valid) | Ok | old removed; new added at the **back** of its level with the old side, even at the same price |
| order event with locate 0 / locate with no R | counted `NoInstrument` / `UndefinedInstrument` | skipped / applied |

## 7. Risks and mitigations

**Spec and data**

| Risk | Mitigation |
|---|---|
| Misread offsets shared by C++ and Python | You transcribe the notes from the PDF and I cross-check them. Literal-byte parser tests use a distinct value per field. `itch_stats` checks that the A/F `stock` field equals the R symbol on 100% of messages. Python uses its own parser. |
| Length mismatches, unknown types | Strict `==` length check per type. Mismatches and unknown types are skipped via the length prefix and counted. Expected 0 on the 2019 file. |
| Truncated or corrupt file | Exact size + `pigz -t` (gzip CRC32 and length over the decompressed stream); sha256 recorded. `truncated_tail` → exit code 3. The last message must be **type `S` with event code `C`**, and `itch_stats` checks that the `O S Q M E C` event order holds. |
| Endianness, 6-byte timestamps | Byte-pattern tests (`01 02 … 08`); UBSan in CI. |
| E/C/X/U semantics | A full fill has no D, so qty reaching 0 removes the order. C's price is the print price, never the order's. U inherits the side and always loses priority. |
| Unknown or duplicate refs, overfills | Policy table. **Expected 0 on a full-day replay from the file start.** Any non-zero count is a bug until explained. Slices are always prefixes. |
| Crossed or locked books | Counted, not asserted. They can occur legitimately, e.g. during halts. |
| Price range | `uint32` covers the spec maximum. v2 has no window, so no fallback is needed. |

**Memory**
- Erase empty levels.
- Report peak live orders and peak RSS on every run.
- Latency goes into a ~32 KB histogram, not a 3.2 GB sample vector.
- Snapshots are streamed out.
- ASan runs only on 10–20M-message prefixes.
- Hash buckets never shrink after the peak; the README notes this.

**Benchmarking**

| Risk | Mitigation |
|---|---|
| Assuming disk I/O | Report `read_time`, `compute_time` and `total_wall_time` separately (§9.1). Record page-cache residency (`fincore`) before every run, and label runs cold or warm. Compare v1 and v2 on `compute_time`. |
| WSL2 + hybrid P/E CPU + laptop noise | AC power, Best performance mode, 1 warm-up, then ≥ 5 runs alternating v1/v2. Report median and min–max; rerun if the spread > 5%. Record `taskset` pinning and the clocksource. |
| Unreliable timer, or timer cost mistaken for operation cost | §9.3 experiment with an explicit decision rule. Raw percentiles and the timer-overhead distribution are reported separately; nothing is subtracted. |
| Dead-code elimination | Final digest printed; `DoNotOptimize`/`ClobberMemory` in micro-benchmarks. |
| Overclaiming v2 | Depth benchmarks (§9.5), allocation counts (§9.6), and the README states where v2 loses. |
| Debug build benchmarked | Build info is embedded in the report; a loud warning when it isn't a Release build. |
| No PMU counters or a `perf` mismatch in WSL2 | Probe on day 1. Fallbacks: `perf record -e cpu-clock --call-graph dwarf`, and cachegrind on a prefix. |

**Python–C++ comparison**
- Index: 0-based message index over every frame.
- Endianness: Python uses `>` in `struct`, and `int.from_bytes(…, "big")` for timestamps.
- Integers only.
- Canonical lines, with an empty field for an empty side, emitted after every event for a tracked symbol.
- Same policy table, including Overfill = unchanged.
- Python filters on the locate bytes first, for speed.

**Process**
- Scope creep: phase gates (§P.1).
- Time: cut list (§11).
- Overclaiming: numbers come only from the perf log.
- Licensing: never commit data, real-data fixtures or the spec PDF. The public repo shows only performance numbers and aggregate message counts, never prices or books (§P2.5).
- WSL move: export a backup first.
- CRLF line endings: `.gitattributes` with `eol=lf`.

## 8. Testing strategy

| Layer | Covers | Passing means |
|---|---|---|
| Endian / FileReader / framing | Byte order, 6-byte timestamps, frames and length prefixes split across chunks (7-byte chunks), zero-length frames, truncated tail, stdin pipe | Green under ASan/UBSan |
| Parser | Literal bytes per book type with a distinct value per field; ignored types; every error status | Decoded `==` expected |
| Book (typed tests: V1, V2) | Scenarios below, `check_invariants()` after every op | Identical suite green for both |
| IndexPool | Allocate, release, reuse, indices stable across growth | Green |
| Randomized differential | 1M seeded ops: near-mid prices, deep levels, replaces, ~1% anomalies | V1 == V2 (results, top, full depth) after every op; seed printed on failure |
| BookManager | Routing, counters, locate 0, undefined instrument, digest | Green |
| `itch_stats`, full day | Framing, lengths, symbol cross-check, `S`-event order, last message `S`/`C` | Zero errors |
| Debug replay | 10–20M prefix, ASan + UBSan + invariants | Zero reports |
| Python reference | 4 symbols, prefix reaching ~10M messages past the 09:30 `S`/`Q` event | Zero mismatched lines |
| Full-day lockstep | v1 vs v2, all symbols, every message | Zero divergences; equal digests and counters |
| JSON report | `python -c "import json; json.load(...)"` on CI output | Parses; `schema == 1` |

**Book scenarios:**
1. Empty book.
2. FIFO across 3 orders at one price.
3. Sorted depth on both sides.
4. Partial execute keeps queue position.
5. Exact execute removes the order and erases the level; the next level becomes best.
6. Partial cancel; cancel to zero.
7. **Overfill on execute and on cancel returns `Overfill` and leaves the book byte-for-byte unchanged.**
8. Delete from the middle of a queue.
9. Replace at the same price goes to the back.
10. Replace to a new price.
11. Replace with an unknown old id, or a live new id, leaves the book unchanged.
12. Duplicate add; zero-qty add.
13. Emptying a whole side.
14. Crossed input is accepted.
15. Depth with N greater than the number of levels; N = 0.
16. A level total above 2³².
17. Extreme prices.
18. Inserting and erasing levels at the front, middle and back.
19. Reusing an id after its removal.
20. Executions interleaved across both sides.

## 9. Performance methodology

### 9.1 Timing definitions (every replay report)

| Metric | Definition |
|---|---|
| `total_wall_time` | `CLOCK_MONOTONIC_RAW` (`stats::MonotonicRawClock`) from just before the first `refill()` to just after `run_feed` returns, summed over calls when checkpoints split the run. Excludes process start, digests and report writing. Not `steady_clock`: it runs 10% fast in this WSL guest (§9.3). |
| `read_time` | Sum of time inside `refill()`: the `read()` syscalls plus the tail move. The bytes may come from the page cache, the SSD or a pipe, and the report never says which unless measured. |
| `compute_time` | `total_wall_time − read_time`: framing, parsing, book updates and loop overhead. |
| `throughput` | messages ÷ `compute_time`. The headline v1/v2 metric. |
| `read_throughput` | bytes ÷ `read_time`. Labelled with cache state. |
| Cache state | `fincore` residency of the input file before the run. Cold runs use `sync; echo 3 \| sudo tee /proc/sys/vm/drop_caches` and are labelled cold. |

Other metrics:
- Parse-only throughput (`itch_stats`).
- Latency p50/p90/p99/p99.9/max, overall and per type.
- Peak RSS (`getrusage`) and peak live orders.
- Allocations per message (§9.6).

### 9.2 Protocol

- **Build:** `gcc-release` (`-O3 -DNDEBUG -g`; `-g` doesn't change codegen). No sanitizers, no invariants, no `-march=native`. Same binary for both books.
- **Runs:** `tools/bench.sh` does 1 warm-up, then 5 runs alternating v1/v2, and writes JSON to `docs/results/<date>/`. Report the median with min–max.
- **Per perf-log entry:** commit, flags, compiler, CPU, WSL kernel, clocksource, RAM, power mode, cache state, `taskset` setting, runs, hypothesis → outcome. Failures are logged too.

### 9.3 Clock validation (decides TSC vs `steady_clock`)

Facts so far:
- Every vCPU reports `constant_tsc nonstop_tsc tsc_reliable tsc_known_freq`.
- The clocksource is `tsc`.

So `steady_clock` (vDSO `CLOCK_MONOTONIC`) and raw `rdtsc` read the **same counter**. The question is overhead, resolution and stability, not which one is "true time".

**Found in task 13 (2026-12-16):** that holds for the counter but not for the scale. `CLOCK_MONOTONIC` applies the kernel's tick adjustment, and here the tick is 11000 µs instead of 10000, so `steady_clock` runs exactly 1.100× fast against the host. `CLOCK_MONOTONIC_RAW` (TSC × calibrated frequency, no adjustment) agrees with the host (environment.md, Clock). Throughput timing therefore already uses `MonotonicRawClock`. In this experiment, read every "`steady_clock`" below as `MonotonicRawClock`: it is the reference in (2) and (4), and the fallback in the decision rule.

`rialtix_clock_probe` (you write it) checks four things:
1. **Overhead:** 10M back-to-back pairs of `tsc_now()` (fenced `rdtsc`) and of `steady_clock::now()`. Record the median, p99 and max of the empty interval.
2. **Calibration stability:** ticks/ns against `steady_clock` over 30 × 1 s windows. Run unpinned, then pinned to vCPU 0, then pinned to vCPU 19, across 3 process runs.
3. **Monotonicity under migration:** 100M TSC reads while the thread hops vCPUs via `sched_setaffinity`. Count negative deltas.
4. **Representative workload:** replay a 10M-message prefix in latency mode twice with each clock, interleaved (TSC, steady, TSC, steady). For each run, record the **raw** per-type p50/p99/p99.9/max exactly as measured. Also record the whole run's elapsed time as measured by the clock under test and by `steady_clock`.

**What is reported, and what is not.**
- Raw latency percentiles are reported as measured.
- The timer-overhead distribution from step 1 (median, p99, max of an empty pair) is reported **beside** them, never subtracted.
- Reason: overhead is not additive. Fences serialise the pipeline, the timer read competes for the same execution resources as the measured work, and each clock perturbs it differently. A "corrected" percentile would be a number nobody measured.
- The README states it plainly: "each per-message figure includes one timer pair (median X ns, p99 Y ns)."

**Decision rule** (based only on the controlled comparison). Use TSC only if all of these hold:
- (2) calibration varies ≤ 0.1% across windows, pins and runs;
- (3) zero negative deltas;
- (4) whole-run elapsed by TSC agrees with `steady_clock` within 0.1%, and the run-to-run spread of raw p50/p99 under TSC is no worse than under `steady_clock`;
- (1) TSC's overhead median and p99 are clearly lower (≥ 2× smaller median).

Otherwise use `steady_clock` everywhere. Either way, the decision and its data go into the perf log and §9 of the README.

**Documented limitations** (README §9, whichever clock wins):
- Per-message figures are upper bounds that include timer cost; values close to the overhead median say little about the operation itself.
- Per-message timing serialises messages, so latency × count ≠ replay time. Throughput comes only from separate untimed runs (§9.4).
- `taskset` pins a vCPU, not a physical core. The Windows host can place it on a P-core or an E-core, which can make distributions bimodal; this is reported, not hidden.
- Tails beyond p99.9 on a laptop include host interrupts and scheduling. Max is reported but not interpreted.

### 9.4 Latency runs

Per-message timing around `parse_message` + apply, into 1 ns buckets up to 4 µs plus an exact overflow list. These are separate runs from throughput runs, because per-message timing (and fences) suppress overlap between messages. Reports show raw percentiles with the timer-overhead distribution next to them (§9.3).

### 9.5 v2 depth trade-off benchmarks

**Google Benchmark matrix**, for both books:
- Book prefilled with L ∈ {1, 10, 100, 1,000} levels per side, 4 orders per level.
- Operation at depth k ∈ {0, 1, 10, 100, L−1}:
  - add to an existing level;
  - add creating a new level (insert);
  - cancel that empties a level (erase);
  - partial cancel (search only);
  - execute at the top.

Plot ns/op against k for each L. The README shows the crossover.

**Real-data distribution.** A `RIALTIX_BOOK_STATS` compile flag, off in benchmark builds, makes v2 record:
- a histogram of k for every operation;
- a histogram of levels per side.

The flag is used in a separate stats run on the full day. This shows whether real activity sits where v2 is fast.

**README.** States the measured result plainly, including any regime where v1 is faster.

### 9.6 Allocation accounting

Run `heaptrack` (free, no code changes) on a 10M prefix for v1 and v2. Report allocations per message and peak heap. The expected story is v2 ≈ 1 per add (hash node) against v1 ≈ 2–3, but the claim is whatever heaptrack shows.

### 9.7 Profiling

Flame graph of v1 before writing v2, with 3 written hypotheses. Re-profile after v2.

## 10. Repo layout and build system

```
rialtix/
├── CMakeLists.txt  CMakePresets.json  .clang-format  .gitignore  .gitattributes  README.md  LICENSE
├── cmake/        Warnings.cmake  Sanitizers.cmake  Dependencies.cmake  BuildInfo.cmake
├── src/  core/ io/ itch/ book/ stats/ replay/     (headers and sources together, include root = src/)
├── apps/         replay.cpp  itch_stats.cpp  parity.cpp  clock_probe.cpp
├── tests/        core/ io/ itch/ book/ replay/   (one GoogleTest binary)
├── bench/        book_depth_bench.cpp  parser_bench.cpp
├── tools/        slice_itch.py  ref_book.py  compare_snapshots.py  plot_results.py  bench.sh  requirements.txt
├── docs/         DESIGN.md  PROJECT_DESCRIPTION.md  itch-notes.md  environment.md  correctness.md  perf-log.md  img/  results/
├── data/         (git-ignored; on the dev machine the data lives in WSL at ~/rialtix-data instead)
└── .github/workflows/ci.yml
```

- **CMake ≥ 3.25 + Ninja**, C++20, extensions off, ccache if found. GoogleTest and Google Benchmark via FetchContent with pinned tags.
- **Warnings:** `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow`, made errors in CI.
- **Presets:**
  - `gcc-debug`: ASan + UBSan, `-fno-sanitize-recover`, invariants on.
  - `gcc-release`.
  - `clang-debug`.
  - `clang-release`.
  - Build directories are `build/<preset>`.
- **Targets:** `rialtix_core` (INTERFACE), `rialtix_io`, `rialtix_itch`, `rialtix_book` (core only), `rialtix_stats`, `rialtix_replay_lib`, the four apps, `rialtix_tests`, `rialtix_bench`.
- **CI** (`ubuntu-24.04`):
  - Build + `ctest` for `gcc-debug` and `clang-release`.
  - JSON report parse check.
  - `clang-format --dry-run --Werror`.
  - Boundary grep: `src/core` and `src/book` must not include `itch/` or `io/`.
  - Benchmarks are built but never run in CI.

## 11. Phase 1 milestones (≈47 h; "You" = you write it; "AI" = I generate it, you review)

### Week 1: foundations and v1 (≈13 h)

| # | Task | Owner | Est. | Acceptance |
|---|---|---|---|---|
| 1 | WSL move to D: (export a backup first); toolchain (gcc-13, clang, cmake, ninja, ccache, gdb, python3-venv, pigz, heaptrack, valgrind, linux-tools); VS Code Remote-WSL; PMU probe; download + integrity check | You (I give commands) | 1.5 h | Size matches, `pigz -t` passes, sha256 recorded; versions, clocksource and TSC flags in `docs/environment.md` |
| 2 | Skeleton: CMake, presets, deps, warnings, sanitizers, build_info, formats, `.gitignore`/`.gitattributes`, CI, smoke test, `DESIGN.md`, perf-log template | AI | 1.5 h (+0.5 review) | All presets build and test locally; CI green |
| 3 | Core headers: types (`Qty = uint64_t`), events, `BookResult`, views, both concepts | You | 1.5 h | GCC and Clang compile; `static_assert(sizeof(...))` on layouts |
| 4 | OrderBookV1 part 1: add, remove, top, depth, `queue_at`, `order_count` | You | 2.5 h | First scenarios pass |
| 5 | OrderBookV1 part 2: execute, cancel, replace, anomaly policy (Overfill = unchanged), invariants | You | 2 h | Policy table honoured |
| 6 | Typed test suite (§8) | You (+AI for repetitive cases) | 2.5 h | Green under ASan/UBSan, locally and in CI |
| 7 | Decompress; `docs/itch-notes.md` (offsets, semantics, policy, snapshot format, `S`/`C` rule) | You (AI cross-checks against the spec) | 1.5 h | Zero discrepancies against the spec |

### Week 2: real data end to end (≈16 h)

| # | Task | Owner | Est. | Acceptance |
|---|---|---|---|---|
| 8 | `load_be<T, N>` + tests | You | 1 h | Pattern tests pass; codegen noted |
| 9 | FileReader (any fd, stdin) + `next_frame` + tests | You | 2 h | Split, truncation and pipe cases pass |
| 10 | Parser + literal-byte tests | You | 2.5 h | One test per type plus error cases |
| 11 | `run_feed` + `rialtix_itch_stats` | You | 1.5 h | Full day: 0 BadLength, UnknownType and truncations; 100% symbol match; `S` events in `O S Q M E C` order; **last message `S` with code `C`**; timestamps never decrease (needed by §P2.2 sampling); counts in the notes; parse-only throughput logged |
| 12 | `BookManager` + counters + anomaly log + digest + live/peak orders + tests | You | 2 h | Scripted-stream tests pass |
| 13 | `rialtix_replay`: CLI, `--book`, `--file -`, `--max-messages`, JSON schema 1, exit codes, checkpoints, the three timing metrics; full-day v1 run | You (AI: arg/JSON boilerplate) | 2 h | Full day OK; anomalies 0 or explained; full-day peak RSS (all books) logged; Debug + ASan clean on a 10M prefix |
| 14 | `slice_itch.py`, `compare_snapshots.py` (AI); `SnapshotSink` + `--track`/`--snapshots` (You) | AI + You | 1.5 h | Snapshot format as documented |
| 15 | `tools/ref_book.py` (same policy table) | You | 2.5 h | Runs on the slice |
| 16 | Reference comparison: 4 symbols (most active, sub-$1, > $1,000, most replaces) | You | 1 h | Zero mismatches; `docs/correctness.md` |

### Week 3 (+2–3 days): measure, optimise, present (≈18 h)

| # | Task | Owner | Est. | Acceptance |
|---|---|---|---|---|
| 17 | `rialtix_clock_probe` + §9.3 experiment; decide the clock | You | 1.5 h | Decision and data in the perf log |
| 18 | Latency mode (`Clock` + histograms); `tools/bench.sh` (AI); v1 baseline with cache-state labels | You + AI | 2 h | Baseline entry complete |
| 19 | Profile v1, flame graph, 3 hypotheses | You | 1 h | Logged |
| 20 | `IndexPool` + tests; v2 orders (pool, intrusive FIFO, id → slot) | You | 2.5 h | Pool tests pass |
| 21 | v2 sorted levels, queries, invariants; add V2 to the typed suite | You | 2.5 h | Entire suite passes unchanged for V2 |
| 22 | Randomized differential test + `rialtix_parity` full-day lockstep | You | 1.5 h | 0 divergences; equal digests and counters |
| 23 | Depth benchmark matrix (§9.5) + `RIALTIX_BOOK_STATS` full-day run | You | 2 h | Crossover plot; k distribution logged |
| 24 | v2 measurement (same protocol) + heaptrack for v1 and v2 | You | 1.5 h | Before/after table with spread; allocations per message; full-day peak RSS for v1 and v2 (input to the Phase 2 sizing rule) |
| 25 | `plot_results.py`: one before/after graph (+ the depth plot used inside the README) | AI | 0.5 h | Graphs in `docs/img` |
| 26 | README (what/why, architecture, build/run, correctness, results + environment, v2 trade-offs, lessons, next steps); clean-clone check; tag `v1.0` | You (AI edits) | 3 h | Fresh clone reproduces the tests; every number traces to the perf log |

**If behind, cut in this order:**
1. Per-type latency histograms.
2. The Clang CI job.
3. The `RIALTIX_BOOK_STATS` real-data run (keep the synthetic matrix).
4. Cold-cache runs (keep warm runs with the residency recorded).

**Never cut:** parser literal-byte tests, the Python reference, lockstep parity, the clock decision, the honest perf log.

## 12. What not to build in Phase 1

- `mmap`, `io_uring` or `O_DIRECT` readers; gzip in C++.
- CLI, logging or JSON libraries; strong-type libraries.
- Virtual interfaces or plugin registries.
- Threads, SPSC queues, SIMD, prefetching, a custom hash map, an array indexed by order ref, LTO/PGO, `-march=native`. At most, list them as next steps.
- Trade tape, VWAP, NOII, MWCB processing; MPID books; the NBBO.
- The Python reference on the full day; full-depth dumps of every symbol.
- Any HTTP, Docker or WebSocket code (Phases 2 and 3).

---

# P2. Phase 2 — Remote deployment (after `v1.0`)

## P2.1 Goal and constraints

What you get:
- A public web page where you request a historical replay, watch its progress, and inspect best bid/ask, depth and replay statistics.
- The C++ engine runs on a remote backend, which fetches the dataset itself.
- Nothing runs or downloads on your laptop.

The constraints:
- The engine's code and benchmarks are untouched.
- The local CLI keeps working exactly as before.
- Service runs are never reported as benchmarks.

## P2.2 Architecture (one small VM, recommended)

```
 Browser ──HTTPS──▶ Caddy (TLS via Let's Encrypt, serves static frontend)
                        │ /api/*
                        ▼
                    API service (Python FastAPI, 1 process) ── SQLite (jobs) ── results/*.json (cache)
                        │ single worker; subprocess with argv list (never a shell); timeout; cancel = SIGTERM
                        ▼
   pigz -dc /data/itch/01302019.NASDAQ_ITCH50.gz ─pipe─▶ rialtix_replay --file - --book v2 --progress-every 5000000
   (or the raw file if stored)                             --track AAPL,MSFT --stop-at 10:30:00 --dump-depth 10
                                                           --sample-bbo 1s --report job.json
```

**Why a subprocess and not a linked library (pybind11)?**
- A crash or out-of-memory in a job can't take down the API.
- The CLI stays the single tested entry point.
- The engine gains no web dependencies.
- Kill and timeout are trivial.
- Process start-up (milliseconds) is negligible against jobs lasting seconds to minutes.

**Why Python for the glue?** HTTP, a job table and a static page are not the C++ story. Keeping them out of C++ keeps the engine small and the attack surface away from it. I generate this glue and you review it. The alternative is all-C++ with `cpp-httplib`, which is more code and gives little learning on the interesting part. Decide at Phase 2 start.

**Job model:**
- `POST /api/jobs` with `{dataset, book, symbols ≤ 3, until, depth}` validates against an allowlist:
  - dataset dates from the manifest;
  - symbols matching `^[A-Z.]{1,8}$` and present in the dataset's directory;
  - a time window between 04:00 and 20:00.
- It returns `202 {id}`. If a job with the same cache key already succeeded, that job is returned. If one is queued or running, its id is returned, so nothing runs twice.
- `GET /api/jobs/{id}` returns status (queued/running/succeeded/failed/cancelled), progress (messages, exchange time reached, % of the requested window), and result or error.
- `DELETE /api/jobs/{id}` cancels a job.
- `GET /api/datasets`, `GET /api/symbols?q=` serve the dataset manifest and symbol search.

**Cache key:** `sha256` of canonical JSON (sorted keys, no whitespace) containing:
- `dataset_id`, plus the dataset's checksums from the manifest: our sha256 of the `.gz` and of the raw file;
- the engine's `git_commit`, `build_type` and compiler, taken from `build_info` (which Phase 1 already embeds in every report and prints with `rialtix_replay --version`);
- the report `schema` version;
- normalised parameters: book, sorted upper-case symbols, `until`, `depth`, sample interval.

A new engine build or dataset therefore never serves a stale result. Builds from a dirty tree (`git_commit` ending in `-dirty`) are never cached.

**Rate limiting and abuse protection** (enforced in the API; Caddy only terminates TLS):
- `POST /api/jobs`: a token bucket of 5 per hour per client IP, at most 1 queued-or-running job per IP, and a global queue of ≤ 10. Over any limit → `429` with `Retry-After`.
- Identical submissions collapse onto the existing job through the cache key, so repeated clicks and retry loops cost nothing.
- `GET` endpoints: 60 requests per minute per IP. The job page polls every 2 s.
- Request bodies ≤ 4 KB, with a strict schema (unknown fields rejected).
- The client IP comes from `X-Forwarded-For` only when the request arrives from the Caddy container; otherwise the socket address is used.
- A kill switch (environment variable) stops new submissions without a redeploy.
- Limiter state lives in memory (one API process). A restart resets it, which is acceptable at this scale.

**Run limits:**
- One job runs at a time, with a 20-minute timeout.
- Subprocess memory is capped (`prlimit --as` or container `mem_limit`) at measured peak RSS + 25%.
- The service runs as non-root; the firewall allows only 22/80/443, with SSH keys only.

**Restart behaviour:**
- **Completed results persist.** The SQLite row and `results/<key>.json` live on the persistent volume. Results are written to a temp file and renamed atomically, so a crash never leaves a half-written result.
- **Interrupted jobs fail.** On API start-up, any job still marked `running` becomes `failed` with `error = "interrupted by restart"`, and its partial files are deleted. The user resubmits; the same parameters give the same cache key.
- **Queued jobs stay queued** and run in order, because none of their work had started.
- **No automatic resumption** of interrupted runs. Replay is deterministic, so restarting from the beginning is the simplest correct recovery.

**Frontend:**
- Static HTML and vanilla JS with one small chart library (uPlot). No build chain.
- Pages:
  - Home: what RialTix is, a link to the repo, the headline benchmark numbers copied from the perf log and labelled as such.
  - New replay form.
  - Job page: progress bar; depth ladder at the cut-off time; BBO chart sampled every 1 s; message-type and anomaly counts; timing labelled "service run, not a benchmark".

**Engine additions** (you write them in C++, in `replay/` only):
- `--progress-every N`: structured progress on stderr (protocol below). It is implemented as a loop bound (feed N messages, emit one line, continue), so there is no per-message check.
- `--stop-at HH:MM:SS`: every message with ts ≤ the cut-off is applied, and the run stops before the first message with ts > the cut-off.
- `--dump-depth N` (N ≤ 10) for tracked symbols at the stop point.
- `--sample-bbo 1s` (definition below).

**Progress protocol: JSON Lines on stderr, `"v": 1`.** One object per line, flushed after each line:
```
{"v":1,"type":"start","book":"v2","git_commit":"…","dataset_id":"…"}
{"v":1,"type":"progress","messages":5000000,"bytes":182340112,"exchange_ns":34512000000000,"elapsed_ms":2210}
{"v":1,"type":"anomaly","kind":"UnknownOrder","locate":13,"ts":34512000001234,"id":…}
{"v":1,"type":"done","status":"ok","messages":…,"report":"job.json"}
{"v":1,"type":"error","exit_code":3,"message":"truncated input"}
```
- `--progress-every` switches **all** of the engine's stderr output to this format. Without it, stderr stays human-readable for the CLI.
- `anomaly` lines are the same first-20-per-kind log as Phase 1, in JSON form.
- stdout is unused by the service. The full result goes to the `--report` file.

**How the API consumes it:**
- It reads the subprocess's stderr line by line (asyncio).
- A line that parses as JSON with `v == 1` updates the job's in-memory state, with at most one SQLite write per second. Progress % = (`exchange_ns` − first timestamp) ÷ (`until` − first timestamp).
- Any other line (a sanitizer report, a crash message) goes into a capped 64 KB job log, which is shown when the job fails.
- **The exit code is the source of truth.** The `done` line is a consistency check. Exit 0 without a readable report counts as failed.

**BBO sampling definition.** Boundaries are whole seconds of exchange time, t_k = k · 10⁹ ns since midnight, from the first boundary ≥ the first message's timestamp up to the last boundary ≤ the stop point.
- The sample at t_k is each tracked symbol's best bid and ask (price, qty, orders) **after applying every message with ts ≤ t_k**. It is the last known book state at or before the boundary, and a message with ts exactly t_k is included.
- Implementation: before applying a message with timestamp ts, emit every pending boundary t_k < ts. At the end of the stream or the stop point, emit the remaining boundaries ≤ the stop point.
- A second with no events repeats the previous state. An empty side is `null`.
- This relies on non-decreasing timestamps, which `itch_stats` checks in Phase 1 (task 11).
- Size: ≤ 57,600 samples per symbol per day, so ≤ ~173k rows for 3 symbols.
- Unit tests with synthetic events cover:
  - an event exactly on a boundary;
  - several empty seconds in a row;
  - a boundary before the first event for that symbol;
  - a stop point between boundaries;
  - several events within one second, where only the last state counts.

**Acceptance:** progress and sampling tests pass, and re-running `tools/bench.sh` with the flags off shows no throughput change beyond the logged spread.

## P2.3 Data retrieval on the backend

- **Source:** the original public directory, emi.nasdaq.com. Verified today: HTTPS, 4,764,426,091 bytes, `Accept-Ranges: bytes` (resumable). The listed md5 file is not served (404).
- **`tools/fetch_dataset.sh DATE`** (AI) is idempotent:
  - `curl -fL -C -` into `/data/itch/`, then a size check and `pigz -t`;
  - writes a manifest (sizes, sha256 of the `.gz` and raw files, message count, symbol list from `rialtix_itch_stats --json`).
- **Disk budget (rechecked).** The gzip trailer plus a decompressed 64 MB sample put the raw file at **≈ 11.25 GB** (≈ 2.36× the `.gz`, not 3×). Task 7 confirms it.

  | Item | Size |
  |---|---|
  | `.gz` (as downloaded) | 4.76 GB |
  | raw `.itch` | ≈ 11.25 GB |
  | OS + Docker images (runtime stage only) | ≈ 5 GB |
  | results, SQLite, capped logs | < 1 GB |
  | **Total** | **≈ 22 GB** (≈ 26 GB if the raw file turned out to be the 15.5 GB alternative) |

- **Retention: keep both copies.**
  - The `.gz` is the verified original (exact size and gzip CRC32, sha256 recorded), so the data can be re-verified or re-decompressed without depending on Nasdaq still hosting it.
  - The raw file makes jobs fast, with no gzip decode.
  - On a disk under ~35 GB, keep only the `.gz` and stream `pigz -dc` into `--file -`. Jobs are then slower; measure both and record them in `docs/deployment.md`.
  - `fetch_dataset.sh` checks free space before decompressing.
- The manifest records the sizes, the sha256 of both files, the message count and the symbol list. The sha256 feeds the cache key.
- Locally, D: has 74 GB free, so the WSL disk holds both copies plus builds.
- **The data stays private** (§P2.5): the dataset volume is never mounted into Caddy, and there is no download endpoint.
- **Availability risk:** Nasdaq could remove the file. After the first fetch, the copy on the persistent volume is the source of truth, so don't depend on re-downloading.
- **Cloud alternative (not needed for Phase 2):** Databento's historical XNAS.ITCH in its MBO (order-level) schema. It is usage-based, and new users get $125 in free credit. It's a different format (DBN), so it would need a second adapter, which is a good test of the source-agnostic boundary. See §P3.

## P2.4 Hosting evaluation (prices checked 2026-12-14; recheck at signup)

**No instance is chosen until Phase 1 has measured full-day peak RSS** (tasks 13 and 24). The engine keeps every stock's book for the whole day even when a job shows 1–3 symbols. A job's memory is therefore the full-day peak RSS of the chosen book, whatever symbols are requested.

**Sizing rule:**
- RAM ≥ peak RSS × 1.25 + ~1 GB for the OS, Docker, the API, Caddy and `pigz`. If both books are offered, use the larger peak.
- 2 vCPUs (replay plus `pigz`).
- ≥ 30 GB persistent disk (§P2.3).
- No execution time limit; a public HTTPS endpoint.

| Measured peak RSS | Instance |
|---|---|
| ≤ ~2.2 GB | Hetzner CX23 (4 GB) |
| ≤ ~12 GB | Hetzner CX43 (16 GB). If v1 alone is the problem, offer only v2 on CX23. |
| Larger | Unexpected: investigate before deploying |

**Contingency, not planned work:** a `--books tracked` replay mode that applies events only for tracked locates. Books are independent per locate, so the tracked books come out identical; that is checked by comparing tracked-book digests against a full run. It's used only if the measured RSS makes every affordable instance too small.

| Option | Specs and cost | Verdict |
|---|---|---|
| **Hetzner Cloud CX23 / CX43** | CX23: 2 shared vCPU, 4 GB, 40 GB SSD, ~€5.49/mo + €0.50 IPv4. CX43: 8 vCPU, 16 GB, 160 GB, ~€16.49/mo. Germany/Finland | **Preferred provider; the size comes from the sizing rule.** Flat price, persistent disk, no execution limits, plain x86 Linux (same as WSL). |
| Fly.io | Per-second Machines; volumes $0.15/GB-month (~$4.50 for 30 GB, billed even when stopped); a 2-vCPU, 4 GB machine is ~$25/mo always-on | Viable with auto-stop, but auto-stop can stop a machine mid-job when there's no HTTP traffic, so it needs care. More cost variance. |
| Oracle Cloud Always Free | Ampere A1 Arm: now 2 OCPU / 12 GB for Always Free tenancies; 200 GB block storage | Free, but Arm (needs the portable `Clock`), capacity and sign-up friction, and **idle instances are reclaimed** (low CPU, memory and network over 7 days). A rarely-used demo is at real risk. |
| Hugging Face Spaces | CPU Basic (2 vCPU, 16 GB, 50 GB ephemeral) | New Docker/compute Spaces now require a paid plan. It also sleeps after 48 h and the disk is ephemeral, so the 4.8 GB fetch repeats on each wake. Not recommended. |
| Serverless (Cloud Run jobs, Lambda) | Cloud Run jobs up to 32 GiB, but its in-memory filesystem uses RAM; Lambda has a 15-min / 10 GB limit | More moving parts (service + job + bucket + IAM) and data staging per run. Lambda is ruled out. Not worth it here. |

**Deployment mechanics:**
- A multi-stage Dockerfile: build with gcc-13, run on slim Ubuntu.
- `docker compose` with app + Caddy and restart policies.
- GitHub Actions builds the image and pushes to GHCR.
- Deploying = `docker compose pull && docker compose up -d`.
- HTTPS on a free DuckDNS subdomain or a cheap domain.

## P2.5 Data licensing and what the public UI may show

**What was checked (2026-12-14; not legal advice):**
- emi.nasdaq.com hosts the sample files (an md5 file is listed) but **no licence, README or terms**.
- Nasdaq's data FAQ points to that directory as "sample data" without stating usage terms.
- nasdaqtrader.com's copyright notice reserves all rights in its content: nothing may be copied, distributed or displayed without Nasdaq's prior written consent, except fair use. Whether the sample files count as that content is unclear.
- Nasdaq's data policies license and charge for distributing Nasdaq data **and derived data**. How that applies to a 2019 sample file used for education is not stated.
- ITCH® and TotalView® are Nasdaq trademarks.

So the plan does **not** assume that a publicly downloadable file may be redistributed, or that derived data may be shown without limits.

| Use | Assessment | Plan |
|---|---|---|
| Download and process privately for education (laptop, private server) | Low risk: the files are offered for public download | Do it |
| Store on a cloud server we control, never exposed | Low risk: still private processing | Dataset volume never served; no download endpoint |
| Commit data, slices or real-data test fixtures to GitHub | Redistribution | **Never.** Tests use hand-built bytes; `data/` is ignored; CI never downloads data |
| Publish performance numbers and aggregate message counts (README) | Low risk: describes our software, not the market | Do it |
| Show derived market results (BBO, depth) on a public page | **Uncertain** | Limited exposure plus an access gate until written permission |
| Bulk derived data (order-level events, message dumps, full books, CSV export) | Likely redistribution | **Never exposed** |

**What the UI exposes:**
- Aggregate replay statistics: message and anomaly counts, timings.
- For ≤ 3 symbols per job: BBO sampled at 1 s, and top-10 depth at the chosen time.
- No order ids, per-message data, raw bytes or bulk export, and no API for paging through a whole day.

**Access gate:**
- Until Nasdaq confirms in writing, `/api/*` and the job pages require an access code that you share with recruiters and interviewers. It is one environment variable, checked by the API.
- The home page (what RialTix is, the repo link, benchmark numbers) stays public.
- If Nasdaq says no, or never answers, the gate stays. Alternatively, the public demo can run on synthetic streams from the Phase 1 randomized generator.

**Attribution and disclaimer** on every page: "Derived from Nasdaq TotalView-ITCH 5.0 sample data (30 Jan 2019). Educational project, not affiliated with Nasdaq, not for trading."

## P2.6 Phase 2 tasks (≈16.5 h)

| # | Task | Owner | Est. | Acceptance |
|---|---|---|---|---|
| D0 | Email Nasdaq (the data-policies contact on nasdaqtrader.com) describing the exact use and what the UI shows; record the answer in `docs/deployment.md` | You | 0.5 h | Sent; the gate stays until a written yes |
| D1 | Engine flags (`--progress-every`, `--stop-at`, `--dump-depth`, `--sample-bbo`) as `replay/` wrappers, progress protocol + tests | You | 3 h | Progress and BBO-sampling tests pass; benchmark unchanged with flags off |
| D2 | `fetch_dataset.sh` + manifest + `itch_stats --json` symbol index | AI (+You for the C++ flag) | 1.5 h | Fresh server fetches, verifies and indexes unattended |
| D3 | Dockerfile, compose, Caddy, GHCR workflow | AI | 1.5 h | Image builds in CI; runs locally in WSL |
| D4 | API + job runner (validation, rate limits, dedupe, cache key, access gate, stderr consumer, cancel, timeout, restart recovery) + tests | AI (You review 1 h) | 3 h | Tests show: 429s at the limits; duplicate submissions return one job; the cache key changes with the dataset checksum or engine commit; kill mid-job → `failed` and resubmittable, completed results survive |
| D5 | Frontend (form, progress, depth ladder, BBO chart, stats) | AI (You review 1 h) | 3 h | Usable on desktop and mobile |
| D6 | Provision the instance picked by the sizing rule (§P2.4), firewall, SSH keys, deploy, HTTPS | You (I give exact steps) | 2 h | Public URL is live; a full-day job's peak RSS on the server matches the Phase 1 measurement |
| D7 | `docs/deployment.md` + README section (architecture, cost, limits, "service timings ≠ benchmarks") | You | 1 h | Reviewed |

**Phase 2 is done when** a remote user completes a full-day job for 2 symbols with live progress, and the job's JSON equals the CLI's JSON for the same parameters (timing fields excluded). It must also survive a server restart.

---

# P3. Phase 3 — Live market data (investigate first)

## P3.1 Findings: genuine order-level data vs ordinary quote/trade APIs

You can only *reconstruct* a limit order book from **order-level (L3 / market-by-order)** data: individual order adds, modifies, executions and deletes with order ids.
- **L2** (aggregated depth by price) supports a depth *display* but not per-order queues or priority.
- **L1/NBBO** quotes and trades support neither.

| Source | Level | Order-level? | Access (as checked) | Fit for RialTix |
|---|---|---|---|---|
| Nasdaq TotalView-ITCH, direct | L3 (ITCH 5.0 over MoldUDP64/SoupBinTCP) | Yes | Nasdaq agreements and fees; extranet or colocation connectivity (the FPGA feed requires 10/40 Gb links in Carteret, NJ), or an authorized vendor | **Not feasible for an individual.** |
| Databento XNAS.ITCH, live | L3 (MBO, normalized DBN) | Yes | Requires a Plus/Unlimited plan (four-figure monthly license fees on their pricing page) plus a Nasdaq license. Databento states this is for commercial users with a business entity, and that Nasdaq doesn't let individuals start a license. | **Not feasible for an individual.** |
| Databento XNAS.ITCH, historical | L3 (MBO) | Yes | Usage-based; $125 free credit for new users | Feasible as a **cloud historical** source through a second adapter. Not live. |
| Nasdaq cloud APIs (REST/Kafka) | Product-dependent | TotalView possible | Nasdaq licensing | Not feasible without a license. |
| Massive (formerly Polygon) | NBBO quotes + trades | **No** (no depth for any asset class, per their docs) | API key | Can't rebuild a book. |
| Alpaca | NBBO quotes + trades | **No** (top of book only, per their staff) | Account | Can't rebuild a book. |
| IEX HIST | DEEP (price-level L2) + TOPS, free pcap, T+1, trailing 12 months | **No** for DEEP. IEX's order-by-order product is DEEP+ (real-time, connectivity required). | Free download | An honest *second-exchange historical parser* for L2 only. Optional. |
| **Bitstamp WebSocket v2 `live_orders`** | L3: individual order created/changed/deleted | **Yes** | Live channel **and** the REST snapshot `GET /api/v2/order_book/{pair}/?group=2` (individual orders with ids, plus a `microtimestamp`) are **public, no account**. The gap-recovery endpoint `POST /api/v2/order_data/` needs **API-key-signed requests** (account required). | **Default Phase 3 venue** (no account needed). Recovery is by re-snapshot. |
| Kraken WebSocket v2 `level3` (`wss://ws-l3.kraken.com/v2`) | L3 + CRC32 checksum of the top 10 levels per side in every update | Yes | **Authenticated token** (account with an API key); ≤ 200 symbols per connection; depth 10/100/1000 (the book is truncated to the subscribed depth) | Stronger alternative. The in-stream checksum *proves* the book after every update. Used if an account is easy to get. |
| Coinbase Exchange `full`/`level3` | L3 | Yes | Authenticated Coinbase Exchange (institutional) account | Not practical. |

**Claim discipline (goes in the README).**
- "Full order book reconstruction" is claimed only for ITCH files, Databento MBO, Bitstamp `live_orders` or Kraken `level3`.
- Anything built on L1/L2 sources is described as a quote or depth display.
- Live Nasdaq order-level data is described as *not accessible to individuals*, with the reasons.
- "Rebuilt from a recording" (Milestone A) and "live, continuously maintained book" (Milestone B) are separate claims. Each is made only once its own gate passes (§P3.3).

## P3.2 Reuse and what changes

**Reused unchanged:** `BookManager`, OrderBookV1/V2, the anomaly counters and the snapshot/digest code. An adapter turns source messages into core events, exactly as the ITCH parser does.

**Additive changes, each with typed tests and no Phase 1 refactor:**
- **Per-instrument scaling in the adapter.** Decimal-string price and size become integer ticks and lots (`Price` u32, `Qty` u64, decided in Phase 1). Values that don't fit are rejected and counted.
- **Absolute-size modify.** Some venues report the *new* remaining size, not a delta. Either the adapter computes deltas from its own id→size map, or one event (`ModifyOrder{id, new_qty, new_price}`) plus a `modify()` operation is added to the concept. Venue rules decide whether priority is kept or lost.
- **Resync.** Add `clear()` to the concept, then load a REST order-level snapshot as adds. Gaps trigger a resync rather than guessed recovery, which is consistent with the Phase 1 anomaly rule.
- **Networking in its own target.** `rialtix_live` holds the WebSocket+TLS client (Boost.Beast or IXWebSocket) and JSON parsing (simdjson). The core targets stay dependency-free.
- **Single-threaded event loop.** One `io_context` runs receive, parse and apply, so no SPSC queue is needed at these message rates.

## P3.3 Phase 3 plan

**Sync procedure per venue** (written up and tested in the spike):

| Step | Bitstamp `live_orders` (public) | Kraken `level3` (token) |
|---|---|---|
| Initial snapshot | Subscribe first and **buffer** events. Then fetch REST `order_book/{pair}/?group=2` (individual orders and ids, one `microtimestamp`). | Subscribe with `snapshot: true`. The snapshot and updates arrive in order on one stream, so there is nothing to align. |
| Apply live updates | Load the snapshot as adds. Drop buffered events with `microtimestamp` ≤ the snapshot's and apply the rest. The snapshot has no `event_id`, so this alignment rule is **an assumption the spike must validate**. | Apply add/modify/delete. Orders entering the subscribed depth arrive as `add`; a price amend arrives as delete + add with the same order id. |
| Detect a gap | Each event's `pre_event_id` must equal the previous `event_id`. A mismatch, or `null` after a server restart, is a gap. So is a disconnect. | No sequence numbers ("no sequencing is required"), so a checksum mismatch or a disconnect is the gap signal. |
| Recover | `clear()`, then re-snapshot as above (public). Replaying via `order_data` + `since_id` is optional and needs signed API-key requests. | Unsubscribe and resubscribe for a fresh snapshot. |
| Verify | **Independent snapshot comparison:** record `detail_order_book_{pair}` (stateless top-100 levels with order ids) and compare it with our book's top 100 at the nearest matching time. | **Provider checksum:** our CRC32 over the top 10 levels per side must equal `checksum` in **every** update. |

**Venue choice in L1:** Bitstamp by default, because no account is needed. Kraken if you can get an account and API token easily, because its checksum gives continuous proof and needs no alignment rule. Only one venue goes through L2–L4.

| # | Task | Owner | Est. | Acceptance |
|---|---|---|---|---|
| L1 | Spike: verify the procedure above against the current docs **and** a 10-minute manual capture. Write `docs/live-data.md`: event → core-event mapping, ids, priority rules, scaling, account needs, terms of use (including whether recordings may be kept or committed), venue choice, go/no-go | You | 2.5 h | Clear go/no-go; alignment rule tested on real data |
| L2 | Recorder (Python tooling): for the chosen venue, record the initial snapshot, ~1 h of raw updates, and the verification stream (Kraken checksums are in-stream; Bitstamp `detail_order_book` throughout), each with receive timestamps; kept locally | AI | 1 h | Recording on disk |
| L3 | **Milestone A, recorded replay (offline, deterministic):** C++ adapter turns the snapshot into adds and the updates into core events, feeding BookManager; verified at every checksum or detail snapshot | You | 3 h | Zero unexplained mismatches across the hour; a deterministic test on a short fixture (committed only if the venue's terms allow, otherwise hand-made) |
| L4 | **Milestone B, live maintained book:** `rialtix_live` connects, subscribes, buffers, syncs, detects gaps, resyncs and reconnects; the current book goes to the Phase 2 UI (snapshot JSON every 250 ms) | You | 6–8 h | 1-hour soak: verification runs continuously (every checksum, or detail snapshots throughout), zero unexplained mismatches, every gap detected and resynced; resync count reported |

A continuous live connection is attempted only after Milestone A passes.

---

## V. Verification gates

**Phase 1**
1. CI green: `gcc-debug` (ASan/UBSan), `clang-release`, clang-format, boundary check, JSON parse.
2. `itch_stats` on the full day:
   - zero framing, length or symbol errors;
   - `S` events in order;
   - the last message is type `S` with event code `C`.
3. `replay --book v1`, full day: zero UnknownOrder, DuplicateOrder and Overfill (or each explained). The report carries all three timing metrics and the cache state.
4. Python reference matches: zero mismatches.
5. Full-day lockstep parity: zero divergences; the differential test is green.
6. Clock decision recorded with its §9.3 data.
7. The depth matrix and real-data k distribution are in the perf log.
8. heaptrack allocations per message, and full-day peak RSS (all books) for v1 and v2, are recorded.
9. Re-running `bench.sh` reproduces the medians within the logged spread.
10. A clean clone builds and tests per the README.

**Phase 2**
1. Public URL works behind the access gate, with attribution shown.
2. Job JSON equals CLI JSON for the same parameters (timing fields excluded).
3. Rate limits and duplicate collapsing are enforced, and the cache key changes with the dataset checksum or engine commit.
4. Restart: completed results survive; an interrupted job shows `failed` and can be resubmitted.
5. The benchmark is unchanged with the new flags off.
6. Instance size follows the measured RSS.

**Phase 3**
1. The spike verdict is written, with the alignment rule tested on real data.
2. Milestone A: the recorded replay matches every checksum or independent snapshot.
3. Milestone B: the 1-hour live soak passes continuous verification.

## Final decisions

**Phase 1 (engine)**
1. C++20; GCC 13 primary, Clang secondary; CMake + Ninja; GoogleTest and Google Benchmark via FetchContent. WSL lives on D:. The repo stays on D: and is built from WSL, with build output and data on WSL's own disk.
2. Chunked POSIX `read()` FileReader for any fd, including stdin. No `mmap`, no gzip in C++.
3. Byte-wise big-endian decoding; `switch` dispatch into a template sink (`EventSink` concept); no virtual calls on the hot path.
4. Exchange-agnostic core events. Only `io/` and `itch/` know about files and Nasdaq, enforced by a CI grep.
5. v1: `std::map` + `std::list` + `std::unordered_map`. v2: `IndexPool` + intrusive FIFO + sorted level vectors (best at back) + a per-book `std::unordered_map`, which still allocates.
6. One `OrderBook` concept, and `--book v1|v2` in one binary.
7. Every anomaly is validated before mutation; Overfill leaves the book unchanged; the same table applies in C++ and Python.
8. Correctness: literal-byte parser tests, typed book tests, a randomized differential test, the Python reference on prefixes, and full-day lockstep parity.
9. Timing: `total_wall_time` / `read_time` / `compute_time`. Throughput and latency come from separate runs. Raw percentiles and timer overhead are reported separately, and the clock is chosen by §9.3.
10. v2's depth trade-off is measured and stated, including where it loses. Full-day peak RSS is recorded for both books.
11. `Price = u32`, `Qty = u64`, a versioned JSON report, documented exit codes.

**Phase 2 (deployment)**

12. The CLI runs as a subprocess behind Python FastAPI, with SQLite, one worker, Caddy and Docker Compose.
13. Cache key = dataset checksums + engine commit and build + report schema + normalised parameters.
14. Per-IP rate limits, duplicate collapsing, a queue cap and a kill switch. An access gate stays until Nasdaq gives written permission.
15. Restart: completed results persist; interrupted jobs fail and are resubmitted; queued jobs wait. No automatic resumption.
16. Progress is JSON Lines on stderr; the exit code is the source of truth.
17. A BBO sample is the last state at or before each 1 s boundary, including messages exactly on it.
18. Keep both the `.gz` and the raw file (≈ 22 GB). A Hetzner instance is sized from the measured peak RSS.
19. The raw data is never served or committed; the UI shows only limited derived results.

**Phase 3 (live data)**

20. Only order-level (L3) sources. Bitstamp is the default venue; Kraken if an account is easy to get.
21. The book is verified by the provider's checksum or an independent snapshot. Milestone A (recorded replay) comes before Milestone B (live), and each is claimed separately.

**Defaults you can still override before Phase 2:** Python FastAPI (or C++ `cpp-httplib`); a free DuckDNS subdomain (or your own domain).

## Remaining uncertainties

| # | Uncertainty | Resolved by / when | If unfavourable |
|---|---|---|---|
| 1 | ~~Exact raw size~~ **Resolved (task 7): 11,245,883,092 bytes**, so the disk budget stays ≈ 22 GB | Task 7 (decompress) | — |
| 2 | Full-day peak RSS for v1 and v2. **v1 measured (task 13): 250.7 MiB** for all books | Tasks 13 and 24 | Bigger instance, v2 only on the server, or the tracked-books contingency |
| 3 | TSC vs the system clock for per-message latency. **Found (task 13): `steady_clock` runs 10% fast in this WSL guest** (kernel tick 11000 µs instead of 10000), so throughput timing switched to `CLOCK_MONOTONIC_RAW`, which agrees with the host | Task 17 | `MonotonicRawClock` is used; numbers are reported either way |
| 4 | Whether v2 beats v1 overall, and for deep operations | Tasks 23–24 | Stated honestly in the README; no extra optimisation rounds |
| 5 | ~~PMU counters and `perf` under WSL2~~ **Resolved (task 1): no PMU.** `perf` works with software events only | Task 1 | `cpu-clock` sampling and cachegrind (now the plan) |
| 6 | Nasdaq permission to display derived results publicly | D0 (no reply is possible) | The gate stays, or the public demo uses synthetic streams |
| 7 | Bitstamp snapshot/stream alignment (the snapshot has no `event_id`) | L1 | Verify with a tolerance window, or switch to Kraken |
| 8 | Kraken account and API-token availability in your country, and the KYC level | L1 | Bitstamp |
| 9 | Venue terms for keeping or committing recordings | L1 | Recordings stay local; tests use hand-made fixtures |
| 10 | Hosting prices (they rose in 2026) | At sign-up | Recheck; the sizing rule still applies |
| 11 | Phase 1 effort (≈ 47 h against ~42 h at 2 h/day) | Weekly review | §11 cut list |

## Setup status (2026-12-15)

1. **Done:** WSL moved to `D:\WSL\Ubuntu-24.04`. Toolchain installed: GCC 13.3, Clang 18.1.3, clang-format 18.1.3, CMake 3.28.3, Ninja 1.11.1, plus ccache, gdb, pigz, heaptrack and valgrind.
2. **Done:** this plan saved as `docs/DESIGN.md`, and the task 2 skeleton written. All four presets build and pass their test in WSL with warnings as errors.
   - On this machine, the git-ignored `CMakeUserPresets.json` adds `wsl-gcc-debug`, `wsl-gcc-release`, `wsl-clang-debug` and `wsl-clang-release`.
   - They build into `~/rialtix-build/<preset>`. The committed presets (`build/<preset>`) are what CI and fresh clones use.
3. **Done:** repo pushed to GitHub (you).
4. **Done:** CI green on the first push.
5. **Done (Phase 1, task 1):** dataset in `~/rialtix-data`: exact size, `pigz -t` passed, sha256 recorded. Spec revision log checked: no layout change to `S R A F E C X D U` after the data date. `perf` works with software events only (no PMU in WSL2), and `fincore` is installed. Everything is recorded in `docs/environment.md`.
6. **Done (task 3):** `core/types.hpp`, `core/events.hpp`, `core/event_sink.hpp`, `book/order_book.hpp` and `tests/core/core_types_test.cpp`. Events are ordered for size (24–40 B, `static_assert`ed). Builds and tests pass in `wsl-gcc-debug` and `wsl-clang-debug` with warnings as errors.
7. **Done (task 4):** `book/order_book_v1.{hpp,cpp}` (`add`, `remove`, `top`, `depth`, `queue_at`, `order_count`, plus `check_invariants`, pulled forward from task 5) in the new `rialtix_book` library. `tests/book/order_book_test.cpp` is a typed suite, so V2 joins by adding one type. Anomaly precedence is documented in the header: add checks DuplicateOrder before ZeroQuantity. 20 tests pass in GCC Debug, Clang Debug and Clang Release.
8. **Done (task 5):** `execute`, `cancel` and `replace` in OrderBookV1, which now satisfies `OrderBook` (`static_assert`ed). Precedence: execute and cancel check UnknownOrder, then ZeroQuantity, then Overfill; replace checks UnknownOrder, then DuplicateOrder, then ZeroQuantity. All 20 §8 scenarios plus the anomaly cases: 33 tests pass in GCC Debug, Clang Debug and Clang Release. Style: headers spell out `std::`, and `.cpp` files may use `using namespace std;`.
9. **Done (task 6):** the typed suite covers all 20 §8 scenarios, the policy table, precedence, and moving a book.
   - `order_book_v1_invariants_test.cpp` corrupts v1 on purpose (through a test-only friend) and proves `check_invariants()` reports each kind of damage.
   - `order_book_random_test.cpp` runs seeded random operations against a naive model; it is typed, so V2 runs it too. 5 seeds × 800 steps by default (1.7 s in Debug); `RIALTIX_RANDOM_STEPS=20000` for a deep run (passed: 100k operations in Release).
   - Fixed a latent bug: `OrderBookV1` was copyable, but a copy's id index would point into the original's queues. Copying is now deleted; moving stays.
   - 43 tests pass in GCC Debug, Clang Debug and Clang Release. The "green in CI" half is confirmed when the user pushes.
10. **Done (task 7):** raw file decompressed: 11,245,883,092 bytes, sha256 recorded in `docs/environment.md`. The first frame is `S`/`O` and the last is `S`/`C`. `docs/itch-notes.md` written: framing, data types, header, all 23 message layouts, semantics, anomaly policy with precedence, parser statuses, and the snapshot format. A script checked every length and decoded offset against the spec's tables: 0 discrepancies.
11. **Done (task 8):** `core/endian.hpp` with `load_be<T, N>`, and 6 tests plus compile-time checks (49 tests in total).
    - **Codegen noted:** a plain byte loop compiles to byte-at-a-time code on GCC 13 (`-O2` and `-O3`). The fold-expression form gives `mov` + `bswap` for 2, 4 and 8 bytes on both compilers.
    - N = 6 (timestamps) is split into 2 + 4 bytes: 9 instructions on GCC, while Clang falls back to 16 byte-wise instructions.
    - Details are in the header comment.
12. **Done (task 9):** `io/FileReader` (any path, a pipe, or `-` for stdin; `read()` only; one buffer of chunk + 65,537 bytes so a straddling frame always fits; the unread tail is moved to the front on refill) and `itch/next_frame` (a zero-copy view or "need more"). 16 new tests (65 in total): frames split across 7-byte reads, zero-length and 65,535-byte frames, truncation inside a payload and inside a length prefix, a 200 KB pipe written in uneven pieces by a thread, stdin left open, and errors. New CMake targets are `rialtix::io` and `rialtix::itch`.
13. **Done (task 10):** `itch/messages.hpp` (spec constants: header offsets, the 9 book layouts, 14 counted-only lengths, a 256-entry length table, and compile-time self-checks) and `itch/parser.hpp` (`ParseStatus` and `parse_message<Sink>`: type and exact length checked first, then a `switch` decodes with `load_be` and calls `sink.on()` once).
    - 18 new tests (83 in total): every book type is written out as literal bytes with a distinct value per field, independent of `messages.hpp`. Also maximum values, all 14 counted-only types, `Empty`, `UnknownType`, `BadLength` (±1 byte, type byte only) and `BadField` (side byte).
    - Mutation check: shifting the shares offset by one byte failed all 3 A/F tests.
14. **Done (task 11):** `itch/feed.hpp` (`run_feed`, `FeedStats`, `FeedOptions`, plus an optional frame observer) and `apps/rialtix_itch_stats` (`--parse-only`, `--max-messages`, exit codes 0/1/2/3). 4 feed tests (87 in total); smoke tests on tiny hand-made files: a good day passes, and a broken one fails each check.
    - **Gate V.2 is met on the full day:** 368,366,634 messages; 0 Empty, UnknownType, BadLength or BadField; no truncated tail; A/F stock field equals its R symbol on 164,696,353 of 164,696,353; S events `O S Q M E C`, last `S`/`C`; timestamps never decrease. Counts are in itch-notes §10.
    - Found: one locate (1335, `CFG-D`) gets a second R with the same symbol, so BookManager must ignore repeats.
    - Found: the raw file can't be fully cached in WSL's 7.6 GiB, so `read_time` varies (24–43 s) and comparisons use `compute_time`.
    - Parse-only throughput, from clean commit `01c3899ba688` (1 warm-up + 5 runs, AC power, Best performance): **92.5 M messages/s of `compute_time`, 10.8 ns per message**. This is the first perf-log entry.
    - The same runs showed that Windows also caches the WSL disk image, so `fincore` alone can't label a run cold or warm (environment.md). This feeds into task 18.
15. **Done (task 12):** `book/book_manager.hpp`: `BookManager<Book>` with 65,536 books indexed by locate, the symbol table and `find()`, and `BookCounters` (results per operation × `BookResult`, plus `no_instrument`, `undefined_instrument`, directories, repeats, symbol changes, crossed, locked). It also tracks live and peak orders.
    - **Anomaly log:** the first 20 of each kind go to stderr (configurable), with type, operation, locate, timestamp, ids, price and qty.
    - **Digest:** 64-bit FNV-1a over every non-empty book's full depth.
    - A repeated R with the same symbol is a no-op. A changed symbol is counted and adopted. The book is never reset.
    - Crossed and locked books are counted after accepted adds and replaces only, because only those can create a cross.
    - 13 typed tests (100 in total).
16. **Done (task 13):** `apps/rialtix_replay` over the new `replay/` library (`options`, `run<Book>()`, text and JSON reports), plus `io/page_cache` (page-cache residency via `mincore`, recorded before every run) and `stats/resources` (peak RSS).
    - **Command line:** `--file <path|->`, `--book v1|v2` (v2 refused until it exists), `--max-messages`, `--checkpoint-every N` (digest after every N frames, taken between `run_feed` calls so it is never timed), `--report <file.json>` (schema 1, written through a temp file and a rename), `--version`, `--help`.
    - **Exit codes:** 0 ok, 1 usage, 2 input or I/O, 3 data integrity (rejected frames or a truncated tail). Book anomalies are reported but never change the exit code.
    - `run_feed` is now resumable: counts and times add up across calls.
    - 27 new tests (127 in total).
    - CI gains a smoke step: `tools/make_test_itch.py` writes a synthetic day; the JSON report must parse with `schema == 1`; stdin must work; a truncated file must exit 3. This is the §V.1 "JSON parse" check.
    - **Gate V.3, correctness half, is met on the full day:** 368,366,634 frames; 0 `UnknownOrder`, `DuplicateOrder`, `ZeroQuantity` and `Overfill`; every order gone by the close. Peak live orders 1,742,866; **peak RSS 250.7 MiB** (v1, all books). The first 10M frames are clean under ASan, UBSan and invariants. Details are in itch-notes §11.
    - **Found:** `steady_clock` runs 10% fast in this WSL guest: the kernel tick is 11000 µs. Those full-day runs measured `compute_time` as 217–230 s by that clock, about 1.7 M messages/s.
    - **Fixed in the same task:** `stats/clock.hpp` adds `MonotonicRawClock` (`CLOCK_MONOTONIC_RAW`), and `run_feed` times with it, so `rialtix_replay` and `rialtix_itch_stats` both use it. Reports name the clock (`"clock": "monotonic_raw"`). 5 clock tests (132 in total).
    - **Checked:** on a 60M-message replay, the report said 29.82 s; from outside, `CLOCK_MONOTONIC_RAW` said 30.71 s and realtime 30.86 s, while `CLOCK_MONOTONIC` said 33.78 s (1.100×). The difference between inside and outside is process start and teardown. Evidence: `results/2026-12-16/clock_check.txt`.
    - The replay perf-log entry, and a re-run of the parse-only entry with the new clock, move into task 18's bench protocol, so they are measured once, the same way, on a clean commit.
17. **Done (task 14):** snapshots and the two slice and comparison tools.
    - **`replay/snapshot_sink.hpp`:** `SnapshotSink<Book>` sits between `run_feed` and `BookManager`. It forwards every event unchanged, then writes one itch-notes §9 line after each order message for a tracked locate, from `Book::depth()`. A frame observer advances the frame index, so it counts every frame. Lines go through a 1 MiB `stdio` buffer; nothing is written for untracked locates.
    - **New options:** `--track SYM,...`, `--snapshots <file>`, `--depth N` (default 5). The JSON report gains `options.track`, `options.snapshots`, `options.depth` and a top-level `snapshots` section (lines, and per symbol its locate or `null` and its line count). Schema stays 1: no consumer existed yet.
    - **`tools/slice_itch.py`:** byte-exact prefixes in whole frames, `--messages N` or `--past-event CODE:N`; stdin and stdout; exit 3 if the input ends first.
    - **`tools/compare_snapshots.py`:** the first differing line, field by field, and how many lines differ; `--check` validates the format (itch-notes §9).
    - **Tests:** 10 new (142 in total); `tests/itch_stream.hpp` is now the shared stream builder. CI's smoke step moved into `tools/smoke_test.sh` and now also slices the synthetic day and compares its snapshots with hand-derived lines.
    - **Real data:** see itch-notes §12.
18. **Next:** task 15, `tools/ref_book.py`, with the same policy table as `OrderBookV1`, run on a slice.
