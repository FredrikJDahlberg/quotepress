# quotepress

Decides who sends next when there is more to send than there is bandwidth for. Popular keys get more of it, and
no key is starved. A key is whatever has messages of its own: an instrument, an account, a sensor. What makes one popular
is up to the application.

A header-only C++20 library without dependencies.

## How it works

The scheduler knows only keys, never messages, so it cannot merge or drop any. The application says which keys have
something to send, and is called when it is a key's turn. It then makes the message from its latest data, and writes it
straight into the output.

- Keys are in buckets by how often they are counted, with limits between them such as 10 and 100.
  A key moves up at once when its count passes a limit, also while it waits. The limits can be given, or follow the
  counts: each bucket, from the top, then has about half of the counts left. A dominant key gets a bucket of its own.
- Keys are never sorted. A small table has the number of keys for each range of counts, so choosing new limits takes the
  same time for a thousand keys as for a million.
- Each bucket has a share of the sends: what its keys would get at a rate proportional to the square root of their
  counts, plus a reserve that all keys share alike. For this, every key counts one more than it was counted.
- The bucket whose turn is earliest sends next, and its turn moves on by cost / share (weighted fair queueing). Keys
  within a bucket take turns. An idle bucket saves nothing up, and owes nothing for sending while no other had anything.

The scheduler has no clock and knows no rates: the same calls give the same result on a system of any speed. It is for one
thread.

```cpp
#include "org/limitless/quotepress/Scheduler.hpp"

using namespace org::limitless::quotepress;

Scheduler scheduler(keyCount);

states[key].apply(change);
scheduler.schedule(key);             // it has something to send; keeps its place if it waits already
scheduler.count(key);                // on whatever makes it popular
if (scheduler.isRebalanceDue())      // often at first, seldom later
{
    scheduler.rebalance();
}

// Fills a packet with as many messages as there is room for, each written once.
const std::size_t used = scheduler.fill(packet, [&](const Key key, const std::span<std::byte> left) -> std::size_t {
    State& state = states[key];
    return state.messageSize() <= left.size() ? state.encode(left) : 0; // 0: no room, so it keeps its place
});
```

`poll` is for any other output, such as one where room for each message is claimed first. It sends at most the given
number, to leave time for input and other work:

```cpp
scheduler.poll(16, [&](const Key key) -> std::size_t {
    const std::size_t size = states[key].messageSize();
    const std::span<std::byte> room = output.claim(size);
    if (room.empty())
    {
        return 0; // the output is full: the key keeps its place
    }
    states[key].encode(room);
    output.commit();
    return size; // what it cost; return 1 to charge all alike
});
```

### Strategies for what waits

What happens to messages while their key waits is for the application to choose, for each flow:

| Strategy | While a key waits | Suits | Mind |
|---|---|---|---|
| Your own data, with a scheduler alone | You keep the state, or positions in a log, and write the message at the key's turn | All whose data you have | Nothing is copied |
| `AllMessages` | Every message is kept, and sent in order | Events, of which none may be left out | It can fill up, and then refuses more |
| `LatestMessages` | A newer message replaces the one that waits | Values that are useless when late and complete by themselves | **It conflates**: those replaced are never sent |

**Nothing is conflated unless you choose it.** Do not use `LatestMessages` for messages that carry only changes, unless you
merge them with `write()`: without one of them, the receiver's data would be wrong.

With a scheduler alone, a callback may `schedule` and `count` any keys.

- A key gets one turn for however many times it was scheduled while it waited. If it has more to send, `schedule` it in
  the callback: it then goes last in its line.
- If it has nothing to send after all, as when a change was undone, call `unschedule` and return 0. The next key follows at
  once.
- A message must fit an empty packet, or its key holds up the others. If there is more to send than that, send what fits
  and `schedule` it again.

The other two have a scheduler inside:

```cpp
AllMessages events(keyCount, 1'100, { .messages = 100'000, .perKey = 10'000 }); // the largest size; the room

if (!events.offer(key, bytes))
{
    // No room, and it was not taken: wait, slow down the source or give up.
}
events.poll(16, [&](const Message& message) { return send(message) ? message.bytes.size() : 0; });

LatestMessages values(keyCount, 1'100);

values.offer(key, bytes);
values.poll(16, [&](const Message& message) { return send(message) ? message.bytes.size() : 0; });
const auto neverSent = values.replacedOf(key); // or replaced(), for all keys
```

Both copy each message, in and out, and allocate only when they are made. Messages can be up to 65,507 bytes, what UDP can
carry over IPv4. `AllMessages` has one room for all keys; without `perKey`, one of them can take all of it.

### A turn for each key

