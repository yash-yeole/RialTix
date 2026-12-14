ITCH Feed Handler and Order Book in C++ — Project Description

Dec 14, 2026 · @Sakshi
Overview
A C++20 program that replays a full trading day of real Nasdaq market data (TotalView-ITCH 5.0) and rebuilds the live order book for every stock, then makes it measurably faster. Built from scratch in 2–3 weeks as a resume project for quant-firm and C++ roles.
What it does, in one line: reads Nasdaq's raw binary message stream (orders added, cancelled, executed, replaced) and keeps an exact, up-to-date picture of who wants to buy and sell each stock at each price.
Why this project:
• Every trading firm runs this kind of software (a feed handler plus an order book) at the core of its systems, so interviewers recognise it immediately.
• It shows real C++ depth: binary parsing, memory layout, cache-friendly data structures and allocation-free hot paths.
• It produces hard numbers (messages per second, nanoseconds per message) and a before/after optimisation story, which is what quant-firm interviews probe.
• All data and tools are free and public, so the repo is fully reproducible and publishable.
Interview story: "In my internship I built a bar-level spread trading strategy in Python. Here I went one level deeper: order-level market data in C++, rebuilding the order book myself and making it fast."
Goals, non-goals and constraints
Goals (must have)
1.  A correct limit order book supporting add, execute, cancel, delete and replace, with best bid/ask and depth queries.
2.  An ITCH 5.0 parser that decodes the binary file and drives the book.
3.  A full-day replay across all symbols without errors.
4.  Correctness verified against a simple Python reference implementation.
5.  One measured optimisation round (object pool + array-based price levels) with before/after numbers.
6.  A clean public GitHub repo with tests, a README, results and one benchmark graph.
Non-goals (out of scope for this phase)
• Live network feeds, UDP multicast, or any real exchange connection
• Multiple optimisation rounds or a custom hash map
• Trading strategies, GUI or dashboards
• Support for exchanges other than Nasdaq (the design must allow it later, but it is not built now)
Constraints
• Free only: every data source, library and tool must be free and open.
• Time: 2–3 weeks at roughly 2 hours a day.
• Realistic for a final-year student: every line of core code must be written and understood by me, and every design decision explainable in an interview.
• Environment: Windows laptop with WSL2 (Ubuntu), VS Code, GitHub.
• From scratch: no code or data from previous internship projects; company data and internal paths never enter this repo.
Background concepts
Order book. For each stock, the exchange keeps two lists of waiting orders: buyers (bids), highest price first, and sellers (asks), lowest price first. The top of each list is the best bid and best ask; the gap between them is the spread.
Price-time priority. At the same price, the order that arrived first trades first. Each price level is therefore a FIFO queue.
Price level. All resting orders at one price on one side. The book's depth view shows the total shares at each of the top N levels.
Market data feed. The exchange does not broadcast the whole book. It sends a stream of small change messages (new order, cancel, execution, replace). Like hearing chess moves without seeing the board, a firm must replay every message in order to know the current book.
Feed handler. The software that reads and decodes the exchange's message format. Here it translates Nasdaq ITCH bytes into simple events the book understands.
Matching engine. The exchange-side logic that decides which orders trade with which. In replay mode Nasdaq has already done the matching and tells us the results; a matching engine of our own is an optional later extension.
Latency and throughput. Latency is how long one message takes to process (nanoseconds). Throughput is how many messages are processed per second. Trading firms care about both, especially the slow tail (p99, p99.9).
Data source
The project uses Nasdaq's free public sample files of TotalView-ITCH 5.0: a complete trading day of every order event on Nasdaq, in binary form.
Item
Detail
Sample files
emi.nasdaq.com/ITCH/Nasdaq ITCH — free, no account needed
Example file
01302019.NASDAQ_ITCH50.gz (30 Jan 2019), about 4.7 GB compressed
Format spec
Nasdaq TotalView-ITCH 5.0 specification (PDF)
Disk space
Keep 15–20 GB free; decompress once to a raw .itch file
Not used
Nasdaq's paid Historical TotalView-ITCH subscription
Working with the size: during development, use a slice of the first few million messages (a Python script cuts it). Run the full day only for final replays and benchmarks. The data folder is git-ignored and never committed.
Why Nasdaq only: it is one of the few exchanges with free, full-day, order-level sample data and a public spec. Other exchanges (for example NSE's tick-by-tick feed) are paid or members-only. The design keeps the Nasdaq-specific part isolated so another exchange can be added later by writing one new parser.
Architecture
Data flows one way, from the raw file to the books, one message at a time. The parser is the only Nasdaq-specific component; adding another exchange later means writing one new parser.
[widget]
The Python reference book replays the same slice independently; matching snapshots are the correctness gate before any optimisation.
ITCH 5.0 essentials
Only 8 of roughly 20 message types change the visible order book; the parser decodes those and counts the rest.
File framing. The file is a continuous run of [2-byte length][message bytes] records.
Common header (first 11 bytes of every message)
Field
Size (bytes)
Notes
Message type
1
An ASCII letter, e.g. A, E, D
Stock locate
2
Small integer ID per stock for the day (use it as an array index)
Tracking number
2
Nasdaq-internal; ignored
Timestamp
6
Nanoseconds since midnight
Messages that matter for the book
Type
Name
Effect on the book
R
Stock Directory
Maps locate ID to symbol (e.g. 13 → AAPL)
A
Add Order
New resting order: order ref, side, shares, price
F
Add Order with MPID
Same as A, plus the member firm's ID
E
Order Executed
Reduce the order's shares by the executed amount
C
Order Executed with Price
Same as E, at a different printed price
X
Order Cancel
Reduce shares by the cancelled amount
D
Order Delete
Remove the order entirely
U
Order Replace
Remove the old order, add a new one with a new ref; it loses queue priority
All other types (system events S, hidden-order trades P, cross trades Q, trading actions H, etc.) are counted and logged but do not change the visible book. Exact byte offsets for every field come from the spec PDF.
Gotchas
• Big-endian integers. Every multi-byte number must be byte-swapped on x86.
• Integer prices. Prices are 4-byte integers with 4 implied decimals (1902500 = $190.25). Never convert to floating point anywhere in the system.
• 6-byte timestamp. Assembled by hand into a 64-bit integer.
• Messages refer to orders by reference number only. After an A, later messages carry only the order ref, not side or price, so the book needs a fast order-ref → order lookup. This lookup is one of the hottest paths in the system.
Order book design
The book is built twice: a simple, obviously correct version first, then one optimised version measured against it. Both expose the same interface, so tests and the replay app work with either.
Interface (both versions)
enum class Side : uint8_t { Buy, Sell };
using Price = uint32_t;   // integer ticks, 4 implied decimals
using Qty   = uint32_t;
using OrderId = uint64_t;

class OrderBook {
public:
  void add(OrderId id, Side side, Price price, Qty qty);
  void execute(OrderId id, Qty qty);   // E, C
  void cancel(OrderId id, Qty qty);    // X
  void remove(OrderId id);             // D
  void replace(OrderId old_id, OrderId new_id, Price price, Qty qty); // U
  BestBidAsk best() const;
  std::vector<Level> depth(Side side, int n) const;
};
v1 — baseline (Week 1)
Part
Structure
Why
Bids
std::map<Price, std::list<Order>, std::greater<>>
Sorted highest first; FIFO list per price
Asks
std::map<Price, std::list<Order>>
Sorted lowest first
Order lookup
std::unordered_map<OrderId, Location>
Find an order by ref in O(1) average
Per-stock books
std::vector<OrderBook> indexed by stock locate
Direct array access, no hashing
Simple and easy to verify, but slow: one heap allocation per order and per list node, pointer-chasing through tree nodes, and frequent cache misses.
v2 — optimised (Week 3)
1.  Object pool: preallocate all Order objects in one contiguous block and recycle freed slots. No new/delete on the hot path.
2.  Intrusive linked list: each order stores its own prev/next indices, so removal from a price level is O(1) with no separate list nodes.
3.  Array-based price levels: levels live in a flat array indexed by price tick (relative to a base price), instead of a tree. Best bid/ask indices are tracked directly, so top-of-book queries are O(1).
4.  Compact Order struct: fewer bytes per order so more fit in each 64-byte cache line.
Edge cases to handle explicitly: executing or cancelling an order down to zero (remove it); a price level becoming empty (update best bid/ask); replace moving an order to the back of the queue; messages for unknown order refs (count and skip, never crash); prices outside the array range in v2 (fallback path).
Correctness and testing
Correctness is checked before any speed work: an optimisation only counts if the output is unchanged.
1.  Unit tests (GoogleTest). Small hand-written scenarios: add three orders at one price and check FIFO order; partial execution; cancel to zero; replace losing priority; emptying the best level and checking the new best price; unknown order refs.
2.  Parser tests. Hand-built byte arrays for each of the 8 message types, checking every decoded field, including big-endian numbers and the 6-byte timestamp.
3.  Invariant checks (debug builds only). Best bid < best ask; no zero or negative quantities resting; order-lookup size equals the number of orders sitting in levels.
4.  Python reference check. A deliberately simple Python order book replays the same data slice for 2–3 symbols. Both programs print best bid/ask snapshots at fixed intervals, and a script diffs them. Any mismatch is a bug.
5.  v1 vs v2 parity. The full-day replay must produce identical snapshots from both versions.
Performance measurement
Every performance claim in the README comes from a repeatable benchmark run on the same file, build flags and machine.
Metric
How it is measured
Total replay time
Wall-clock time for the full day, parse + book updates
Throughput
Messages per second, parse-only and parse + book separately
Per-message latency
Timed in batches (to keep timer overhead out); report median, p99, p99.9 in ns
Memory
Peak resident memory for the full-day replay
Rules for honest numbers
• Release build (-O2 or -O3), same compiler and flags for v1 and v2; flags recorded in the README.
• Run each benchmark at least 5 times and report the median.
• State the machine and that it ran under WSL2, which adds some timing noise.
• Record every measurement, including attempts that did not help, in docs/perf-log.md.
Tools: std::chrono::steady_clock for timing, Google Benchmark for micro-benchmarks (e.g. 1M adds), perf + flame graphs to find hotspots, and a Python matplotlib script for the before/after graph.
Tech stack, environment and repo layout
Area
Choice
OS
Windows + WSL2 running Ubuntu 24.04
Editor
VS Code with the WSL, C/C++ and CMake Tools extensions
Language
C++20 (C++23 where useful, e.g. std::byteswap)
Compilers
GCC 13 (primary), Clang (secondary check)
Build
CMake + Ninja, ccache for faster rebuilds
Dependencies
GoogleTest and Google Benchmark via CMake FetchContent
Debugging
gdb through the VS Code debugger; AddressSanitizer + UBSan in debug builds
Profiling
perf, flame graphs
Scripting
Python 3 in a venv: data slicing, reference book, plots (pandas, matplotlib)
Formatting
clang-format
Version control and CI
GitHub + GitHub Actions (build + tests on every push)
WSL2 is used because quant firms work on Linux and because perf and the sanitizers work best there. The trade-off is slightly noisier timing than bare-metal Linux.
Repo layout
itch-orderbook/
├── CMakeLists.txt
├── include/ob/
│   ├── common/      # Price, Qty, Side, endian helpers
│   ├── itch/        # message structs, parser
│   └── book/        # OrderBook v1 + v2, BookManager, pool
├── src/             # implementations + replay app (main)
├── tests/           # GoogleTest unit and parity tests
├── bench/           # Google Benchmark micro-benchmarks
├── tools/           # Python: slice file, reference book, compare, plots
├── docs/            # perf-log.md, diagrams
├── data/            # ITCH files (git-ignored)
└── .github/workflows/ci.yml
Three-week timeline
The plan assumes about 2 hours a day; each week ends with a working, committed milestone.
Week 1 — a correct order book
1.  Days 1–2: install WSL2, toolchain and VS Code extensions; create the GitHub repo, CMake skeleton, GoogleTest and CI.
2.  Days 3–5: order book v1 (add, execute, cancel, delete, replace, best, depth).
3.  Days 6–7: unit tests for every edge case listed in the design.
Done when: all unit tests pass locally and on GitHub Actions.
Week 2 — real Nasdaq data
1.  Days 1–3: ITCH parser (framing, header, byte-swapping, the 8 book messages); parser tests.
2.  Days 4–5: BookManager wiring parser → books; replay a 10M-message slice, then the full day; message-type counts.
3.  Days 6–7: Python reference book and snapshot diff for 2–3 symbols.
Done when: full-day replay finishes without errors and matches the Python reference on the slice.
Week 3 — speed and presentation
1.  Days 1–2: baseline benchmarks for v1; first perf profile.
2.  Days 3–5: v2 (object pool, intrusive lists, array price levels); parity check against v1; re-measure.
3.  Days 6–7: README with architecture, results table, before/after graph and lessons learned; final resume bullet.
Done when: the repo can be cloned, built and run from the README, and the numbers in it are reproducible.
Optional extensions (after the core is done)
Only start these once the three-week core is complete and published.
Extension
What it adds
Rough effort
Matching engine
Accept your own limit and market orders; price-time-priority matching on top of the existing book; randomised tests against a simple engine
2–3 days
Mean-reversion strategy on the book
Port a z-score mean-reversion strategy to C++, driven by the rebuilt book's mid-price, with signal and trade logs
3–4 days
Further optimisation
Open-addressing hash map for order lookup, struct packing, prefetching
3–5 days
Lock-free queue
Split parsing and book updates across two threads with an SPSC ring buffer
3–4 days
Distributed exchange simulator
Order gateways over TCP, market data over UDP multicast with sequence numbers and gap recovery, primary–backup replication
2–3 weeks
Working with AI
AI is used as a tutor and reviewer for the core code, and as a generator only for boilerplate, so that every important line is mine and defensible in an interview.
Part
How AI is used
Order book (v1 and v2)
I write it. AI explains concepts, gives skeletons or hints, and reviews my code.
ITCH parser
I write it. AI helps read the spec and debug.
Tests
I design the scenarios; AI can help write repetitive cases.
CMake, CI config, .gitignore, clang-format
AI may write these directly.
Python scripts (slicing, plots)
AI may write these; I review them. The reference order book I write myself.
README
I write it; AI edits for clarity.
Habits that make the work credible: commit small and often so the history shows real progress over weeks; keep docs/perf-log.md as a running diary of measurements, including failed attempts; and be able to explain every design choice without notes.
Deliverables and success criteria
[ ] Public GitHub repo that builds from a clean clone with the commands in the README
[ ] Order book v1 and v2 with passing unit tests
[ ] ITCH 5.0 parser with per-message-type tests
[ ] Full-day replay across all symbols, with message-type counts and final book stats
[ ] Python reference check matching on a data slice; v1 and v2 producing identical output
[ ] Benchmark results (throughput, median/p99/p99.9 latency, memory) for v1 and v2
[ ] docs/perf-log.md recording every measurement and what changed
[ ] README with architecture diagram, results table, one before/after graph and lessons learned
[ ] CI on GitHub Actions running build and tests on every push
Resume bullet (fill in measured numbers only)
Built a C++20 Nasdaq ITCH 5.0 feed handler and limit order book that replays a full trading day (~X M messages) in Y s; reduced per-message latency Z× using object pooling and array-based price levels; verified correctness against a Python reference implementation.
Interview preparation
By the end of the project I should be able to answer these without notes:
1.  Why are prices stored as integers and never as double?
2.  Walk through what happens to the book for each ITCH message type, especially Order Replace.
3.  Why is an array of price levels faster than std::map here? What is a cache line, and where were the cache misses?
4.  Why does the object pool help? What does new actually cost?
5.  How do you know your book is correct?
6.  Why is p99 latency higher than the median? What causes the slow tail?
7.  What is big-endian, and how did you convert it?
8.  How would you add a second exchange's feed?
9.  How would you make this handle a live network feed instead of a file?
10.  What would you optimise next, and how would you measure whether it helped?
Risks and cautions
Risk
Mitigation
Full-day file is large (~4.7 GB compressed)
Develop on a slice; keep 15–20 GB free; never commit data
WSL2 adds timing noise
Report medians of 5+ runs; state the environment in the README
Scope creep
Extensions only after the core is published
Parser bugs from misread offsets
Test every message type against hand-built bytes taken from the spec
Overclaiming on the resume
Use only measured, reproducible numbers
Mixing in previous company code or data
Build from scratch; no internal paths, files or data in the repo
References
• Nasdaq TotalView-ITCH 5.0 specification (PDF)
• Nasdaq ITCH sample files
• GoogleTest
• Google Benchmark