<img src="assets/logo.svg" alt="quotepress logo" width="120">

# quotepress

[![ci](https://github.com/FredrikJDahlberg/quotepress/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/FredrikJDahlberg/quotepress/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-green)](LICENSE)
![C++20](https://img.shields.io/badge/C%2B%2B-20-blue?logo=cplusplus)
![Header-only](https://img.shields.io/badge/header--only-yes-brightgreen)

quotepress provides scheduling methods for financial data, where flows need to be prioritized efficiently and fairly.
When there is more to send than there is bandwidth for, it decides which flow sends next. Popular flows get more of the
bandwidth, and no flow is starved. Nothing is conflated unless the application chooses it: it can send every message, or
only the latest of each flow.

There are two methods: deficit round robin (DRR), and a scheduler that uses virtual time instead of rounds. A flow is
whatever has messages of its own, such as an instrument or an account. Its weight follows how popular it is, by
whatever the application counts, such as trades, or [is given](#weights-that-are-given), as for currencies.

A header-only C++20 library without dependencies.

## Start here

Four currency pairs share an output, and only the latest price of each matters:

```cpp
#include <cstdio>
#include <span>

#include "org/limitless/quotepress/LatestMessages.hpp"

using namespace org::limitless::quotepress;

enum : Key { EURUSD, USDJPY, GBPUSD, EURSEK, PAIRS }; // a flow is known by its Key, a number from 0 on

int main()
{
    // For messages of up to 64 bytes. While all pairs have something to send, EURUSD gets 50 % of the bytes.
    LatestMessages prices(PAIRS, 64, { .weights = { 50, 30, 15, 5 } });

    // When a price changes. A newer one replaces one that waits.
    const double price = 1.1742;
    prices.offer(EURUSD, std::as_bytes(std::span(&price, 1)));

    // Whenever the output has room: sends up to 16 messages, the one whose turn it is first.
    prices.poll(16, [](const Message& message) {
        std::printf("flow %u: %zu bytes\n", message.key, message.bytes.size()); // send it here
        return message.bytes.size(); // what it cost, or 0 if it could not be sent: then it stays first
    });
}
```

What to use depends on what happens to a message while it waits:

| You want | Use |
|---|---|
| Only the latest message of each flow | `LatestMessages` |
| Every message, in order | `AllMessages` |
| To write each message at its flow's turn, from data that you have. Nothing is copied | [A scheduler alone](#using-one): `WheelScheduler`, or `DrrScheduler` if flows have many messages waiting |

And on how you know which flows matter:

| You know | Do |
|---|---|
| How much each is to get | [Give weights](#weights-that-are-given), as above |
| What makes one popular, such as trades | Leave out the weights, and call `count(key)` for each |

### Add it to a project

With CMake:

```cmake
include(FetchContent)
FetchContent_Declare(quotepress
        GIT_REPOSITORY https://github.com/FredrikJDahlberg/quotepress.git
        GIT_TAG        main) # better a commit, so that it changes only when you want it to
FetchContent_MakeAvailable(quotepress)

target_link_libraries(your_program PRIVATE quotepress::quotepress)
```

Or install it with `cmake --install`, see [Build](#build), and use `find_package(quotepress 0.1 REQUIRED)`. Or add
`src/main/cpp` to the include path.

It needs a compiler with C++20. It is tested with GCC and Clang on Linux, and with Apple Clang on macOS, but not with
MSVC.

### Good to know

- **Build with asserts while you develop**, so without `NDEBUG`. They find a flow that does not exist, a `poll` inside a
  callback and a `pop` without `front`. Without asserts these are undefined behavior, or send a message twice.
- **A message must fit an empty packet.** `fill` stops at one that does not fit, as there may be room in the next.
  If it returns 0 for an empty packet while `waiting()` is not 0, a message is too large, and holds up all others.
- **One thread at a time.** Nothing is locked.
- Memory is allocated when they are made and by `setWeights`, not while sending.

## Terms

The terms are those of DRR, as [Shreedhar and Varghese](#references) published it:

| Term | Here |
|---|---|
| Flow | What the bandwidth is shared between. In the code it is a `Key`, a number from 0 on |
| Packet | A *message*. In this text, a packet is what `fill` fills with messages |
| Queue | The messages of a flow that wait. The application has them, or `AllMessages`; `LatestMessages` keeps only the last |
| Active list | The flows that have something to send. `schedule` puts a flow on it, `unschedule` takes it off |
| Round | One pass over the active list |
| Weight | What a flow's share is in proportion to. It follows from the flow's `count`, or is given |
| Quantum | What a flow may send more for each round, in proportion to its weight |
| Deficit counter | What a flow may still send. Here it can go below 0: then the flow is in debt |
| Cost | What a message takes from the deficit counter: its size, or whatever the callback returns |

A *bucket* is not from DRR: it is a group of flows with about the same count, which have the same weight. It is not one
of the queues that flows are hashed to in stochastic fair queueing.

## How it works

The scheduler knows only flows, never messages, so it cannot merge or drop any. The application says which flows are
active, and is called when it is a flow's turn. It then makes the message from its latest data, and writes it straight
into the output.

There are two methods. Both share the bandwidth in proportion to the same weights, and differ in how they choose who
sends next:

| | `DrrScheduler` | `WheelScheduler` |
|---|---|---|
| Method | Deficit round robin | Virtual time for each flow |
| Sends next | The next flow on the active list that is not in debt | The flow with the earliest turn |
| A message | Lowers the flow's deficit counter | Moves the flow's own turn on |
| Popular flows | Send in bursts, of up to a quantum for each round | Are spread out evenly |

Both are fair between flows, by bytes. `RoundRobin` and `TwoClassScheduler` are for special cases: see [Which
scheduler](#which-scheduler).

### Deficit round robin

`DrrScheduler` goes round the active list. At its turn, a flow's quantum is added to its deficit counter. It sends while
the counter is above 0, and each message takes its cost from it. Then the next flow has its turn.

It differs from DRR as [published](#references) in these ways:

- **The weights can change.** They follow the counts, such as of trades, unless they are given.
- **A message is charged after it is sent**, as its size is known only then. So the deficit counter need not cover the
  whole message: it can go below 0, by less than one message, and the flow pays that back from its next quantums.
- **A debt stays when the queue empties**, where DRR sets the counter to 0. Otherwise a flow with one message at a time
  would never pay. What is left of a quantum is lost, unless the flow becomes active again before another has its turn.
  A debt is never more than the largest cost of late, and all are forgiven when no flow is active.
- **Quantums can be smaller than a message.** The least popular flow's is the largest cost of late / `rounds`, which is
  16 by default. That makes for shorter bursts of the popular flows, but a flow in debt is passed over, so the work for
  a message is not O(1), as it is in DRR with quantums of at least the largest message.
- **Quantums follow the largest cost of late**, where DRR has a fixed one. After a large message they are larger for at
  least `rounds` rounds, in which it is paid for, and at most about twice as many. They change only from one round to
  the next, so the shares stay exact.

`FixedDrrScheduler` is given the largest cost instead, and its quantums stay the same. Use it when that is known, such
as 1,100 bytes: it is [faster](#cost), and has the right quantums from the first message on. Shares stay exact if a
message costs more; it is only paid for in more rounds.

```cpp
FixedDrrScheduler scheduler(keyCount, {}, 16, 1'100.0); // settings; rounds; the largest cost
AllMessages<FixedDrrScheduler> events(keyCount, 1'100, { .messages = 100'000 }, {}, 16, 1'100.0);
```

`ExactDrrScheduler` follows the published rule instead: a flow sends only while its deficit counter covers the next
message, keeps the rest for its next turn, and loses it when its queue empties. It has to know what a message costs
before it is sent, so it is for `AllMessages`, and always charges the size, whatever the callback returns. Its quantums
cover any message, as published, unless it is given more `rounds`. A test finds that it sends in the same order as the
algorithm of the paper with such quantums.

### Weights

The weights are the same for all schedulers that have any:

- Flows are in buckets by how often they are counted, with limits between them such as 10 and 100.
  A flow moves up at once when its count passes a limit, also while it is active. The limits can be given, or follow the
  counts: each bucket, from the top, then has about half of the counts left. A dominant flow gets a bucket of its own.
- Flows are never sorted. A small table has the number of flows for each range of counts, so choosing new limits takes
  the same time for a thousand flows as for a million.
- Each bucket has a share of the sends: what its flows would get at a rate proportional to their counts, plus a reserve
  that all flows share alike. For this, every flow counts one more than it was counted. A flow's weight is its bucket's
  share divided by the flows in it.

They can also be [given](#weights-that-are-given), and then nothing is counted.

### Virtual time for each flow

`WheelScheduler` is not DRR: it has no rounds, no quantums and no deficit counters. It is close to start-time fair
queueing.

- Each flow has a turn, which is a point in virtual time, and the flow with the earliest turn sends next. Virtual time is
  counted in cost, not in seconds: it moves on as messages are sent, so no clock is needed.
- After a message, the flow's turn moves on by cost / weight. This does what the deficit counter does in DRR: a flow that
  sent much waits longer for its next turn, and no other flow pays for it.
- A popular flow's turns are close together, so it need not wait for a round to pass. That makes for lower delays than
  with DRR in most cases, above all for flows with one message at a time.
- A flow that becomes active waits for a part of its usual interval, so that popular flows go before it. It saves nothing
  up while idle. What it owes stays, unless no flow was active in between.
- The turns are in a hierarchical timing wheel, as [Varghese and Lauck](#references) published it for timers. Here it
  holds virtual time, and goes straight to the next turn instead of ticking through the empty ones. Flows are never
  sorted, so the work for a message does not grow with their number, but it is more than with DRR in many cases:
  see [Cost](#cost).

### Using one

All of them have the same functions, but for `RoundRobin`, which has no weights to `rebalance` or `fade`. They have no
clock and know no rates: the same calls give the same result on a system of any speed. They are for one thread.

```cpp
#include "org/limitless/quotepress/WheelScheduler.hpp"

using namespace org::limitless::quotepress;

WheelScheduler scheduler(keyCount);

states[key].apply(change);
scheduler.schedule(key);             // it is active now; keeps its place if it was already
scheduler.count(key);                // on whatever makes it popular

// Fills a packet with as many messages as there is room for, each written once.
const std::size_t used = scheduler.fill(packet, [&](const Key key, const std::span<std::byte> left) -> std::size_t {
    State& state = states[key];
    return state.messageSize() <= left.size() ? state.encode(left) : 0; // 0: no room, so it keeps its place
});
```

Counts take full effect at the next rebalance. `poll` and `fill` do that when the counts have grown by 10 %: often at
first, seldom later. It takes about 4 µs. To choose the moment yourself, set `rebalancesItself` to `false` and call
`rebalance` when `isRebalanceDue()`. That is also needed if you use only `front` and `pop`.

`poll` is for any other output, such as one where room for each message is claimed first. It sends at most the given
number, to leave time for input and other work:

```cpp
scheduler.poll(16, [&](const Key key) -> std::size_t {
    const std::size_t size = states[key].messageSize();
    const std::span<std::byte> room = output.claim(size);
    if (room.empty())
    {
        return 0; // the output is full: the flow keeps its place
    }
    states[key].encode(room);
    output.commit();
    return size; // what it cost; return 1 to charge all alike
});
```

### Weights that are given

Some flows are known to matter more, but there is nothing to count. Most trades in currencies, for example, are not
published. Then give each flow a weight, such as in percent:

```cpp
enum : Key { EURUSD, USDJPY, GBPUSD, EURSEK };

WheelScheduler scheduler(4, { .weights = { 50, 30, 15, 5 } });

scheduler.setWeights({ 30, 50, 15, 5 }); // from now on, such as while Tokyo is open
```

- Each flow gets its percentage of the bytes, or of whatever is charged, while all have something to send. What a flow
  does not use goes to the others in proportion to their weights.
- There must be one above 0 for every flow. They need not add up to 100, as only their proportions matter.
- `setWeights` takes effect at once: with `WheelScheduler`, a waiting flow whose weight is raised waits for no longer
  than its new interval. With DRR, a flow first uses what is left of its quantum.
- They are exact: flows are not put together in buckets, there is no reserve, and `count` does nothing. There can be up
  to 65,536 different weights.
- With `LatestMessages`, or whenever flows have one message at a time, use `WheelScheduler`, its default: see [Which
  scheduler](#which-scheduler).
- `AllMessages`, `LatestMessages` and `TwoClassScheduler` take them too, the last for its weighted flows only.

### Strategies for what waits

What happens to messages while their flow waits is for the application to choose, for each flow:

| Strategy | While a flow waits | Suits | Mind |
|---|---|---|---|
| Your own data, with a scheduler alone | You keep the state, or positions in a log, and write the message at the flow's turn | All whose data you have | Nothing is copied |
| `AllMessages` | Every message is kept, and sent in order | Events, of which none may be left out | It can fill up, and then refuses more |
| `LatestMessages` | A newer message replaces the one that waits | Values that are useless when late and complete by themselves | **It conflates**: those replaced are never sent |

**Nothing is conflated unless you choose it.** Do not use `LatestMessages` for messages that carry only changes, unless
you merge them with `write()`: without one of them, the receiver's data would be wrong.

**Conflation lowers the resolution of the data.** Updates that wait are merged into one, so receivers get fewer of them:
the latest value is right, but the steps on the way to it are lost for good. The more is conflated, the coarser the
picture of how a price moved. When there is more to send than the output can take, this cannot be avoided, but the
scheduler decides which flows it affects the most.

With a scheduler alone, a callback may `schedule`, `unschedule` and `count` any flows.

- A flow gets one turn for however many times it was scheduled while it waited. If it has more to send, `schedule` it in
  the callback: it then goes last in its line.
- If it has nothing to send after all, as when a change was undone, call `unschedule` and return 0. The next flow
  follows at once.
- If the callback both schedules and unschedules its flow, the last counts. A flow that has sent is charged in any case.
- A message must fit an empty packet, or its flow holds up the others. If there is more to send than that, send what
  fits and `schedule` it again.

The other two have a scheduler inside, `DrrScheduler` in `AllMessages` and `WheelScheduler` in `LatestMessages` unless
another is given:

```cpp
AllMessages events(keyCount, 1'100, { .messages = 100'000, .perKey = 10'000 }); // the largest size; the room
AllMessages<ExactDrrScheduler> exact(keyCount, 1'100, { .messages = 100'000 }, {}, 16); // settings; the rounds

if (!events.offer(key, bytes))
{
    // No room, and it was not taken: wait, slow down the source or give up.
}
events.poll(16, [&](const Message& message) { return send(message) ? message.bytes.size() : 0; });

LatestMessages values(keyCount, 1'100);

values.offer(key, bytes);
values.poll(16, [&](const Message& message) { return send(message) ? message.bytes.size() : 0; });
const auto neverSent = values.replacedOf(key); // or replaced(), for all flows
```

Both copy each message, in and out, and allocate only when they are made. Messages can be up to 65,507 bytes, what UDP
can carry over IPv4. `AllMessages` has one room for all flows; without `perKey`, one of them can take all of it.

### Which scheduler

| | Method | Fair between | Suits |
|---|---|---|---|
| `DrrScheduler` | DRR | Flows that stay active, by bytes, within a fixed bound | Flows with several messages in their queue |
| `FixedDrrScheduler` | DRR | As `DrrScheduler` | The same, when the largest cost is known: faster |
| `ExactDrrScheduler` | DRR with the published rule | As `DrrScheduler` | `AllMessages`, best with 16 `rounds` |
| `WheelScheduler` | Virtual time for each flow | Flows, by bytes | Flows with one message at a time, or low delays for popular flows |
| `RoundRobin` | Round robin, without quantums | Flows, by messages | Flows that are too seldom counted to tell apart, with messages of similar sizes |
| `TwoClassScheduler` | DRR between two classes | Two classes, by bytes | Some flows to weight, and many others that change all the time but are seldom counted |

- With `DrrScheduler`, a flow with a single message at a time sends at most once for each round. It is still favored, as
  less popular flows, which are in debt for longer, miss rounds, but by no more than about `rounds` times.
- Its last argument, `rounds`, is 16 by default. More make for smaller quantums, so for shorter bursts and lower delays,
  but more flows in debt to pass over.

### Two classes

`TwoClassScheduler` gives each of two classes a fixed share of the bandwidth, by DRR with the classes as its two flows:
each class has a quantum, of less than a message, and a deficit counter. Within the classes, the first flows are
weighted by their counts, with `DrrScheduler` or another. The others take turns, one message each, so how long one waits
depends on how many there are and not on how often they change. What a class does not use, the other gets.

```cpp
TwoClassScheduler<> scheduler(1'000, 60'000, 0.8); // flows 0 to 999 are weighted, and have 80 % while all wait

scheduler.schedule(key);
scheduler.count(key); // of those that take turns, one that waits then goes before the ones that were not counted
```

- Make the share of the weighted class larger than what it needs. If it is smaller, its queues grow.
- With only the latest message kept for the flows that take turns, more changes of them are merged and none waits
  longer.

### Bandwidth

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

### Limits

```cpp
Settings{ .limits = { 10, 100 } }                             // three buckets
Settings{ .limits = risingLimits(10, 10, factorFor(10, 10, 100'000)) } // ten: from 10, for a highest count of 100,000
Settings{ .limits = yesterday.popularity().limits() }         // where they ended up another day
Settings{ .buckets = 10 }                                     // ten that follow the counts
```

Counts that average more than `historyPerKey` are halved, also with limits that are given.

When little is counted, that is seldom reached: with 10,000 flows and the default, a halving takes 500,000 counts. Then
let the counts fade at regular times, so that flows which are not counted any more lose their rank:

```cpp
scheduler.fade(0.5); // what was counted so far weighs half as much from now on
```

The time from one halving to the next should be long enough for a popular flow to be counted ten times or more. **If it
is much shorter, fading does harm**: see the simulation of warrants. Do not let counts fade while nothing can be
counted, such as at night.

| Setting | Default | |
|---|---|---|
| `weights` | none | One for each flow, [in place of counts](#weights-that-are-given). The other settings are then not used |
| `limits` | none | The counts from which buckets 1, 2 and so on start; rounded to within about 6 % |
| `buckets` | 10 | 1 to 64, if no limits are given |
| `reserve` | 0.1 | A waiting flow is sent within about flows / reserve sends if costs are equal; with `WheelScheduler`, up to 1.5 times that while the counts change |
| `exponent` | 1 | 1 shares by count, 0 treats all flows alike. 0.5 gives the freshest data on average, but merges more of the popular flows' |
| `growth` | 0.1 | A rebalance is due when counts have grown by this share |
| `rebalancesItself` | `true` | Whether `poll` and `fill` rebalance when it is due |
| `historyPerKey` | 100 | Counts are halved when they average more than this |

## Simulation

The simulations are of market data: the flows are instruments, and trades make them popular.

**With the same bandwidth, the traded instruments get up to 60 times more of their updates through, and fresher ones.**
Here they are the ten of 2,000 that have 85 % of the trades. How many of their updates were sent, instead of merged into
newer ones / their mean age at a trade, in sends, for seed 1:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 60 % / 2.8 | 4.2 % / 127 | 0.5 % / 545 | 76 % / 198 |
| **By count, limits 10 and 100** | 83 % / 0.5 | 56 % / 2.4 | 32 % / 5.0 | 96 % / 0.2 |
| Square root, limits 10 and 100 | 66 % / 1.9 | 19 % / 20 | 6.2 % / 43 | 83 % / 7.0 |

The schedulers conflate nothing: here the application has chosen to keep only the latest update of each flow, as with
`LatestMessages`. More updates sent is data of a higher resolution. The load is updates per send, so at a load of 4
three of four updates cannot be sent. The rest of this section has the details, and what the other flows pay.

`quotepress_simulation [seed]` compares ways of weighting, with `WheelScheduler`, over 2,000 flows, with made-up updates
and trades. Half of the updates follow the trades and half are spread evenly. Time is counted in sends, and the load is
updates per send. Each cell has, for seed 1:

1. how many of the dominant flows' updates were merged into newer ones: **lower is better**, as those are never seen by
   receivers, and at 99 % they get one update of a hundred,
2. the mean age: for how long receivers had lacked a newer update of a flow at the moment it traded,
3. **the mean age of the dominant flows only**, the traded instruments,
4. the longest that any flow waited.

One flow has 90 % of the trades:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 49 % / 1.3 / 1.5 / 17 | 99 % / 74 / 80 / 250 | 100 % / 518 / 533 / 1,137 | 29 % / 193 / 206 / 2,000 |
| **By count, limits 10 and 100** | 26 % / 2.0 / 0.5 / 858 | 49 % / 41 / 1.1 / 3,433 | 72 % / 104 / 1.6 / 4,936 | 8 % / 8.3 / 0.2 / 2,590 |
| By count, 10 buckets | 25 % / 1.7 / 0.5 / 1,092 | 44 % / 42 / 0.9 / 4,640 | 66 % / 104 / 1.3 / 7,972 | 7 % / 5.4 / 0.2 / 2,694 |
| By count, limits from a past day | 29 % / 1.2 / 0.6 / 1,112 | 61 % / 27 / 2.3 / 4,509 | 78 % / 82 / 4.3 / 8,037 | 14 % / 5.4 / 0.8 / 2,688 |
| Square root, limits 10 and 100 | 36 % / 0.8 / 0.8 / 164 | 90 % / 8.8 / 6.0 / 789 | 98 % / 43 / 16 / 1,803 | 24 % / 7.9 / 3.5 / 2,083 |
| Square root, 10 buckets | 35 % / 0.8 / 0.8 / 236 | 88 % / 7.7 / 5.0 / 997 | 97 % / 37 / 12 / 2,048 | 23 % / 6.6 / 2.5 / 2,162 |

Ten flows have 85 %:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 40 % / 2.4 / 2.8 / 41 | 96 % / 115 / 127 / 348 | 100 % / 525 / 545 / 1,166 | 24 % / 180 / 198 / 2,000 |
| **By count, limits 10 and 100** | 17 % / 7.4 / 0.5 / 1,457 | 44 % / 68 / 2.4 / 3,840 | 68 % / 167 / 5.0 / 5,798 | 4 % / 10 / 0.2 / 2,616 |
| By count, 10 buckets | 14 % / 7.1 / 0.5 / 2,025 | 39 % / 69 / 2.5 / 5,861 | 66 % / 160 / 5.8 / 8,838 | 3 % / 7.8 / 0.1 / 2,748 |
| By count, limits from a past day | 13 % / 6.8 / 0.4 / 2,029 | 38 % / 75 / 2.3 / 5,795 | 65 % / 167 / 5.3 / 8,869 | 3 % / 8.5 / 0.1 / 2,762 |
| Square root, limits 10 and 100 | 34 % / 2.0 / 1.9 / 365 | 81 % / 30 / 20 / 1,284 | 94 % / 87 / 43 / 2,056 | 17 % / 15 / 7.0 / 2,199 |
| Square root, 10 buckets | 33 % / 2.0 / 1.8 / 485 | 80 % / 25 / 18 / 1,545 | 94 % / 74 / 39 / 2,483 | 16 % / 11 / 5.1 / 2,293 |

Bursts are of an update for every flow, each 10,000 sends, at a load of 0.5 otherwise.

- **By count, the default, merges the least of what popular flows send.** At twice what can be sent, 39 to 49 % with
  ten buckets or limits of 10 and 100, and 80 % or more with the square root or plain conflation.
- **The overall mean hides what they gain.** At a load of 4, data of the ten dominant flows is 5.0 sends old by count,
  39 to 43 with the square root, and 545 with plain conflation.
- **The others pay for it when overloaded.** They wait for thousands of sends, and their trades make the mean age higher
  than with the square root, though at loads of 2 and 4 lower than with plain conflation.
- Set `exponent` to 0.5 if the average freshness of all data matters more than the popular flows.
- Ten buckets merge somewhat less of the dominant flows' updates than limits of 10 and 100, which have shorter longest
  waits.
- When all flows trade alike there is nothing to gain. Limits that follow the counts then make for longer waits, up to
  8,356 sends.
- At the opening, history spares the dominant flow: 65 % of its updates are merged, instead of 86 %. History that points
  at the wrong flow is worse than none (96 %).

Updates of different sizes, every other flow's seven times as large as those of the rest, at four times what can be
sent. How many of the dominant flows' updates were merged / mean age / that of the dominant flows, in sends of an
average update:

| | One flow, large updates | One flow, small updates | Ten flows, first large | Ten flows, first small |
|---|---|---|---|---|
| Plain conflation | 100 % / 272 / 284 | 100 % / 1,004 / 1,026 | 99 % / 461 / 481 | 100 % / 595 / 619 |
| Charged by update | 69 % / 120 / 1.8 | 72 % / 68 / 1.4 | 66 % / 150 / 6.5 | 67 % / 157 / 6.5 |
| Charged by the square root of the size | 70 % / 93 / 1.8 | 62 % / 62 / 1.0 | 60 % / 119 / 5.1 | 58 % / 120 / 5.2 |
| Charged by size | 71 % / 87 / 1.9 | 54 % / 79 / 0.8 | 55 % / 133 / 5.5 | 51 % / 134 / 5.9 |

Charging by size merges fewer of the dominant flows' updates, unless the only dominant flow has the large ones. The
longest waits are then about twice as long. Charge by size where the shares of bandwidth themselves matter.

### Order books: DRR or a wheel

`quotepress_book_simulation [seed]` has books of ten levels, whose messages grow while they wait. Ages are in what an
average update takes if sent by itself. By count with limits 10 and 100, mean age / that of the dominant books /
longest wait, seed 1:

| | Load 1 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| **One flow has 90 % of trades** | | | | |
| Plain conflation | 0.9 / 1.0 / 15 | 78 / 84 / 243 | 1,102 / 1,123 / 2,353 | 193 / 207 / 2,008 |
| `DrrScheduler`, charged by update | 0.8 / 0.9 / 80 | 25 / 20 / 784 | 158 / 90 / 3,401 | 192 / 207 / 2,008 |
| `DrrScheduler`, by size | 0.8 / 0.9 / 74 | 36 / 36 / 1,164 | 215 / 141 / 5,313 | 190 / 204 / 2,139 |
| `WheelScheduler`, by update | 0.4 / 0.4 / 88 | 97 / 2.3 / 6,019 | 284 / 4.9 / 11,315 | 6.8 / 0.2 / 2,625 |
| `WheelScheduler`, by size | 0.4 / 0.4 / 84 | 125 / 2.3 / 11,039 | 337 / 4.5 / 15,414 | 7.2 / 0.2 / 2,938 |
| Square root, `WheelScheduler`, by update | 0.4 / 0.5 / 65 | 20 / 13 / 1,245 | 109 / 34 / 3,507 | 8.1 / 4.0 / 2,183 |
| **Ten flows have 85 %** | | | | |
| Plain conflation | 0.6 / 0.7 / 24 | 184 / 201 / 492 | 1,159 / 1,190 / 2,488 | 180 / 200 / 2,008 |
| `DrrScheduler`, charged by update | 0.6 / 0.7 / 179 | 61 / 39 / 1,479 | 235 / 118 / 3,966 | 178 / 198 / 2,008 |
| `DrrScheduler`, by size | 0.6 / 0.7 / 105 | 80 / 71 / 2,496 | 283 / 171 / 5,697 | 176 / 196 / 2,203 |
| `WheelScheduler`, by update | 0.1 / 0.1 / 153 | 165 / 5.8 / 6,744 | 460 / 17 / 13,390 | 10 / 0.2 / 2,611 |
| `WheelScheduler`, by size | 0.1 / 0.1 / 221 | 222 / 6.5 / 12,437 | 587 / 16 / 18,269 | 11 / 0.2 / 3,035 |
| Square root, `WheelScheduler`, by update | 0.2 / 0.2 / 115 | 68 / 40 / 2,092 | 230 / 102 / 4,557 | 16 / 7.7 / 2,307 |

- The mean has the trades of all books, so it hides what the dominant ones gain.
- **In bursts, `DrrScheduler` is no better than plain conflation.** A book has one message at a time, and one without
  debt sends that at its first turn, whatever its weight. The wheel lets the popular books go first.
- When overloaded, books in general are fresher with `DrrScheduler` and wait less than with the wheel, which gives the
  popular ones more. At a load of 2 with one dominant book, the wheel makes them older than plain conflation does.
- The wheel's strength is precision: a test finds each flow within 1 % of its share of the bytes, whatever the sizes.
- Limits that follow the counts, charged by size, can make for very long waits: up to 28,083.

### Queues: when every message is kept

`quotepress_queue_simulation [seed]` has messages of 157 and 1,100 bytes, of which none is merged. Ten of 2,000 flows
are popular, each with 200 counts against 1. Times are in average messages, for seed 1.

How far the flow that is furthest from it is from its fair share of the bytes, while all shown keep waiting, and the
mean delay of the popular flows' messages when they send 80 % of their share and the others always have more:

| Others that wait | 1 | 100 | 1,990 |
|---|---|---|---|
| Round robin | 0.27 × / 9 | 0.25 × / 301 | 0.25 × / 5,625 |
| `WheelScheduler` | 1.00 × / 5 | 1.00 × / 15 | 1.00 × / 265 |
| `DrrScheduler`, 1 round | 1.00 × / 11 | 1.00 × / 305 | 1.00 × / 2,264 |
| `DrrScheduler`, 16 rounds | 1.00 × / 6 | 1.00 × / 28 | 1.00 × / 288 |
| `DrrScheduler`, 64 rounds | 1.00 × / 5 | 1.00 × / 17 | 1.00 × / 276 |
| `ExactDrrScheduler`, 1 round | 1.00 × / 11 | 1.00 × / 305 | 1.00 × / 2,258 |
| `ExactDrrScheduler`, 16 rounds | 1.00 × / 5 | 1.00 × / 29 | 1.00 × / 300 |

A market in which trades set the weights, and other flows become popular every 50,000. Mean delay of the popular flows'
messages / of the others':

| | Load 0.7 | Load 0.95 | Load 0.7 and bursts |
|---|---|---|---|
| Round robin | 2.9 / 2.7 | 27 / 8 | 1,076 / 558 |
| `WheelScheduler` | 1.9 / 3.5 | 4.5 / 25 | 352 / 922 |
| `DrrScheduler` | 2.7 / 2.9 | 12 / 19 | 544 / 825 |
| `ExactDrrScheduler`, 1 round | 2.7 / 2.9 | 13 / 18 | 476 / 827 |
| `ExactDrrScheduler`, 16 rounds | **1.9** / 3.0 | **4.5** / 17 | **269** / 681 |

- With one round, the two rules of DRR give nearly the same delays. With 16, the published rule is much better for the
  popular flows. Most flows have one message at a time here. With `DrrScheduler`, a flow without debt sends that at its
  first turn, whatever its weight. With the published rule, it has to wait until its quantums cover the message, which
  takes a popular flow fewer rounds.
- It also favors small messages, which are covered sooner. That is part of the gain, but not all: with messages of one
  size, the popular flows' delay at load 0.95 is 3.3 instead of 8.4.
- When the popular flows compete with others that always have more to send, as in the table before, the rules differ
  little.

### Warrants: many changes and few trades

`quotepress_warrant_simulation [seed]` has 10,000 warrants on 100 underlyings. When one of those moves, all its warrants
change at once. There is one trade for each 1,000 sends, most of them in 20 warrants, and those are replaced by others
three times. Each of them trades about every 23,500 sends.

Mean age, in sends, of the warrants that trade now: for how long a newer price has been waiting. Means of seeds 1 to 8:

| | Counts halved every | All kept, load 0.9 | Latest, load 0.9 | Latest, load 2 | Latest, load 4 |
|---|---|---|---|---|---|
| Round robin | | 141 | 13 | 513 | 1,829 |
| `WheelScheduler` | never | 19 | 2.2 | 114 | 447 |
| | 400,000 | **13** | **1.6** | **79** | **329** |
| | 100,000 | 14 | 1.9 | 97 | 421 |
| | 25,000 | 38 | 4.8 | 240 | 940 |
| `DrrScheduler` | never | 31 | 11 | 187 | 651 |
| | 400,000 | 25 | 10 | 163 | 573 |
| | 100,000 | 29 | 12 | 218 | 786 |
| | 25,000 | 55 | 17 | 331 | 1,301 |

- `WheelScheduler` keeps the traded warrants the freshest, also when every change is kept.
- Halving every 17 trades of a warrant that trades helps with every scheduler and load. Every 4 is no clear gain, and
  every one is worse than never.

A common alternative is to conflate with a fixed hold-back time, alike for all. Time is divided into periods. The first
change of a warrant in a period is sent at once. Those that follow are held back, and sent as one message at its end.
What was let through is not merged any more. Mean age of the warrants that trade now / of the others, with the period
that is about the best for each load, and counts halved every 400,000 sends:

| | Load 0.9 | Load 2 | Load 4 |
|---|---|---|---|
| Fixed hold-back, period of 800, 9,000 and 17,000 sends | 56 / 57 | 2,719 / 2,686 | 7,658 / 7,590 |
| Round robin | 13 / 13 | 513 / 511 | 1,829 / 1,818 |
| `WheelScheduler` | **1.6** / 16 | **79** / 641 | **329** / 2,194 |
| `DrrScheduler` | 10 / 23 | 163 / 522 | 573 / 1,823 |

- **A fixed hold-back makes the traded warrants wait as long as those that nobody trades.** The wheel makes the others
  wait up to 25 % longer than round robin does, for traded warrants that are 6 to 8 times as fresh.
- **The period has to suit the load.** With 9,000 sends at a load of 4, more is let through than can be sent, and the
  ages grow for as long as that lasts. With 17,000 at a load of 2, they are twice what they need to be. The schedulers
  have no period: with only the latest price kept, a change is merged only if it waits because the output is busy.
- A hold-back limits what each flow sends without knowing what the output can take, which can be done where the two are
  far apart. The schedulers have to be where the output is.

### Ordinary books and quoted ones: two classes

`quotepress_two_class_simulation [seed [market makers]]` has 1,000 ordinary books with 30,000 changes a second, all of
which are sent, and 60,000 books of warrants, of which only the latest is. When an underlying ticks, all market makers
requote its warrants at once, but only those whose rounded price changes. A few of the 200 underlyings have most of the
warrants and of the ticks. Each of 6 market makers sends 10,000 updates a second when the market is calm and 50,000 when
it is busy.

When it is busy, the mean delay of the ordinary books' messages / the longest wait of a warrant, in milliseconds. Means
of seeds 1 to 4:

| Messages a second | 50,000 | 100,000 | 200,000 |
|---|---|---|---|
| One round robin | 5,388 / 466 | 1,141 / 185 | 170 / 66 |
| One `WheelScheduler` | 27 / 1,582 | 2.1 / 325 | 0.4 / 88 |
| One `DrrScheduler` | 83 / 1,422 | 32 / 278 | 13 / 78 |
| **Two classes, 80 %** | **0.07** / 1,463 | **0.02** / 280 | **0.01** / 75 |
| Two classes, 50 % | 979 / 1,090 | 0.04 / 280 | 0.01 / 75 |

- With two classes, the ordinary books do not notice how many warrants there are or how often they are quoted, nor when
  thousands of them change at once.
- The warrants' longest wait is about the same as with one of the weighted schedulers for all.
- A share of 50 % is too little at 50,000 messages a second, as the ordinary books need 60 %.
- A warrant whose update waits when it trades is sent within about 0.1 ms, instead of after 18 to 520 ms with one of the
  weighted schedulers for all.
- With 8 market makers, more is merged, and the warrants' longest wait is up to 18 % longer.

The simulations do not cover `OutputLimit` and `RateLimit`. A test runs all three parts together.
These are synthetic flows, not recorded ones. Try it on your own before relying on a setting.

## Cost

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

## Build

```sh
cmake -S . -B cmake-build-release
cmake --build cmake-build-release --parallel
ctest --test-dir cmake-build-release
```

`-DQUOTEPRESS_SANITIZE=ON` adds the address and undefined behavior sanitizers, and asserts. The tests fetch GoogleTest.

To install the headers and the CMake package, without building the tests:

```sh
cmake -S . -B cmake-build-install -DQUOTEPRESS_BUILD_TESTS=OFF
cmake --install cmake-build-install --prefix /where/to/install
```

See [CHANGELOG.md](CHANGELOG.md) for what has changed, and [CONTRIBUTING.md](CONTRIBUTING.md) for how to contribute.

## References

**Deficit round robin.** M. Shreedhar and George Varghese, "Efficient Fair Queueing Using Deficit Round Robin",
*Proceedings of ACM SIGCOMM '95*, 1995, pages 231–242.
[doi:10.1145/217382.217453](https://doi.org/10.1145/217382.217453)

Also in *IEEE/ACM Transactions on Networking*, volume 4, number 3, June 1996, pages 375–385.
[doi:10.1109/90.502236](https://doi.org/10.1109/90.502236)

**Timing wheel.** George Varghese and Tony Lauck, "Hashed and Hierarchical Timing Wheels: Data Structures for the
Efficient Implementation of a Timer Facility", *Proceedings of the 11th ACM Symposium on Operating Systems Principles
(SOSP '87)*, 1987, pages 25–38. [doi:10.1145/41457.37504](https://doi.org/10.1145/41457.37504)

Also in *IEEE/ACM Transactions on Networking*, volume 5, number 6, December 1997, pages 824–834.
[doi:10.1109/90.650142](https://doi.org/10.1109/90.650142)

## License

Copyright 2026 Fredrik Dahlberg

Licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
