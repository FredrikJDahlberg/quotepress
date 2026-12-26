# Performance

[Back to the readme](../README.md)

`quotepress_benchmark` on an Apple M1 Pro, median of three times nine runs, while all flows wait:

| Flows | Buckets | Send, `WheelScheduler` | Send, `DrrScheduler` | Send, `FixedDrrScheduler` | Schedule a flow that waits | Count | Rebalance |
|---|---|---|---|---|---|---|---|
| 1,000 | 2 | 35 ns | 31 ns | 26 ns | 1.1 ns | 8 ns | 3.9 µs |
| 1,000 | 10 | 35 ns | 27 ns | 15 ns | 1.1 ns | 8 ns | 3.9 µs |
| 1,000 | 20 | 34 ns | 27 ns | 16 ns | 1.1 ns | 8 ns | 4.1 µs |
| 10,000 | 2 | 42 ns | 39 ns | 36 ns | 1.2 ns | 6 ns | 3.8 µs |
| 10,000 | 10 | 39 ns | 28 ns | 22 ns | 1.2 ns | 7 ns | 3.9 µs |
| 10,000 | 20 | 38 ns | 26 ns | 20 ns | 1.2 ns | 7 ns | 4.0 µs |
| 100,000 | 2 | 49 ns | 44 ns | 41 ns | 1.2 ns | 6 ns | 3.9 µs |
| 100,000 | 10 | 45 ns | 34 ns | 30 ns | 1.2 ns | 6 ns | 3.9 µs |
| 100,000 | 20 | 43 ns | 26 ns | 20 ns | 1.2 ns | 6 ns | 4.0 µs |
| 1,000,000 | 2 | 215 ns | 84 ns | 81 ns | 4.9 ns | 19 ns | 3.8 µs |
| 1,000,000 | 10 | 146 ns | 86 ns | 84 ns | 4.8 ns | 19 ns | 3.9 µs |
| 1,000,000 | 20 | 103 ns | 53 ns | 42 ns | 4.7 ns | 22 ns | 4.0 µs |

A send is a `poll` of one flow that has more to send, without making a message. The flows are in random order, and the
time is taken after three sends per flow. The wheel takes time because it moves flows between its levels, and varies
with memory as much as with buckets. DRR passes over flows that are in debt, so its time depends on the weights and on
`rounds`. It is longer with fewer buckets here. With 1 round it goes past few.

`FixedDrrScheduler` passes over as many, but does not keep track of the largest cost. Most of what it saves is not that
work: its code is small enough here that the compiler puts it in line. In another program that can differ.

In `DrrScheduler`, a flow that is unscheduled leaves a hole in the active list. If at least as many are unscheduled as
there are flows before the list has gone round, one `schedule` has to close the holes. That took 3 µs with 1,000 flows,
0.12 ms with 60,000 and 6 ms with 1,000,000, when nearly all waited. Without `unschedule` there are no holes.

The same with a message, of a quarter of the largest size up to all of it, for 10,000 flows. `LatestMessages` has a
`WheelScheduler` here and `AllMessages` a `DrrScheduler`, their defaults, which is part of the difference:

| Largest | `WheelScheduler`, written once into the output | `LatestMessages`, copied in and out | `AllMessages`, copied in and out |
|---|---|---|---|
| 64 bytes | 40 ns | 74 ns | 48 ns |
| 1,100 bytes | 44 ns | 90 ns | 66 ns |
