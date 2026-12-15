# RialTix

A C++20 feed handler and limit order book for Nasdaq TotalView-ITCH 5.0. It replays a full trading day of Nasdaq's public sample data, rebuilds the order book for every stock with price-time priority, checks the result against an independent Python reference, and measures throughput and per-message latency before and after one optimisation round.

> **Status:** early development (Phase 1). Results, architecture notes and the full README arrive with `v1.0`.

## Build

Needs Linux or WSL2 (Ubuntu 24.04), GCC 13, Clang 18, CMake ≥ 3.25 and Ninja.

```bash
cmake --preset gcc-debug
cmake --build --preset gcc-debug
ctest --preset gcc-debug
```

| Preset | Use |
|---|---|
| `gcc-debug`, `clang-debug` | Development and tests: ASan, UBSan, libstdc++ assertions, book invariant checks |
| `gcc-release` | `-O3 -g`; the build every benchmark uses |
| `clang-release` | `-O3 -g`; second-compiler check in CI |

## Data

Market data is never committed. The replay uses Nasdaq's public ITCH 5.0 sample file for 30 January 2019, downloaded into `data/` (git-ignored) and checked by its exact size and gzip's built-in CRC32.

## Documentation

- [docs/DESIGN.md](docs/DESIGN.md): requirements, architecture, decisions, testing and benchmark methodology, milestones.
- [docs/perf-log.md](docs/perf-log.md): every performance measurement, including the ones that made things worse.

## License

MIT; see [LICENSE](LICENSE). Nasdaq, TotalView and ITCH are trademarks of Nasdaq, Inc. This project is not affiliated with Nasdaq.
