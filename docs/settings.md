# Classes, bandwidth and settings

[Back to the readme](../README.md)

## Classes

`Scheduler` gives each class a fixed share of the bandwidth, by DRR with the classes as its flows: each class has a
quantum, of less than a message, and a deficit counter. Within a class, the flows are weighted by their counts, with
`DrrScheduler` or `WheelScheduler`, or as given. Or they take turns, one message each, so how long one waits depends on
how many there are and not on how often they change.

```cpp
Scheduler scheduler({
    { .flows = 1'000, .share = 80 },                       // flows 0 to 999 are weighted, and have 80 % while all wait
    { .flows = 60'000, .share = 20, .isWeighted = false }, // 1,000 to 60,999 take turns
});

scheduler.schedule(key);
scheduler.count(key); // of those that take turns, one that waits then goes before the ones that were not counted
scheduler.setWeights(0, weights); // of the first class
```

- Only the proportions of the shares matter. Each must be at least a thousandth of all.
- What a class does not use, the others get in proportion to their shares. It is not saved up.
- The number of flows of a class is fixed, but those that have nothing to send cost only memory. Leave room for new
  ones.
- With only the latest message kept for the flows that take turns, more changes of them are merged and none waits
  longer.
- Each weighted class has its own `settings`, counts and rebalances. `popularity` takes the number of the class.
- `ExactDrrScheduler` cannot be used in it, as that has to be told what messages cost before they are sent.

## Bandwidth

- Shares are of what the callback returns: of bytes if it returns the size, as `fill` does, or of messages if it returns
  1. With `ExactDrrScheduler` they are always of bytes.
- `OutputLimit` keeps the output queue short, so that what is not yet sent can still be replaced. It is for an output
  that reports what it has finished, and finds its length by itself, in bytes.
- `RateLimit` is for an output that does not hold the sender back, such as multicast, or an agreed rate. The time is
  given to it, in nanoseconds. What is not used while idle is lost, except for the burst. In any time it lets through at
  most rate × time + burst + one message. The burst should cover the time between two looks at it.

```cpp
OutputLimit output;
RateLimit rate(1'250'000, 1'250);    // 10 Mbit/s and bursts of 1 ms

scheduler.poll(16, [&](const Key key) -> std::size_t {
    if (!output.hasRoom() || !rate.hasRoom(now))
    {
        return 0;
    }
    const std::size_t size = send(key);
    output.onSent(size);
    rate.onSent(size, now);
    return size;
});
// when the output reports progress:
output.onCompleted(bytes, scheduler.waiting() != 0);
```

To start a day from history, `count` each flow with its past share × 5 × the number of flows, and call `rebalance`. Keep
history by what a flow stands for, not by a name that may change.

## Limits

```cpp
Settings{ .limits = { 10, 100 } }                             // three buckets
Settings{ .limits = risingLimits(10, 10, factorFor(10, 10, 100'000)) } // ten: from 10, for a highest count of 100,000
Settings{ .limits = yesterday.popularity().limits() }         // where they ended up another day
Settings{ .buckets = 20 }                                     // from half of the highest count down
```

Counts that average more than `historyPerKey` are halved, also with limits that are given.

When little is counted, that is seldom reached: with 10,000 flows and the default, a halving takes 500,000 counts. Then
let the counts fade at regular times, so that flows which are not counted any more lose their rank:

```cpp
scheduler.fade(0.5); // what was counted so far weighs half as much from now on
```

The time from one halving to the next should be long enough for a popular flow to be counted ten times or more. If it is
much shorter, the ranks follow chance more than how popular the flows are. Do not let counts fade while nothing can be
counted, such as at night.

| Setting | Default | |
|---|---|---|
| `weights` | none | One for each flow, [in place of counts](../README.md#weights-that-are-given). The other settings are then not used |
| `limits` | none | The counts from which buckets 1, 2 and so on start; rounded to within about 6 % |
| `buckets` | 20 | 1 to 64, if no limits are given. Each starts at half of the count of the next. 20 tell flows apart down to 1 / 500,000 of the highest count, 10 only to 1 / 500 |
| `reserve` | 0.1 | A waiting flow is sent within about flows / reserve sends if costs are equal; with `WheelScheduler`, up to 1.5 times that while the counts change |
| `exponent` | 1 | 1 shares by count, 0 treats all flows alike. 0.5 is in between: the others wait less than with 1, but more of the popular flows' updates are merged |
| `growth` | 0.1 | A rebalance is due when counts have grown by this share |
| `rebalancesItself` | `true` | Whether `poll` and `fill` rebalance when it is due |
| `historyPerKey` | 100 | Counts are halved when they average more than this |
