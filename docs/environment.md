# Environment

The machine, toolchain, data and spec that every RialTix result was produced on. Perf-log entries refer to this file; update it whenever one of these changes, and date the change.

Last checked: 2026-12-16 (clock rate). Rows marked _pending_ are filled in once the command in that row has run.

## Host

| Item | Value |
|---|---|
| CPU | 13th Gen Intel Core i7-13650HX: hybrid, 6 P-cores with Hyper-Threading + 8 E-cores = 20 threads |
| CPU as WSL sees it | 20 vCPUs, presented by Hyper-V as 10 cores × 2 threads (a virtual topology: it does not say which vCPU is a P-core or an E-core) |
| Caches as WSL reports them | L1d 480 KiB (10 instances), L2 12.5 MiB (10 instances), L3 24 MiB (1 instance) |
| Windows | 10.0.26300.9974 (Windows 11 Home) |
| Power | Set per benchmark run (AC, Best performance mode) and recorded in each perf-log entry |

## WSL

| Item | Value |
|---|---|
| WSL | 2.7.11.0 (WSLg 1.0.73.2) |
| Kernel | 6.18.33.2-microsoft-standard-WSL2, x86_64 |
| Distro | Ubuntu 24.04.4 LTS, stored at `D:\WSL\Ubuntu-24.04` |
| Memory | `MemTotal` 7,979,680 kB (≈ 7.6 GiB); swap 2 GiB |
| Repo | `D:\PROJECTS\RialTix`, built from WSL as `/mnt/d/PROJECTS/RialTix` |
| Build output | `~/rialtix-build/<preset>` (WSL disk), via the git-ignored `wsl-*` presets in `CMakeUserPresets.json` |
| Data | `~/rialtix-data/` (WSL disk; never read through `/mnt/d`) |

## Clock

| Item | Value |
|---|---|
| Current clocksource | `tsc` |
| Available clocksources | `tsc hyperv_clocksource_tsc_page hyperv_clocksource_msr acpi_pm` |
| TSC frequency | 2803.199 MHz (kernel boot log: `tsc: Detected 2803.199 MHz processor`) |
| TSC flags | `constant_tsc`, `nonstop_tsc`, `tsc_reliable`, `tsc_known_freq`, `rdtscp`: each on 20/20 vCPUs |
| Clock rate (2026-12-16) | **`CLOCK_MONOTONIC`, and therefore `steady_clock`, runs 10% fast in this guest.** The kernel's `adjtimex` tick is 11000 µs instead of 10000 (frequency offset 0 ppm), which speeds the clock up by exactly 1.100×. Over one interval timed by the host: `CLOCK_MONOTONIC` 32.951 s, `CLOCK_MONOTONIC_RAW` 29.955 s, `CLOCK_REALTIME` 30.029 s, and the host's stopwatch 30.4 s including WSL start-up. `CLOCK_REALTIME` stays right only because the host's time sync keeps stepping it back; `CLOCK_MONOTONIC_RAW` (TSC × calibrated frequency, no adjustment) agrees with the host. The full-day replays (task 13), timed from outside, show the same: monotonic 243.0 s vs realtime 222.4 s, and 262.2 s vs 238.7 s. The only time-sync service running is `systemd-timesyncd`; what set the tick is not known yet. **Every absolute time measured with `steady_clock` here is 10% too long.** Ratios between runs on the same clock are not affected. |
| Clock used for timing | **`CLOCK_MONOTONIC_RAW`** (`stats::MonotonicRawClock`) for every throughput time since 2026-12-16 (task 13). Checked on a 60M-message replay: the report measured 29.82 s and, from outside, `CLOCK_MONOTONIC_RAW` measured 30.71 s and realtime 30.86 s, while `CLOCK_MONOTONIC` measured 33.78 s. Whether per-message latency uses TSC is decided by the §9.3 experiment (task 17). Evidence: [`results/2026-12-16/clock_check.txt`](results/2026-12-16/clock_check.txt) |

Because the clocksource is `tsc`, `steady_clock` (vDSO `CLOCK_MONOTONIC`) and raw `rdtsc` read the same counter, but `CLOCK_MONOTONIC` scales it by the kernel's tick and frequency adjustment, so here they disagree by 10%; see [DESIGN.md §9.3](DESIGN.md).

## Toolchain

| Tool | Version |
|---|---|
| GCC | `gcc-13` / `g++-13` 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.2) |
| Clang | `clang-18` / `clang++-18` 18.1.3 (1ubuntu1) |
| clang-format | `clang-format-18` 18.1.3 |
| CMake | 3.28.3 |
| Ninja | 1.11.1 |
| ccache | 4.9.1 |
| gdb | 15.1 |
| pigz | 2.8 |
| heaptrack | 1.5.0 |
| valgrind | 3.22.0 |
| Python | 3.12.3 |
| git (WSL) | 2.43.0 |
| taskset | util-linux 2.39.3 |

