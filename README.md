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
- Each bucket has a share of the sends: what its keys would get at a rate proportional to their counts, plus a reserve
  that all keys share alike. For this, every key counts one more than it was counted.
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
| `exponent` | 1 | 1 shares by count, 0 treats all keys alike. 0.5 gives the freshest data on average, but merges more of the popular keys' |
| `growth` | 0.1 | A rebalance is due when counts have grown by this share |
| `historyPerKey` | 100 | Counts are halved when they average more than this |

## Simulation

Both simulations are of market data: the keys are instruments, and trades make them popular.

`quotepress_simulation [seed]` compares ways of sharing the sends over 2,000 keys, with made-up updates and trades. Half
of the updates follow the trades and half are spread evenly. Time is counted in sends, and the load is updates per send.
Each cell has, for seed 1:

1. how many of the dominant keys' updates were merged into newer ones,
2. the mean age: for how long receivers had lacked a newer update of a key at the moment it traded,
3. the longest that any key waited.

One key has 90 % of the trades:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 49 % / 1.3 / 17 | 99 % / 74 / 250 | 100 % / 518 / 1,137 | 29 % / 193 / 2,000 |
| **By count, limits 10 and 100** | 26 % / 1.7 / 517 | 41 % / 54 / 3,224 | 65 % / 144 / 6,601 | 8 % / 4.1 / 2,602 |
| By count, 10 buckets | 27 % / 1.3 / 694 | 42 % / 41 / 4,167 | 65 % / 112 / 7,928 | 9 % / 3.0 / 2,757 |
| By count, limits from a past day | 27 % / 1.2 / 705 | 42 % / 39 / 4,205 | 66 % / 113 / 7,945 | 9 % / 3.0 / 2,753 |
| Square root, limits 10 and 100 | 52 % / 2.6 / 56 | 96 % / 15 / 502 | 98 % / 41 / 1,328 | 26 % / 4.9 / 2,177 |
| Square root, 10 buckets | 53 % / 2.5 / 36 | 96 % / 14 / 526 | 98 % / 33 / 2,369 | 26 % / 4.4 / 2,256 |

Ten keys have 85 %:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 40 % / 2.4 / 41 | 96 % / 115 / 348 | 100 % / 525 / 1,166 | 24 % / 180 / 2,000 |
| **By count, limits 10 and 100** | 11 % / 9.5 / 1,166 | 30 % / 116 / 5,095 | 64 % / 216 / 7,163 | 2 % / 6.7 / 2,700 |
| By count, 10 buckets | 12 % / 8.3 / 1,989 | 31 % / 94 / 6,861 | 64 % / 177 / 9,656 | 2 % / 4.8 / 2,892 |
| By count, limits from a past day | 12 % / 7.3 / 1,962 | 31 % / 94 / 6,833 | 64 % / 179 / 9,735 | 2 % / 4.5 / 2,884 |
| Square root, limits 10 and 100 | 43 % / 4.0 / 84 | 89 % / 41 / 589 | 94 % / 86 / 1,512 | 16 % / 8.1 / 2,327 |
| Square root, 10 buckets | 43 % / 4.3 / 101 | 89 % / 37 / 950 | 95 % / 74 / 2,454 | 16 % / 7.6 / 2,518 |

Bursts are of an update for every key, each 10,000 sends, at a load of 0.5 otherwise.

- **By count, the default, merges the least of what popular keys send.** At twice what can be sent, about 40 % for one
  dominant key and 30 % for ten, and about 90 % or more with the others.
- **The others pay for it when overloaded.** They wait for thousands of sends, and their trades make the mean age higher
  than with the square root. At a load of 2, ten dominant keys and three buckets, it is no better than with plain conflation.
- Set `exponent` to 0.5 if the average freshness of all data matters more than the popular keys.
- Limits of 10 and 100 do as well for the dominant keys as ten buckets, with shorter longest waits.
- When all keys trade alike there is nothing to gain. Limits that follow the counts then make for longer waits, up to
  11,307 sends.
- At the opening, history spares the dominant key: 65 % of its updates are merged, instead of 86 %. History that points at
  the wrong key is worse than none (95 %).

Updates of different sizes, every other key's seven times as large as those of the rest, at four times what can be sent.
How many of the dominant keys' updates were merged / mean age, in sends of an average update:

| | One key, large updates | One key, small updates | Ten keys, first large | Ten keys, first small |
|---|---|---|---|---|
| Plain conflation | 100 % / 272 | 100 % / 1,004 | 99 % / 461 | 100 % / 595 |
| Charged by update | 68 % / 126 | 68 % / 66 | 64 % / 183 | 64 % / 182 |
| Charged by the square root of the size | 71 % / 95 | 65 % / 68 | 65 % / 172 | 64 % / 194 |
| Charged by size | 73 % / 80 | 63 % / 72 | 66 % / 154 | 64 % / 184 |

How updates are charged matters little for the merging. Charge by size where the shares of bandwidth themselves matter.

### Order books: buckets or a wheel

