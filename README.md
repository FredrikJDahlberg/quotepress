# quotepress

Decides which update to send next when there are more updates than can be sent. For market data, risk figures, positions
and other flows where only the latest value matters. **Not for orders or fills**, of which none may be left out.

A header-only C++20 library without dependencies.

## How it works

- Each key (an instrument, an account) has one slot. An update that finds an older one still waiting replaces it. Nothing
  is replaced while sends keep up, and there is no mode to turn on.
- Keys are in buckets by how often they are counted, usually by their trades, with limits between them such as 10 and 100.
  A key moves up at once when its count passes a limit. The limits can be given, or follow the counts: each bucket, from
  the top, then has about half of the counts left. A dominant key gets a bucket of its own.
- Keys are never sorted. A small table has the number of keys for each range of counts, so choosing new limits takes the
  same time for a thousand keys as for a million.
- Each bucket has a share of the sends: what its keys would get at a rate proportional to the square root of their
  counts, plus a reserve that all keys share alike. For this, every key counts one more than it was counted.
- The bucket whose turn is earliest sends next, and its turn moves on by cost / share (weighted fair queueing). Keys
  within a bucket take turns. An idle bucket saves nothing up, and owes nothing for sending while no other had updates.

The scheduler has no clock and knows no rates: the same calls give the same result on a system of any speed.

```cpp
#include "org/limitless/quotepress/OutputLimit.hpp"
#include "org/limitless/quotepress/RateLimit.hpp"
#include "org/limitless/quotepress/Scheduler.hpp"

using namespace org::limitless::quotepress;

Scheduler<Quote> scheduler(instrumentCount);
OutputLimit output;                  // keeps the output queue short
RateLimit rate(1'250'000, 1'250);    // 10 Mbit/s and bursts of 1 ms; only if there is a rate to keep to

scheduler.offer(key, quote);         // empty the input queue into this as fast as possible
scheduler.count(key);                // on each trade
if (scheduler.isRebalanceDue())      // often at the opening, seldom later
{
    scheduler.rebalance();
}
while (output.hasRoom() && rate.hasRoom(now))
{
    const auto item = scheduler.next([](const Quote& quote) { return static_cast<double>(quote.size()); });
    if (!item)
    {
        break;
    }
    send(item->key, item->value);
    output.onSent(item->value.size());
    rate.onSent(item->value.size(), now);
}
// when the output reports progress:
output.onCompleted(bytes, scheduler.waiting() != 0);
```

`offer` takes a function that merges two updates, for those that carry only changes. A scheduler is for one thread.

### Bandwidth

- `next()` charges each update alike, so the shares are of updates. With a function that gives the size, as above, they
  are of bytes. Within a bucket, keys take turns by update either way.
- `OutputLimit` is in bytes. It is for an output that reports what it has finished, and finds its length by itself.
- `RateLimit` is for an output that does not hold the sender back, such as multicast, or an agreed rate. The time is
  given to it, in nanoseconds. What is not used while idle is lost, except for the burst. In any time it lets through at
  most rate × time + burst + one update. The burst should cover the time between two looks at it.

To start a day from history, `count` each key with its past share × 5 × the number of keys, and call `rebalance`. Keep
history by what an instrument is ("front month future"), not by its name, which changes when contracts roll.

### Limits

```cpp
Settings{ .limits = { 10, 100 } }                             // three buckets
Settings{ .limits = risingLimits(10, 10, factorFor(10, 10, 100'000)) } // ten: from 10, for a highest count of 100,000
Settings{ .limits = yesterday.popularity().limits() }         // where they ended up another day
Settings{ .buckets = 10 }                                     // ten that follow the counts
```

Counts that average more than `historyPerKey` are halved, also with limits that are given.

| Setting | Default | |
|---|---|---|
| `limits` | none | The counts from which buckets 1, 2 and so on start; rounded to within about 6 % |
| `buckets` | 10 | 1 to 64, if no limits are given |
| `reserve` | 0.1 | A waiting update is sent within about keys / reserve sends if costs are equal; two to three times that while many keys change bucket |
| `exponent` | 0.5 | 0 treats all keys alike, 1 shares by count |
| `growth` | 0.1 | A rebalance is due when counts have grown by this share |
| `historyPerKey` | 100 | Counts are halved when they average more than this |

## Simulation

`quotepress_simulation [seed]` compares ways of sharing the sends over 2,000 keys, with made-up updates and trades. Half
of the updates follow the trades and half are spread evenly. Time is counted in sends. The age is for how long receivers
had lacked a newer update of a key at the moment it traded. Here the updates are four times what can be sent (seed 1;
the mean ages with seeds 2 and 3 are close):

