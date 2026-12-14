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

None yet.
