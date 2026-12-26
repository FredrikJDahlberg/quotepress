# Changelog

## 0.2.0 (2026-12-27)

- `Scheduler` is new: any number of classes of flows, each with a share of the bandwidth, whose flows are weighted or
  take turns. `AllMessages` and `LatestMessages` can have it inside.
- `TwoClassScheduler` is removed. `Scheduler` with two classes sends in the same order. Instead of
  `TwoClassScheduler<>(1'000, 60'000, 0.8)`, write `Scheduler({ { .flows = 1'000, .share = 0.8 }, { .flows = 60'000,
  .share = 0.2, .isWeighted = false } })`.
- CMake 3.22 is enough, where 3.25 was needed. That is the version of Ubuntu 22.04.
- `AllMessages` can be made without naming its scheduler with GCC 11 too.
- Limits that are not given are now half of the highest count, a quarter and so on, and there are 20 buckets, where
  there were 10. Before, each bucket had about half of the counts left. The most popular flows are told apart better,
  so their latency is lower.
- `quotepress_simulation` can take how much each flow changes and trades from a file.
- The simulations show latencies as p50, p99 and p99.9 instead of means. Those of warrants and of two classes take a
  range of seeds, such as `1-8`.
- The simulation of warrants has far fewer trades: 100 a day for the most popular, and none for half of them.
- Two examples, `examples/prices.cpp` and `examples/classes.cpp`.
- The readme is shorter, and the rest of it is in `docs`.

## 0.1.0 (2026-12-26)

The first version:

- The schedulers `WheelScheduler`, `DrrScheduler`, `FixedDrrScheduler`, `ExactDrrScheduler`, `RoundRobin` and
  `TwoClassScheduler`, with weights that follow counts or are given.
- `AllMessages`, which keeps every message, and `LatestMessages`, which keeps only the latest of each flow.
- `OutputLimit` and `RateLimit`, which keep the output queue short and the rate within a limit.
- A CMake package, for `FetchContent` and `find_package`.
