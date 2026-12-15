# Performance log

Every measurement goes here, including attempts that made things worse. Every number in the README must trace back to an entry in this file. The method is in [DESIGN.md §9](DESIGN.md); raw JSON reports go in `docs/results/<date>/`.

## Entry template

Copy this block for each entry, newest last.

```markdown
### YYYY-MM-DD: <short title>

**Hypothesis:** what should change, and why.

| Field | Value |
|---|---|
| Commit | `abc123def456` (must not end in `-dirty`) |
| Build | preset, compiler and version, flags (from the report's build info) |
| Machine | CPU, RAM visible to WSL, power (AC, Best performance mode) |
| OS | WSL kernel, clocksource |
| Clock | TSC or steady_clock (§9.3); timer overhead median / p99 |
| Input | file, messages replayed, cache state (fincore residency %, cold or warm) |
| Pinning | `taskset` setting, or none |
| Runs | 1 warm-up + N runs, v1 and v2 interleaved |

| Metric | v1 median (min–max) | v2 median (min–max) |
|---|---|---|
| total_wall_time | | |
| read_time | | |
| compute_time | | |
| throughput (messages / compute_time) | | |
| latency p50 / p99 / p99.9 / max (raw; separate run) | | |
| peak RSS | | |
| peak live orders | | |
| allocations per message (heaptrack) | | |

**Outcome:** what happened compared with the hypothesis, and what it means.
**Raw data:** `docs/results/YYYY-MM-DD/`
```

## Entries

### 2026-12-16: Parse-only throughput, full day (baseline)

**Hypothesis:** this is a baseline, not a change. It measures framing plus parsing alone, with no book, so that later replay numbers can be split into parsing cost and book cost. The expectation was about 10 ns per message: one bounds check, one `switch`, and a few `mov` + `bswap` loads per message.

| Field | Value |
|---|---|
| Commit | `01c3899ba688` |
| Build | `wsl-gcc-release`: GCC 13.3.0, `-O3 -DNDEBUG -g`, no sanitizers, no invariants |
| Machine | Intel Core i7-13650HX, 20 vCPUs, 7.6 GiB visible to WSL; AC power, Windows **Best performance** mode |
| OS | WSL2 kernel 6.18.33.2-microsoft-standard-WSL2, clocksource `tsc` |
| Clock | `steady_clock` (the TSC decision is task 17), read twice per 1 MiB refill and never per message |
| Input | Full day `01302019.NASDAQ_ITCH50`: 368,366,634 messages, 11,245,883,092 bytes. WSL page cache 0% resident before the warm-up and 63% before each measured run; it can never be 100%, because the file is larger than WSL's memory |
| Pinning | none |
| Runs | 1 warm-up + 5, `rialtix_itch_stats --parse-only` (a sink that does nothing, so no book work) |

| Metric | Median (min–max) |
|---|---|
| total_wall_time | 6.878 s (6.748–27.977) |
| read_time | 2.891 s (2.764–24.232) |
| compute_time | **3.984 s (3.745–4.050)** |
| throughput (messages / compute_time) | **92.5 M messages/s (91.0–98.4)** |
| compute_time per message | **10.8 ns (10.2–11.0)** |

Per run:

| Run | Page cache before | read_time | compute_time | Throughput |
|---|---|---:|---:|---:|
| warm-up | 0% | 23.006 s | 3.856 s | 95.5 M/s |
| 1 | 63% | 24.232 s | 3.745 s | 98.4 M/s |
| 2 | 63% | 14.391 s | 3.915 s | 94.1 M/s |
| 3 | 63% | 2.816 s | 4.050 s | 91.0 M/s |
| 4 | 63% | 2.764 s | 3.984 s | 92.5 M/s |
| 5 | 63% | 2.891 s | 3.987 s | 92.4 M/s |

**Outcome:**
- **The hypothesis held:** framing plus parsing costs 10.8 ns per message, so the whole day parses in under 4 s of CPU time. The book's share of a replay (task 13) can now be read as replay `compute_time` minus about 4 s.
- **`compute_time` is stable** (−6% to +2% around the median).
- **`read_time` is not stable:** it varied 9× (2.8 to 24.2 s) even though WSL's page cache held the same 63% before every measured run.
  - The likely cause is a second cache that `fincore` can't see: Windows caching the WSL disk image (`ext4.vhdx` on D:) in host memory. Once it held enough of the file, runs 3–5 read at about 4 GB/s instead of 0.5 GB/s.
  - So a `fincore` label alone doesn't describe where the bytes came from. This confirms the rule of comparing `compute_time` only. The cold/warm protocol (task 18) has to account for the host cache.

**Clock caveat (found later on 2026-12-16, task 13):** `steady_clock` in this WSL guest was found running 10% fast: the kernel tick was 11000 µs instead of 10000 (see [environment.md](environment.md), Clock). It is not known whether that adjustment was already in effect during these runs. If it was, every time above is 10% too long, and the true figures are a `compute_time` of 3.62 s, 101.7 M messages/s and 9.8 ns per message. Since then the feed loop times with `CLOCK_MONOTONIC_RAW`, which agrees with the host, and this entry is re-measured with it on the next clean commit.

**Raw data:** [`docs/results/2026-12-16/itch_stats_parse_only.txt`](results/2026-12-16/itch_stats_parse_only.txt)