| | One key has 90 % of trades | Ten keys have 85 % | All alike |
|---|---|---|---|
| | mean age / longest wait | mean age / longest wait | mean age / longest wait |
| Plain conflation | 519 / 1,137 | 525 / 1,166 | 568 / 1,564 |
| By trades, 10 buckets | 116 / 8,025 | 174 / 9,757 | 654 / 10,071 |
| Square root, 2 buckets | 52 / 1,210 | 268 / 1,222 | 575 / 1,961 |
| Square root, 10 buckets | 33 / 2,346 | 74 / 2,427 | 587 / 5,439 |
| Square root, limits 10 and 100 | 41 / 1,326 | 87 / 1,515 | 566 / 3,487 |
| Square root, ten limits by a factor | 40 / 1,275 | 85 / 1,473 | 566 / 3,487 |
| **Square root, limits from a past day** | **31 / 1,766** | **75 / 1,998** | **571 / 2,147** |

With updates at half of what can be sent, but a burst of one for every key each 10,000 sends:

| | One key has 90 % of trades | Ten keys have 85 % | All alike |
|---|---|---|---|
| | mean age / longest wait | mean age / longest wait | mean age / longest wait |
| Plain conflation | 193 / 2,000 | 181 / 2,000 | 79 / 2,000 |
| Square root, 2 buckets | 10 / 2,082 | 81 / 2,064 | 79 / 2,287 |
| Square root, 10 buckets | 4 / 2,255 | 8 / 2,516 | 82 / 2,779 |
| Square root, limits 10 and 100 | 5 / 2,177 | 8 / 2,327 | 79 / 2,200 |
| Square root, limits from a past day | 4 / 2,477 | 8 / 2,520 | 78 / 2,602 |

- Two fixed limits get most of the gain, with shorter longest waits than limits that follow the counts. Rising by a factor
  does no better with ten buckets than 10 and 100 do with three.
- Limits from a past day do as well as those that follow the counts, and better when all keys trade alike. Here the past
  day had exactly the same shares of trades, which is the best case.
- The longest wait varies between seeds when limits follow the counts: with ten dominant keys it was 11,284 with seed 2.
- Two buckets that follow the counts are too few for ten dominant keys.
- When all keys trade alike there is nothing to gain.
- Without bursts and at loads up to 1, mean ages are under 3 sends whichever way is used, and plain conflation is often
  slightly better. The longest wait can still be thousands of sends for limits that follow the counts.
- At the opening, history more than halves the mean age (74 to 32). History that points at the wrong key is worse than
  none (144).

Updates of different sizes, every other key's seven times as large as those of the rest, at four times what can be sent.
Mean ages, in sends of an average update:

| | One key has 90 %, large updates | One key, small updates | Ten keys have 85 %, first large | Ten keys, first small |
|---|---|---|---|---|
| Plain conflation | 272 | 1,004 | 461 | 595 |
| Charged by update | 20 | 68 | 67 | 86 |
| Charged by the square root of the size | 23 | 60 | 68 | 86 |
| Charged by size | 27 | 57 | 70 | 86 |

How updates are charged matters little for the age. Charge by size where the shares of bandwidth themselves matter.

The simulation does not cover `OutputLimit` and `RateLimit`. A test runs all three parts together.
These are synthetic flows, not recorded ones. Try it on your own before relying on a setting.

## Cost

`quotepress_benchmark` on an Apple M1 Pro, 24-byte updates, median of nine runs:

| Keys | Buckets | Send | Replace a waiting update | Count a trade | Rebalance |
|---|---|---|---|---|---|
| 1,000 | 2 | 11 ns | 0.6 ns | 8 ns | 4.1 µs |
| 1,000 | 10 | 15 ns | 0.6 ns | 8 ns | 4.3 µs |
| 1,000 | 20 | 15 ns | 0.7 ns | 8 ns | 4.4 µs |
| 10,000 | 2 | 10 ns | 1.2 ns | 6 ns | 4.1 µs |
| 10,000 | 10 | 17 ns | 1.2 ns | 6 ns | 4.4 µs |
| 10,000 | 20 | 17 ns | 1.2 ns | 6 ns | 4.4 µs |
| 100,000 | 2 | 11 ns | 1.2 ns | 4 ns | 4.2 µs |
| 100,000 | 10 | 16 ns | 1.2 ns | 4 ns | 4.3 µs |
| 100,000 | 20 | 15 ns | 1.2 ns | 4 ns | 4.4 µs |
| 1,000,000 | 2 | 77 ns | 4.3 ns | 4 ns | 4.2 µs |
| 1,000,000 | 10 | 29 ns | 4.2 ns | 4 ns | 4.4 µs |
| 1,000,000 | 20 | 29 ns | 4.2 ns | 4 ns | 4.5 µs |

All keys wait; the send includes a new offer. Send times vary with memory more than with buckets.

Why there is no timing wheel: a wheel finds what is due at a given time among many keys, but here nothing waits for a
time. The question is which bucket sends next, which takes a look at each bucket. A wheel would be right for a maximum
rate or a deadline for each key.

## Build

```sh
cmake -S . -B cmake-build-release
cmake --build cmake-build-release --parallel
ctest --test-dir cmake-build-release
```

`-DQUOTEPRESS_SANITIZE=ON` adds the address and undefined behavior sanitizers. The tests fetch GoogleTest.