`WheelScheduler` has the same functions as `Scheduler`, but each key has a turn of its own, in a timing wheel, and pays for
its own bytes. The buckets only set the weights. The wheel turns by cost, not by time: it needs no clock and goes straight
to the next key that waits.

### Bandwidth

- Shares are of what the callback returns: of bytes if it returns the size, as `fill` does, or of messages if it returns 1.
  Within a bucket of `Scheduler`, keys take turns by message either way.
- `OutputLimit` keeps the output queue short, so that what is not yet sent can still be replaced. It is for an output that
  reports what it has finished, and finds its length by itself, in bytes.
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

To start a day from history, `count` each key with its past share × 5 × the number of keys, and call `rebalance`. Keep
history by what a key stands for, not by a name that may change.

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
| `reserve` | 0.1 | A waiting key is sent within about keys / reserve sends if costs are equal; two to three times that while many keys change bucket |
| `exponent` | 0.5 | 0 treats all keys alike, 1 shares by count |
| `growth` | 0.1 | A rebalance is due when counts have grown by this share |
| `historyPerKey` | 100 | Counts are halved when they average more than this |

## Simulation

Both simulations are of market data: the keys are instruments, and trades make them popular.

`quotepress_simulation [seed]` compares ways of sharing the sends over 2,000 keys, with made-up updates and trades. Half
of the updates follow the trades and half are spread evenly. Time is counted in sends. The age is for how long receivers
had lacked a newer update of a key at the moment it traded. Here the updates are four times what can be sent (seed 1;
the mean ages with seeds 2 and 3 are close):

| | One key has 90 % of trades | Ten keys have 85 % | All alike |
|---|---|---|---|
| | mean age / longest wait | mean age / longest wait | mean age / longest wait |
| Plain conflation | 518 / 1,137 | 525 / 1,166 | 568 / 1,564 |
| By trades, 10 buckets | 112 / 7,928 | 177 / 9,656 | 644 / 8,955 |
| Square root, 2 buckets | 52 / 1,211 | 269 / 1,222 | 574 / 1,976 |
| Square root, 10 buckets | 33 / 2,369 | 74 / 2,454 | 585 / 4,298 |
| Square root, limits 10 and 100 | 41 / 1,328 | 86 / 1,512 | 565 / 3,487 |
| Square root, ten limits by a factor | 40 / 1,276 | 85 / 1,471 | 565 / 3,487 |
| **Square root, limits from a past day** | **32 / 1,765** | **75 / 1,995** | **571 / 2,133** |

With updates at half of what can be sent, but a burst of one for every key each 10,000 sends:

| | One key has 90 % of trades | Ten keys have 85 % | All alike |
|---|---|---|---|
| | mean age / longest wait | mean age / longest wait | mean age / longest wait |
| Plain conflation | 193 / 2,000 | 180 / 2,000 | 79 / 2,000 |
| Square root, 2 buckets | 10 / 2,082 | 81 / 2,064 | 79 / 2,275 |
| Square root, 10 buckets | 4 / 2,256 | 8 / 2,518 | 81 / 2,775 |
| Square root, limits 10 and 100 | 5 / 2,177 | 8 / 2,327 | 79 / 2,198 |
| Square root, limits from a past day | 4 / 2,478 | 8 / 2,521 | 78 / 2,571 |

- Two fixed limits get most of the gain, with shorter longest waits than limits that follow the counts. Rising by a factor
  does no better with ten buckets than 10 and 100 do with three.
- Limits from a past day do as well as those that follow the counts, and better when all keys trade alike. Here the past
  day had exactly the same shares of trades, which is the best case.
- The longest wait varies between seeds when limits follow the counts: with ten dominant keys it was 11,569 with seed 2.
- Two buckets that follow the counts are too few for ten dominant keys.
- When all keys trade alike there is nothing to gain.
- Without bursts and at loads up to 1, mean ages are under 3 sends whichever way is used, and plain conflation is often
  slightly better. The longest wait can still be thousands of sends for limits that follow the counts.
- At the opening, history more than halves the mean age (76 to 33). History that points at the wrong key is worse than
  none (149).

Updates of different sizes, every other key's seven times as large as those of the rest, at four times what can be sent.
Mean ages, in sends of an average update:

| | One key has 90 %, large updates | One key, small updates | Ten keys have 85 %, first large | Ten keys, first small |
|---|---|---|---|---|
| Plain conflation | 272 | 1,004 | 461 | 595 |
| Charged by update | 20 | 66 | 66 | 86 |
| Charged by the square root of the size | 23 | 60 | 67 | 84 |
| Charged by size | 27 | 56 | 70 | 86 |

How updates are charged matters little for the age. Charge by size where the shares of bandwidth themselves matter.

### Order books: buckets or a wheel