`quotepress_book_simulation [seed]` has books of ten levels, whose messages grow while they wait. Ages are in what an
average update takes if sent by itself. By count with limits 10 and 100, mean age / longest wait, seed 1:

| | Load 1 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| **One key has 90 % of trades** | | | | |
| Plain conflation | 0.9 / 15 | 78 / 243 | 1,102 / 2,353 | 193 / 2,008 |
| `Scheduler`, charged by update | 0.5 / 58 | 142 / 6,960 | 401 / 16,036 | 4.4 / 2,633 |
| `Scheduler`, by size | 0.5 / 49 | 159 / 7,765 | 522 / 22,131 | 4.4 / 2,633 |
| `WheelScheduler`, by update | 0.4 / 88 | 97 / 6,019 | 284 / 11,315 | 6.8 / 2,625 |
| `WheelScheduler`, by size | 0.4 / 84 | 125 / 11,039 | 337 / 15,414 | 7.2 / 2,938 |
| Square root, `Scheduler`, by update | 1.4 / 35 | 21 / 764 | 100 / 3,012 | 6.1 / 2,287 |
| **Ten keys have 85 %** | | | | |
| Plain conflation | 0.6 / 24 | 184 / 492 | 1,159 / 2,488 | 180 / 2,008 |
| `Scheduler`, charged by update | 0.2 / 82 | 244 / 8,831 | 497 / 15,023 | 5.2 / 2,668 |
| `Scheduler`, by size | 0.2 / 80 | 367 / 13,570 | 673 / 22,180 | 5.2 / 2,668 |
| `WheelScheduler`, by update | 0.1 / 153 | 165 / 6,744 | 460 / 13,390 | 10 / 2,611 |
| `WheelScheduler`, by size | 0.1 / 221 | 222 / 12,437 | 587 / 18,269 | 11 / 3,035 |
| Square root, `Scheduler`, by update | 1.3 / 60 | 69 / 1,191 | 226 / 3,870 | 8.0 / 2,397 |

- By count, books in general are older than with plain conflation at a load of 2, and fresher at 4 and in bursts. The mean
  has the trades of all books, so it does not show what the dominant ones gain.
- The wheel gives lower ages than the buckets when overloaded, and somewhat higher ones in bursts. It costs more per send.
- The wheel's strength is precision: a test finds each key within 1 % of its share of the bytes, whatever the sizes.
- Limits that follow the counts, charged by size, can make for very long waits: up to 38,223.

The simulations do not cover `OutputLimit` and `RateLimit`. A test runs all three parts together.
These are synthetic flows, not recorded ones. Try it on your own before relying on a setting.

## Cost

`quotepress_benchmark` on an Apple M1 Pro, median of nine runs, while all keys wait:

| Keys | Buckets | Send, `Scheduler` | Send, `WheelScheduler` | Schedule a key that waits | Count | Rebalance |
|---|---|---|---|---|---|---|
| 1,000 | 2 | 11 ns | 38 ns | 2.1 ns | 8 ns | 4.1 µs |
| 1,000 | 10 | 13 ns | 38 ns | 2.1 ns | 8 ns | 4.4 µs |
| 1,000 | 20 | 13 ns | 39 ns | 2.1 ns | 8 ns | 4.4 µs |
| 10,000 | 2 | 10 ns | 45 ns | 2.1 ns | 6 ns | 4.2 µs |
| 10,000 | 10 | 14 ns | 43 ns | 2.1 ns | 8 ns | 4.3 µs |
| 10,000 | 20 | 14 ns | 43 ns | 2.1 ns | 8 ns | 4.4 µs |
| 100,000 | 2 | 10 ns | 52 ns | 2.1 ns | 5 ns | 4.5 µs |
| 100,000 | 10 | 14 ns | 59 ns | 2.2 ns | 8 ns | 4.4 µs |
| 100,000 | 20 | 13 ns | 49 ns | 2.1 ns | 8 ns | 4.5 µs |
| 1,000,000 | 2 | 31 ns | 176 ns | 3.4 ns | 16 ns | 4.2 µs |
| 1,000,000 | 10 | 17 ns | 120 ns | 3.5 ns | 21 ns | 4.4 µs |
| 1,000,000 | 20 | 17 ns | 124 ns | 3.4 ns | 20 ns | 4.4 µs |

A send is a `poll` of one key that has more to send, without making a message. Its time varies with memory more than with
buckets. The wheel takes longer, because it moves keys between its levels.

The same with a message, of a quarter of the largest size up to all of it, for 10,000 keys:

| Largest | `Scheduler`, written once into the output | `LatestMessages`, copied in and out | `AllMessages`, copied in and out |
|---|---|---|---|
| 64 bytes | 14 ns | 46 ns | 53 ns |
| 1,100 bytes | 20 ns | 66 ns | 82 ns |

## Build

```sh
cmake -S . -B cmake-build-release
cmake --build cmake-build-release --parallel
ctest --test-dir cmake-build-release
```

`-DQUOTEPRESS_SANITIZE=ON` adds the address and undefined behavior sanitizers. The tests fetch GoogleTest.
