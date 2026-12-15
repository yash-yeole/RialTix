# ITCH 5.0 notes

How RialTix reads Nasdaq TotalView-ITCH 5.0 and applies it to the book. The source is Nasdaq's specification, revision of 28 April 2023 (details in [environment.md](environment.md)). The spec itself is never committed; this file restates what the engine relies on, in our own words.

**Verified against the spec on 2026-12-15:** a script read every message table in the spec and checked it against the tables below. All 23 message types have the listed length, every type starts with the same 11-byte header, and every decoded field is at the listed offset and size. Discrepancies found: **0**.

## 1. File framing

The sample file is not a network capture. It is a plain sequence of frames:

```
[length: 2 bytes, big-endian, unsigned][message: `length` bytes] [length][message] ...
```

- `length` counts the message bytes only, not the 2 length bytes.
- The framing comes from Nasdaq's file format, not from the ITCH spec, which describes the MoldUDP64 and SoupBinTCP transports. Those are not used here.
- A frame whose length disagrees with its type's fixed length is skipped using the length prefix and counted as `BadLength`; the next frame is still found correctly.
- A file that ends inside a frame sets `truncated_tail` (exit code 3).

## 2. Data types

| Spec type | Wire format | RialTix type |
|---|---|---|
| Integer | Big-endian, unsigned | `load_be<T, N>` into `uint16/32/64` |
| Timestamp | 6-byte integer: nanoseconds since midnight | `Timestamp` (`uint64_t`) |
| Price (4) | 4-byte integer with 4 implied decimals; maximum 2,000,000,000 (= 200,000.0000) | `Price` (`uint32_t`), kept as the raw integer: never converted to floating point |
| Price (8) | 8-byte integer with 8 implied decimals (MWCB levels only) | not decoded |
| Alpha | ASCII, left-justified, right-padded with spaces | `Symbol` keeps all 8 bytes, padding included |

Shares fields are 4-byte integers and widen into `Qty` (`uint64_t`). Order reference numbers are 8-byte integers (`OrderId`).

## 3. Common header (every message)

| Field | Offset | Size | Notes |
|---|---|---|---|
| Message type | 0 | 1 | ASCII letter |
| Stock locate | 1 | 2 | Index of the instrument for the day, assigned from 1 by the Stock Directory (`R`) message and fixed for the day. **0 means the message is not about one stock** (e.g. `S`). |
| Tracking number | 3 | 2 | Nasdaq internal; ignored |
| Timestamp | 5 | 6 | Nanoseconds since midnight |

## 4. Messages that build the book

| Type | Name | Length | Fields after the header (offset/size) | Core event |
|---|---|---|---|---|
| `S` | System Event | 12 | event code @11/1 | none (tracked by the feed loop, §6) |
| `R` | Stock Directory | 39 | stock @11/8 (the rest, @19 to @38, is not decoded) | `InstrumentDirectory` |
| `A` | Add Order, no MPID | 36 | order ref @11/8, side @19/1, shares @20/4, stock @24/8, price @32/4 | `AddOrder` |
| `F` | Add Order, with MPID | 40 | same as `A`, plus attribution @36/4 (dropped) | `AddOrder` |
| `E` | Order Executed | 31 | order ref @11/8, executed shares @19/4, match number @23/8 | `ExecuteOrder` |
| `C` | Order Executed with Price | 36 | order ref @11/8, executed shares @19/4, match number @23/8, printable @31/1, execution price @32/4 | `ExecuteOrder` |
| `X` | Order Cancel | 23 | order ref @11/8, cancelled shares @19/4 | `CancelOrder` |
| `D` | Order Delete | 19 | order ref @11/8 | `DeleteOrder` |
| `U` | Order Replace | 35 | original ref @11/8, new ref @19/8, shares @27/4, price @31/4 | `ReplaceOrder` |

## 5. Messages that are counted only

They never change the book. The parser checks their length and counts them by type.

| Type | Name | Length | Why the book ignores it |
|---|---|---|---|
| `H` | Stock Trading Action | 25 | Halt or trading state; resting orders stay |
| `Y` | Reg SHO Restriction | 20 | Short-sale rule status |
| `L` | Market Participant Position | 26 | Market-maker status |
| `V` | MWCB Decline Level | 35 | Circuit-breaker levels (Price (8)) |
| `W` | MWCB Status | 12 | Circuit-breaker breach |
| `K` | IPO Quoting Period Update | 28 | IPO timing |
| `J` | LULD Auction Collar | 35 | Auction collars |
| `h` | Operational Halt | 21 | Per-venue operational halt |
| `P` | Trade (non-cross) | 44 | Executions of **non-displayed** orders, which were never added to the book |
| `Q` | Cross Trade | 40 | Bulk print of a cross |
| `B` | Broken Trade | 19 | Cancels a trade report; the book is not rebuilt |
| `I` | NOII | 50 | Auction imbalance information |
| `N` | Retail Interest (RPII) | 20 | Retail price improvement interest |
| `O` | Direct Listing with Capital Raise | 48 | Added in the 2023 revision, so it **cannot appear in the 2019 file** (expected count 0) |

