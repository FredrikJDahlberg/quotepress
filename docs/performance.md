# Performance

[Back to the readme](../README.md)

`quotepress_benchmark` on an Apple M1 Pro, median of three times nine runs, while all flows wait:

| Flows | Buckets | Send, `WheelScheduler` | Send, `DrrScheduler` | Send, `FixedDrrScheduler` | Send, `Scheduler`, one class | Send, `Scheduler`, three classes | Schedule a flow that waits | Count | Rebalance |
|---|---|---|---|---|---|---|---|---|---|
| 1,000 | 2 | 34 ns | 30 ns | 26 ns | 40 ns | 33 ns | 1.0 ns | 8 ns | 3.9 µs |
| 1,000 | 10 | 34 ns | 27 ns | 16 ns | 38 ns | 32 ns | 1.0 ns | 8 ns | 3.9 µs |
| 1,000 | 20 | 35 ns | 27 ns | 16 ns | 38 ns | 32 ns | 1.0 ns | 8 ns | 4.1 µs |
| 10,000 | 2 | 42 ns | 40 ns | 35 ns | 48 ns | 34 ns | 1.3 ns | 7 ns | 3.8 µs |
| 10,000 | 10 | 39 ns | 28 ns | 22 ns | 36 ns | 30 ns | 1.3 ns | 7 ns | 3.9 µs |
| 10,000 | 20 | 39 ns | 27 ns | 20 ns | 36 ns | 32 ns | 1.3 ns | 7 ns | 4.0 µs |
| 100,000 | 2 | 52 ns | 46 ns | 40 ns | 50 ns | 41 ns | 1.4 ns | 7 ns | 3.9 µs |
| 100,000 | 10 | 45 ns | 34 ns | 29 ns | 40 ns | 35 ns | 1.4 ns | 7 ns | 3.9 µs |
| 100,000 | 20 | 42 ns | 26 ns | 20 ns | 35 ns | 35 ns | 1.4 ns | 7 ns | 4.0 µs |
| 1,000,000 | 2 | 221 ns | 87 ns | 80 ns | 91 ns | 45 ns | 7.9 ns | 21 ns | 3.8 µs |
| 1,000,000 | 10 | 148 ns | 93 ns | 88 ns | 100 ns | 37 ns | 7.9 ns | 22 ns | 3.9 µs |
| 1,000,000 | 20 | 110 ns | 61 ns | 47 ns | 66 ns | 38 ns | 7.9 ns | 26 ns | 4.0 µs |

A send is a `poll` of one flow that has more to send, without making a message. The flows are in random order, and the
time is taken after three sends per flow. The wheel takes time because it moves flows between its levels, and varies
with memory as much as with buckets. DRR passes over flows that are in debt, so its time depends on the weights and on
`rounds`. It is longer with fewer buckets here. With 1 round it goes past few.

`FixedDrrScheduler` passes over as many, but does not keep track of the largest cost. Most of what it saves is not that
work: its code is small enough here that the compiler puts it in line. In another program that can differ.

`Scheduler` with one class is weighted by `DrrScheduler`, so the difference between the two is what the classes cost:
about 5 to 11 ns. With three classes, a tenth of the flows are weighted, with 75 % of the bandwidth, and the others take
turns, which is faster.

In `DrrScheduler`, a flow that is unscheduled leaves a hole in the active list. If at least as many are unscheduled as
there are flows before the list has gone round, one `schedule` has to close the holes. That took 3 µs with 1,000 flows,
0.12 ms with 60,000 and 6 ms with 1,000,000, when nearly all waited. Without `unschedule` there are no holes.

The same with a message, of a quarter of the largest size up to all of it, for 10,000 flows. `LatestMessages` has a
`WheelScheduler` here and `AllMessages` a `DrrScheduler`, their defaults, which is part of the difference:

| Largest | `WheelScheduler`, written once into the output | `LatestMessages`, copied in and out | `AllMessages`, copied in and out |
|---|---|---|---|
| 64 bytes | 40 ns | 74 ns | 48 ns |
| 1,100 bytes | 44 ns | 90 ns | 66 ns |
