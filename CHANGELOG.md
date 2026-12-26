# Changelog

## 0.1.0 (not yet released)

The first version:

- The schedulers `WheelScheduler`, `DrrScheduler`, `FixedDrrScheduler`, `ExactDrrScheduler`, `RoundRobin` and
  `TwoClassScheduler`, with weights that follow counts or are given.
- `AllMessages`, which keeps every message, and `LatestMessages`, which keeps only the latest of each flow.
- `OutputLimit` and `RateLimit`, which keep the output queue short and the rate within a limit.
- A CMake package, for `FetchContent` and `find_package`.