Any other type byte is `UnknownType`: skipped by its length prefix and counted. Expected count on the 2019 file: 0.

## 6. Semantics

**System events (`S`).** Locate is always 0. Event codes arrive in this order: `O` start of messages, `S` start of system hours, `Q` start of market hours (09:30), `M` end of market hours, `E` end of system hours, `C` end of messages. **The last message of the day is always `S` with code `C`.** `itch_stats` checks the order and the final message (task 11).

**Stock Directory (`R`).** Binds a locate to its symbol for the day. `BookManager` records the symbol so that `--track AAPL` can find the locate. An `R` can be repeated for a locate already bound: this happens once in the 2019 file, with the same symbol (§10). A repeat must not reset the book. `itch_stats` checks that the `stock` field of every `A`/`F` equals the symbol of its locate's `R` (DESIGN.md §7).

**Add (`A`, `F`).** A new displayed order joins the back of its price level. Side byte `B` = buy, `S` = sell; **any other byte is `BadField`** and the message is not applied. The `stock` field duplicates the locate and is not used by the book. `F`'s MPID attribution is dropped (no MPID books in Phase 1).

**Executions (`E`, `C`).** Reduce the order by the executed shares. Several executions of one order are cumulative. **A full fill is not followed by a delete**: when the remaining shares reach 0, the order is gone and must be removed. `C`'s execution price is the trade price, which can differ from the order's display price; the book never uses it, because the order's resting price is what defines its level. `C`'s printable flag only matters for volume and time-and-sales, so the book ignores it.

**Cancel (`X`).** Reduces the order by the cancelled shares (a partial cancel). Reaching 0 removes the order, exactly as for executions.

**Delete (`D`).** Removes whatever remains of the order. Deletes may still arrive after the `E` (end of system hours) event.

**Replace (`U`).** Removes the original order and adds a new one under the new reference number.
- The **side is not in the message**: the new order takes the original order's side (and stock).
- `shares` is the new **total** displayed size, not a change.
- The new order joins the **back** of its price level, even when the price is unchanged: it always loses time priority.
- All later messages use the new reference number.

**Order reference numbers** are unique for the day. Each book still keeps its own id index, per locate (DESIGN.md §6, decision 5), so nothing depends on uniqueness across stocks.

## 7. Anomaly policy

The same table applies in OrderBookV1, OrderBookV2 and `tools/ref_book.py`. **Every check runs before anything changes, and a rejected message leaves the book exactly as it was.** On a full-day replay from the start of the file, every count except `UndefinedInstrument` is expected to be 0; any other non-zero count is a bug until explained.

| Case | Result | Book effect |
|---|---|---|
| add: id already live | `DuplicateOrder` | none |
| replace: new id live and different from the old id | `DuplicateOrder` | none |
| qty 0 on add, replace, execute or cancel | `ZeroQuantity` | none |
| execute, cancel, delete or replace: id not live | `UnknownOrder` | none |
| execute or cancel: qty > remaining | `Overfill` | none: the order stays as it was |
| execute or cancel: qty == remaining | `Ok` | order removed; an empty level is erased |
| replace, valid | `Ok` | old order removed; new one at the back of its level, old side |
| order message with locate 0 | counted `NoInstrument` | skipped |
| order message for a locate with no `R` yet | counted `UndefinedInstrument` | applied |
| side byte not `B`/`S` | parser `BadField` | not applied |

**Precedence.** When one message has several problems, the first match below is the one reported:

| Operation | Checks, in order |
|---|---|
| add | `DuplicateOrder`, `ZeroQuantity` |
| delete | `UnknownOrder` |
| execute, cancel | `UnknownOrder`, `ZeroQuantity`, `Overfill` |
| replace | `UnknownOrder` (old id), `DuplicateOrder` (new id), `ZeroQuantity` |

## 8. Parser statuses