`quotepress_book_simulation [seed]` has books of ten levels, whose messages grow while they wait. Ages are in what an
average update takes if sent by itself. With limits 10 and 100, mean age / longest wait, seed 1:

| | Load 1 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| **One key has 90 % of trades** | | | | |
| Plain conflation | 0.9 / 15 | 78 / 243 | 1,102 / 2,353 | 193 / 2,008 |
| `Scheduler`, charged by update | 1.4 / 35 | 21 / 764 | 100 / 3,012 | 6 / 2,287 |
| `Scheduler`, by size | 1.4 / 31 | 40 / 1,146 | 111 / 2,875 | 10 / 2,193 |
| `WheelScheduler`, by update | 0.4 / 65 | 20 / 1,245 | 109 / 3,507 | 8 / 2,183 |
| `WheelScheduler`, by size | 0.4 / 72 | 24 / 1,831 | 145 / 6,000 | 15 / 2,407 |
| **Ten keys have 85 %** | | | | |
| Plain conflation | 0.6 / 24 | 184 / 492 | 1,159 / 2,488 | 180 / 2,008 |
| `Scheduler`, charged by update | 1.3 / 60 | 69 / 1,191 | 226 / 3,870 | 8 / 2,397 |
| `Scheduler`, by size | 1.3 / 61 | 126 / 1,228 | 258 / 3,508 | 12 / 2,348 |
| `WheelScheduler`, by update | 0.2 / 115 | 68 / 2,092 | 230 / 4,557 | 16 / 2,307 |
| `WheelScheduler`, by size | 0.2 / 152 | 90 / 3,784 | 297 / 6,807 | 23 / 2,605 |

- `Scheduler` charged by update is as good as any or better when overloaded, and in bursts. It is also the simplest.
- The wheel is better when the load is just what can be sent. The ages are small then, whichever is used.
- The wheel's strength is precision: a test finds each key within 1 % of its share of the bytes, whatever the sizes.
  Charged by size, a key with much to send waits longer for it, so its data is older.
- Limits that follow the counts, charged by size, can make for very long waits with `Scheduler`: close to
  20,000 when all keys trade alike.

The simulations do not cover `OutputLimit` and `RateLimit`. A test runs all three parts together.
These are synthetic flows, not recorded ones. Try it on your own before relying on a setting.

## Cost

`quotepress_benchmark` on an Apple M1 Pro, median of nine runs, while all keys wait:

| Keys | Buckets | Send, `Scheduler` | Send, `WheelScheduler` | Schedule a key that waits | Count | Rebalance |
|---|---|---|---|---|---|---|
| 1,000 | 2 | 10 ns | 40 ns | 2.1 ns | 8 ns | 4.3 µs |
| 1,000 | 10 | 15 ns | 40 ns | 2.1 ns | 9 ns | 4.5 µs |
| 1,000 | 20 | 15 ns | 40 ns | 2.2 ns | 9 ns | 4.6 µs |
| 10,000 | 2 | 11 ns | 50 ns | 2.1 ns | 6 ns | 4.3 µs |
| 10,000 | 10 | 16 ns | 50 ns | 2.1 ns | 8 ns | 4.4 µs |
| 10,000 | 20 | 16 ns | 48 ns | 2.1 ns | 9 ns | 4.5 µs |
| 100,000 | 2 | 11 ns | 61 ns | 2.1 ns | 5 ns | 4.2 µs |
| 100,000 | 10 | 15 ns | 60 ns | 2.1 ns | 8 ns | 4.4 µs |
| 100,000 | 20 | 16 ns | 64 ns | 2.1 ns | 8 ns | 4.5 µs |
| 1,000,000 | 2 | 59 ns | 306 ns | 4.3 ns | 18 ns | 4.2 µs |
| 1,000,000 | 10 | 23 ns | 298 ns | 3.7 ns | 25 ns | 4.5 µs |
| 1,000,000 | 20 | 26 ns | 274 ns | 3.5 ns | 22 ns | 4.5 µs |

A send is a `poll` of one key that has more to send, without making a message. Its time varies with memory more than with
buckets. The wheel takes longer, because it moves keys between its levels.

The same with a message, of a quarter of the largest size up to all of it, for 10,000 keys:

| Largest | `Scheduler`, written once into the output | `LatestMessages`, copied in and out | `AllMessages`, copied in and out |
|---|---|---|---|
| 64 bytes | 15 ns | 49 ns | 60 ns |
| 1,100 bytes | 20 ns | 79 ns | 89 ns |

## Build

```sh
cmake -S . -B cmake-build-release
cmake --build cmake-build-release --parallel
ctest --test-dir cmake-build-release
```

`-DQUOTEPRESS_SANITIZE=ON` adds the address and undefined behavior sanitizers. The tests fetch GoogleTest.
