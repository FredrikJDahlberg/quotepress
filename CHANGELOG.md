# Changelog

## Not yet released

- CMake 3.22 is enough, where 3.25 was needed. That is the version of Ubuntu 22.04.
- `AllMessages` can be made without naming its scheduler with GCC 11 too.
- `quotepress_simulation` can take how much each flow changes and trades from a file.
- `quotepress_simulation` shows ages as p50, p99 and p99.9 instead of means.
- An example, `examples/prices.cpp`.
- The readme is shorter, and the rest of it is in `docs`.

## 0.1.0 (2026-12-26)

The first version:

- The schedulers `WheelScheduler`, `DrrScheduler`, `FixedDrrScheduler`, `ExactDrrScheduler`, `RoundRobin` and
  `TwoClassScheduler`, with weights that follow counts or are given.
- `AllMessages`, which keeps every message, and `LatestMessages`, which keeps only the latest of each flow.
- `OutputLimit` and `RateLimit`, which keep the output queue short and the rate within a limit.
- A CMake package, for `FetchContent` and `find_package`.