| Status | Meaning | Expected on the 2019 file |
|---|---|---|
| `Event` | A book message, decoded and passed to the sink | — |
| `Ignored` | `S`, or a counted-only type, with the correct length (the feed loop reads `S`'s event code itself) | — |
| `Empty` | A frame of length 0 | 0 |
| `UnknownType` | Type byte not in §4 or §5 | 0 |
| `BadLength` | Length differs from the type's fixed length | 0 |
| `BadField` | A field value the book cannot accept (side byte) | 0 |

## 9. Snapshot format (Python reference comparison)

Used by `--snapshots` (C++) and `tools/ref_book.py` (Python); `tools/compare_snapshots.py` reports the first line that differs. Both sides must emit identical text.

```
<index>|<symbol>|<timestamp>|<bids>|<asks>
```

| Field | Content |
|---|---|
| `index` | 0-based position of the message's frame in the file, counting **every** frame (book, counted-only and rejected) |
| `symbol` | The tracked symbol with trailing spaces removed |
| `timestamp` | The message's timestamp in nanoseconds since midnight, decimal |
| `bids`, `asks` | Up to N levels, best first, each `price:qty:orders` (decimal integers, price as the raw Price (4) integer), joined by `,`. An empty side is an empty field. N is `--depth`, default 5. |

- One line is written **after every order message (`A F E C X D U`) for a tracked locate**, including rejected ones, whose line simply repeats the unchanged book.
- No lines are written for other types.
- Lines end with `\n`. There is no header line.
- A locate is tracked while its current `R` symbol is one of the `--track` names. A repeated `R` keeps it tracked; an `R` that changes the symbol to an untracked name stops it. Locate 0 is never tracked.
- `--track` names are 1 to 8 printable ASCII characters without space, `,` or `|`, compared exactly (ITCH symbols are upper case). A name no `R` defines gets no lines; the report gives it `"locate": null` and `rialtix_replay` warns on stderr.
- `--snapshots` must name a file: stdout carries the text report. `--depth` is 1 to 1000.
- Indexes count from the first frame of the file given, so a slice made by `slice_itch.py` (a byte-exact prefix) gives exactly the first lines of the full file's snapshots. Checked on real data in task 14 (§12).
- `tools/slice_itch.py --past-event Q:N` keeps every frame through the 09:30 `S`/`Q` event and N more; `--messages N` keeps the first N.
- `compare_snapshots.py --check` validates a file against these rules: five fields, integers without leading zeros, bids strictly falling and asks strictly rising, qty ≥ orders ≥ 1, at most `--depth` levels, indexes strictly increasing and timestamps never decreasing down the file.

Example (two bids, one ask):

```
2817364|AAPL|34200012345678|1500100:200:2,1500000:100:1|1500200:300:1
```

## 10. Counts and checks from the full day (task 11)

From `rialtix_itch_stats` on the whole raw file (2026-12-15, GCC Release build). Three separate passes gave identical counts.

| Item | Value |
|---|---|
| Frames (messages) | **368,366,634**, using all 11,245,883,092 bytes |
| Book events (`R A F E C X D U`) | 363,126,929 (98.6%) |
| `S` and counted-only messages (`Ignored`) | 5,239,705 |
| `BadLength`, `UnknownType`, `Empty`, `BadField` | **0** each |
| Truncated tail | **none**: the file ends exactly on a frame boundary |
| `A`/`F` stock field equals its locate's `R` symbol | **164,696,353 of 164,696,353 (100%)**; no `A`/`F` arrives before its `R` |
| `S` event order | **`O S Q M E C`**, exactly six `S` messages; the last message is **`S`/`C`** |
| Timestamps never decrease | **Yes**, 0 decreases. First 03:03:59.687760787, last 20:05:00.000033998 |
| `R` messages | 8,714 for locates 1 to 8,713. **One locate gets a second `R`**: 1335 (`CFG-D`) at frame 1,781,338, with the same symbol |

**Consequence of the repeated `R`:** `BookManager` must treat a repeated `R` for a locate as a no-op. It must never reset or replace that locate's book; if the symbol were different, count it as an anomaly.

**Count per type**, most frequent first:

| Type | Name | Count | Share |
|---|---|---:|---:|
| `A` | Add Order | 162,970,455 | 44.24% |
| `D` | Order Delete | 158,273,361 | 42.97% |
| `U` | Order Replace | 27,222,746 | 7.39% |
| `E` | Order Executed | 8,096,995 | 2.20% |
| `X` | Order Cancel | 4,669,874 | 1.27% |
| `I` | NOII | 3,684,511 | 1.00% |
| `F` | Add Order with MPID | 1,725,898 | 0.47% |
| `P` | Trade (non-cross) | 1,326,184 | 0.36% |
| `L` | Market Participant Position | 193,769 | 0.05% |
| `C` | Order Executed with Price | 158,886 | 0.04% |
| `Q` | Cross Trade | 17,430 | < 0.01% |
| `Y` | Reg SHO Restriction | 8,821 | < 0.01% |
| `H` | Stock Trading Action | 8,805 | < 0.01% |
| `R` | Stock Directory | 8,714 | < 0.01% |
| `B` | Broken Trade | 116 | < 0.01% |
| `J` | LULD Auction Collar | 62 | < 0.01% |
| `S` | System Event | 6 | < 0.01% |
| `V` | MWCB Decline Level | 1 | < 0.01% |
| `W K h N O` | | 0 | |

What this means for the book:
- Adds and deletes are 87% of all messages, so `add` and `remove` dominate the book's cost.
- Executions (`E` + `C`) are only 2.2%.
- Replaces are 7.4%, so their remove-then-add path matters.

## 11. Full-day replay through the books (task 13)

From `rialtix_replay --book v1` on the whole raw file (2026-12-16, GCC Release build). Two passes, one with digest checkpoints every 10M frames, gave identical counts. The report is in [`results/2026-12-16/replay_v1_full_day.json`](results/2026-12-16/replay_v1_full_day.json).

| Item | Value |
|---|---|
| Frames replayed | **368,366,634**; no rejected frames, no truncated tail; exit code 0 |
| Accepted operations | add 164,696,353 (= `A` + `F`), execute 8,255,881 (= `E` + `C`), cancel 4,669,874 (= `X`), delete 158,273,361 (= `D`), replace 27,222,746 (= `U`). Every book message was accepted. |
| `UnknownOrder`, `DuplicateOrder`, `ZeroQuantity`, `Overfill` | **0** for every operation |
| `NoInstrument`, `UndefinedInstrument` | 0, 0 |
| Instruments | 8,713 locates; 1 repeated `R` (locate 1335, §10), 0 symbol changes |
| Live orders at the end | **0.** Every order is deleted or fully executed by the close, so every book ends empty and the final digest is the FNV-1a offset basis, `0xcbf29ce484222325`. |
| Peak live orders | **1,742,866** |
| Peak RSS, all books, v1 | **250.7 MiB** (262,881,280 bytes, `getrusage`) |
| Crossed / locked after an accepted add or replace | 329 / 48 |
| Checkpoints | 36 digests, one every 10M frames. The 10M digest, `0x58494d2df6ba0963`, equals the final digest of a separate Debug + ASan + invariants run of the first 10M frames. |

**The first 10M frames under ASan, UBSan and the per-operation invariant checks** (GCC Debug): exit 0, no sanitizer or invariant report, 0 `UnknownOrder`, `DuplicateOrder`, `ZeroQuantity` and `Overfill`. Output: [`results/2026-12-16/replay_v1_debug_asan_10m.txt`](results/2026-12-16/replay_v1_debug_asan_10m.txt).

**Crossed and locked books** are counted, not treated as errors (§7). Only the first 20 of each kind are logged. Those 40 come from four stocks:
- one before the open (07:27 to 07:29);
- three between 09:46 and 10:28, one of them with many crossing and locking adds within a few milliseconds at 10:27:49.

That pattern fits halts and reopening auctions, where the book is not matched continuously. It has not yet been checked per stock against the `H` (trading action) messages; the reference comparison (task 16) can confirm it.

## 12. Slice and snapshots on real data (task 14)

Output: [`results/2026-12-16/slice_snapshot_check.txt`](results/2026-12-16/slice_snapshot_check.txt). The snapshot files themselves contain prices and are not kept in the repo.

| Item | Value |
|---|---|
| System events | `O` frame 0 (03:03:59), `S` frame 219,799 (04:00), `Q` frame 10,532,163 (09:30), `M` frame 365,323,584 (16:00), `E` frame 368,335,086 (20:00), `C` frame 368,366,633 (20:05) |
| Slice `--past-event Q:10000000` | 20,532,164 frames, 654,217,775 bytes, through 09:36:33; byte-identical to the start of the raw file (`cmp`); 3.9 s and 52 MiB in Python |
| Snapshots, 4 symbols, depth 5 | 471,143 lines (81 MB): AAPL 129,182, MSFT 60,651, QQQ 215,496, AMZN 65,814 |
| Slice vs the same prefix of the full file | identical snapshot files, digests (`0xb8c1fd9cfc4e2e99`) and book counters; both pass `compare_snapshots.py` format checks |

This is the slice `ref_book.py` (task 15) and the reference comparison (task 16) start from: it covers the whole pre-market and the first six minutes of continuous trading.