The compilers are installed under their versioned names only; plain `g++` and `clang` are not on `PATH`. The presets name `g++-13` and `clang++-18` explicitly.

## Profiling and measurement tools

| Item | Value |
|---|---|
| `perf` | `linux-tools-generic` installed (6.8.0-155-generic). Ubuntu's `/usr/bin/perf` wrapper looks for a build matching `uname -r` and finds none for the WSL kernel, so the binary is run directly as `/usr/lib/linux-tools/6.8.0-155-generic/perf` (perf 6.8.12). Sampling with `perf record -e cpu-clock -g` works. |
| Hardware PMU | Not exposed to this VM. `/sys/bus/event_source/devices` lists `breakpoint kprobe msr power software tracepoint uprobe` and no `cpu` device. `perf stat` confirms it: `cpu-clock` and `task-clock` count, while `cycles`, `instructions`, `cache-misses` and `branch-misses` are `<not supported>`. |
| `perf_event_paranoid` | 2 (a user may profile their own processes in user space) |
| `fincore` (page-cache residency, §9.1) | Installed (`util-linux-extra`, util-linux 2.39.3) |
| Page cache | **WSL drops it on its own.** The kernel log shows `mini_init (191): drop_caches: 1` five times in the first 3.5 h after boot, and the VM was not restarted. Right after `pigz -t` and `sha256sum` had read the whole `.gz`, `fincore` showed 0 B resident. No `.wslconfig` exists, so this is WSL's default memory reclaim. Consequence: a run is "warm" only if `fincore` says so just before it starts; never assume it from an earlier run. Whether to change the setting is decided with the benchmark protocol (task 18). |
| Full-day reads (task 11) | **The 11.25 GB raw file never fits in the page cache:** WSL has 7.6 GiB, and at most 6.9 GB of the file was resident before a run. Every full-day run is therefore partly cold. In four runs on 2026-12-15, `read_time` was 24 to 43 s (263 to 473 MB/s) while `compute_time` stayed between 3.9 and 5.4 s. Full-day comparisons use `compute_time` (DESIGN.md §9.1); `read_time` is reported, never compared. |
| Host-side cache (2026-12-16) | **There is a second cache that `fincore` can't see.** With WSL's page cache at the same 63% before each run, `read_time` fell from 24 s to 2.8 s (0.5 to 4 GB/s) over five consecutive runs. The likely cause is Windows caching the WSL disk image (`ext4.vhdx`) in host memory. A cold run therefore needs both caches emptied, which `drop_caches` inside WSL can't do on its own; task 18 decides how. See [perf-log.md](perf-log.md), 2026-12-16. |

Without PMU counters, profiling uses the fallbacks from [DESIGN.md §7](DESIGN.md): `perf record -e cpu-clock --call-graph dwarf`, and cachegrind on a prefix.

## Dataset

Market data is never committed (DESIGN.md §P2.5).

| Item | Value |
|---|---|
| File | `~/rialtix-data/01302019.NASDAQ_ITCH50.gz` |
| Source | emi.nasdaq.com, Nasdaq's public ITCH 5.0 sample directory |
| Trading day | 30 January 2019 |
| Size | 4,764,426,091 bytes ✔ matches the server |
| File time (server `Last-Modified`) | 2019-01-31 05:18:15 UTC |
| `pigz -t` (gzip CRC32 and length over the whole stream) | ✔ PASS on 2026-12-15 (real 63.2 s, user 53.4 s, sys 15.3 s) |
| sha256 of the `.gz` | `8c97b5b13bc451c012c2466fb7e258da134dab29aa47b67fe7b0088c78e870be` |
| Raw file | `~/rialtix-data/01302019.NASDAQ_ITCH50`, made by `pigz -dc` in 76 s on 2026-12-15 |
| Raw size | 11,245,883,092 bytes (≈ 11.25 GB); equals the gzip trailer's size mod 2³² (2,655,948,500) |
| sha256 of the raw file | `1d0972ffc25b35902ccc3f9069aae517da56903d5795f872902b8697315f30c3` (35 s) |
| First frame | `00 0c` + `S`, locate 0, code `O` (start of messages) at 03:03:59.69 |
| Last frame | `00 0c` + `S`, locate 0, code `C` (end of messages) at 20:05:00.000034 |

## Specification

| Item | Value |
|---|---|
| Document | Nasdaq TotalView-ITCH 5.0, `NQTVITCHspecification.pdf`, kept in `~/rialtix-data` (never committed) |
| Size | 1,200,722 bytes, the same as nasdaqtrader.com's copy on 2026-12-15 (server `Last-Modified` 2026-09-21) |
| Latest revision-log entry | April 28, 2023 |
| Relevance to the 2019 data | Revision-log entries after 30 Jan 2019 add or change messages the engine only counts (`I`, new `O`), renumber headings, or change values of an `R` field the engine does not decode. None changes the length or offsets of `S R A F E C X D U`. The current layouts therefore apply to the 2019 file, and `O` (added 2023) cannot appear in it. |
