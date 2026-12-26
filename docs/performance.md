# Performance

[Back to the readme](../README.md)

`quotepress_benchmark` on an Apple M1 Pro, median of three times nine runs, while all flows wait:

| Flows | Buckets | Send, `WheelScheduler` | Send, `DrrScheduler` | Send, `FixedDrrScheduler` | Schedule a flow that waits | Count | Rebalance |
|---|---|---|---|---|---|---|---|
| 1,000 | 2 | 34 ns | 26 ns | 21 ns | 1.1 ns | 8 ns | 4.0 µs |
| 1,000 | 10 | 34 ns | 25 ns | 15 ns | 1.1 ns | 8 ns | 4.2 µs |
| 1,000 | 20 | 35 ns | 25 ns | 15 ns | 1.1 ns | 8 ns | 4.3 µs |
| 10,000 | 2 | 41 ns | 30 ns | 27 ns | 1.2 ns | 6 ns | 4.0 µs |
| 10,000 | 10 | 39 ns | 27 ns | 20 ns | 1.2 ns | 6 ns | 4.2 µs |
| 10,000 | 20 | 39 ns | 26 ns | 20 ns | 1.2 ns | 7 ns | 4.3 µs |
| 100,000 | 2 | 44 ns | 34 ns | 29 ns | 1.2 ns | 6 ns | 4.1 µs |
| 100,000 | 10 | 44 ns | 26 ns | 20 ns | 1.2 ns | 6 ns | 4.3 µs |
| 100,000 | 20 | 47 ns | 25 ns | 20 ns | 1.2 ns | 6 ns | 4.4 µs |
| 1,000,000 | 2 | 150 ns | 109 ns | 101 ns | 5.0 ns | 20 ns | 4.1 µs |
| 1,000,000 | 10 | 117 ns | 47 ns | 39 ns | 5.0 ns | 21 ns | 4.3 µs |
| 1,000,000 | 20 | 114 ns | 48 ns | 40 ns | 5.0 ns | 21 ns | 4.3 µs |

A send is a `poll` of one flow that has more to send, without making a message. The flows are in random order, and the
time is taken after three sends per flow. The wheel takes time because it moves flows between its levels, and varies
with memory more than with buckets. DRR passes over flows that are in debt, so its time depends on the weights and on
`rounds`: about eight for each send with 2 buckets here, and about three with 10. With 1 round it goes past few.

`FixedDrrScheduler` passes over as many, but does not keep track of the largest cost. Most of what it saves is not that
work: its code is small enough here that the compiler puts it in line. In another program that can differ.

In `DrrScheduler`, a flow that is unscheduled leaves a hole in the active list. If at least as many are unscheduled as
there are flows before the list has gone round, one `schedule` has to close the holes. That took 3 µs with 1,000 flows,
0.12 ms with 60,000 and 6 ms with 1,000,000, when nearly all waited. Without `unschedule` there are no holes.

The same with a message, of a quarter of the largest size up to all of it, for 10,000 flows. `LatestMessages` has a
`WheelScheduler` here and `AllMessages` a `DrrScheduler`, their defaults, which is part of the difference:

| Largest | `WheelScheduler`, written once into the output | `LatestMessages`, copied in and out | `AllMessages`, copied in and out |
|---|---|---|---|
| 64 bytes | 41 ns | 76 ns | 48 ns |
| 1,100 bytes | 45 ns | 100 ns | 69 ns |
