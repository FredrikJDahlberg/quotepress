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
| To write each message at its flow's turn, from data that you have. Nothing is copied | [A scheduler alone](#a-scheduler-alone): `Scheduler` |

And on how you know which flows matter:

| You know | Do |
|---|---|
| How much each is to get | [Give weights](#weights-that-are-given), as above |
| What makes one popular, such as trades | Leave out the weights, and call `count(key)` for each |
| That some kinds of flows must not slow down others, such as warrants and stocks | Put them in [classes](#classes-of-flows), each with a share of the bandwidth |

### Add it to a project

With CMake:

```cmake
include(FetchContent)
FetchContent_Declare(quotepress
        GIT_REPOSITORY https://github.com/FredrikJDahlberg/quotepress.git
        GIT_TAG        v0.2.0)
FetchContent_MakeAvailable(quotepress)

target_link_libraries(your_program PRIVATE quotepress::quotepress)
```

Or install it with `cmake --install`, see [Build](#build), and use `find_package(quotepress 0.2 REQUIRED)`. Or add
`src/main/cpp` to the include path.

It needs a compiler with C++20, and CMake 3.22 or later if CMake is used. It is tested with GCC and Clang on Linux, and
with Apple Clang on macOS, but not with MSVC.

### Good to know

- **Build with asserts while you develop**, so without `NDEBUG`. They find a flow that does not exist, a `poll` inside a
  callback and a `pop` without `front`. Without asserts these are undefined behavior, or send a message twice.
- **A message must fit an empty packet.** `fill` stops at one that does not fit, as there may be room in the next.
  If it returns 0 for an empty packet while `waiting()` is not 0, a message is too large, and holds up all others.
- **One thread at a time.** Nothing is locked.
- Memory is allocated when they are made and by `setWeights`, not while sending.

## Using it

Two complete programs: [examples/prices.cpp](examples/prices.cpp) uses a scheduler alone, with symbols for flows, and
[examples/classes.cpp](examples/classes.cpp) has shares and warrants in two classes.

### A scheduler alone

All schedulers have the same functions, but for `RoundRobin`, which has no weights to `rebalance` or `fade`, and
`Scheduler`, whose `setWeights` and `popularity` are for one of its classes. They have
no clock and know no rates: the same calls give the same result on a system of any speed. They are for one thread.

```cpp
#include "org/limitless/quotepress/Scheduler.hpp"

using namespace org::limitless::quotepress;

Scheduler scheduler({ { .flows = keyCount } }); // one class, with all flows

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

### Classes of flows

`Scheduler` can have several classes of flows, each with a share of the bandwidth. However many flows a class has and
however often they change, the others keep their shares. What a class does not use, the others get.

```cpp
Scheduler scheduler({
    { .flows = 1'020, .share = 75 },                       // 0 to 1,019: stocks and futures, weighted by their counts
    { .flows = 10'000, .share = 15, .isWeighted = false }, // 1,020 to 11,019: options, which take turns
    { .flows = 60'000, .share = 10, .isWeighted = false }, // the rest: warrants, which take turns too
});
```

- The scheduler does not know what the flows are, only how many there are at most. A class may be empty, and with only
  one it sends in the same order as `DrrScheduler` alone, for about 10 ns more a send.
- Let flows take turns if they change all the time but are seldom counted, as when market makers quote them.
- Make the share of a class whose messages must all be sent larger than what it needs. If it is smaller, its queues
  grow.
- `Scheduler<WheelScheduler>` weights with that instead of `DrrScheduler`: see [Which scheduler](#which-scheduler).
- `AllMessages<Scheduler<>>` and `LatestMessages<Scheduler<>>` take the classes in place of the number of flows.

It is only about bandwidth: messages that have to be in order with each other, such as the status and the trades of an
instrument, belong in the same flow.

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
- `AllMessages` and `LatestMessages` take them too, and `Scheduler` for each class, in its `settings`. There,
  `setWeights` has the number of the class first.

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

`Scheduler` is for most uses. It has a `DrrScheduler`, a `WheelScheduler` or a `RoundRobin`
inside for each class. Those can also be used by themselves, which is a little faster:

| | Method | Fair between | Suits |
|---|---|---|---|
| `DrrScheduler` | DRR | Flows that stay active, by bytes, within a fixed bound | Flows with several messages in their queue |
| `FixedDrrScheduler` | DRR | As `DrrScheduler` | The same, when the largest cost is known: faster |
| `ExactDrrScheduler` | DRR with the published rule | As `DrrScheduler` | `AllMessages`, best with 16 `rounds` |
| `WheelScheduler` | Virtual time for each flow | Flows, by bytes | Flows with one message at a time, or a low latency for popular flows |
| `RoundRobin` | Round robin, without quantums | Flows, by messages | Flows that are too seldom counted to tell apart, with messages of similar sizes |
| `Scheduler` | DRR between classes | Classes, by bytes, and in them as above | One kind of flows, or several that must not slow each other down |

- With `DrrScheduler`, a flow with a single message at a time sends at most once for each round. It is still favored, as
  less popular flows, which are in debt for longer, miss rounds, but by no more than about `rounds` times.
- Its last argument, `rounds`, is 16 by default. More make for smaller quantums, so for shorter bursts and lower latency,
  but more flows in debt to pass over.

## Results

**Popular instruments have a low latency even when there is more to send than the output can take.** At the 99th
percentile, in a simulated market with only the latest update of each instrument kept:

| | Plain conflation | quotepress |
|---|---|---|
| Bursts: an update for every instrument at once, and half of what can be sent otherwise | 1,874 | **2.6** |
| 1.2 times what can be sent | 18 | **5.7** |
| Twice what can be sent | 286 | **18** |
| Four times what can be sent | 1,089 | **31** |

Latency is here for how long an update has been waiting to be sent when its instrument trades, and 0 if none is. It is
what the scheduler decides, and has no network in it. The unit is the time that one message takes, so at 100,000
messages a second, 100 is 1 ms. Plain conflation sends first come, first served; quotepress is `WheelScheduler` with its
default settings, at the same bandwidth. More of the popular instruments' updates get through as well: 97 % instead of
76 % with bursts, and 63 % instead of 4.2 % at twice what can be sent.

The market is made up, and very concentrated: ten of 2,000 instruments have 85 % of the trades. Where trading is more
spread out, the gain is smaller. The others pay for it: when there is steadily more than can be sent, their latency
is higher than with plain conflation. When nothing has to wait, there is no difference. See [the
simulations](docs/simulations.md), which can also be run [with your own
market](docs/simulations.md#a-market-that-was-measured).

**Classes keep the others' latency low when thousands of quoted flows change at once.** With 1,000 stocks, 20 futures,
10,000 options and 60,000 warrants on an output of 100,000 messages a second, the p99 is 0.05 ms for the stocks with
three classes, and 131 ms with one `DrrScheduler` for all. See [the
simulation](docs/simulations.md#stocks-futures-options-and-warrants-three-classes).

A send takes 16 to 53 ns on an Apple M1 Pro with up to 100,000 flows, without making the message. See
[the measurements](docs/performance.md).

## More to read

- [How it works](docs/how-it-works.md): the terms, deficit round robin, weights and virtual time, with references.
- [Classes, bandwidth and settings](docs/settings.md): `Scheduler`, `OutputLimit`, `RateLimit`, history,
  fading counts and all settings.
- [Simulations](docs/simulations.md): how the schedulers compare, on several kinds of market data.
- [Performance](docs/performance.md): what a send takes.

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

## License

Copyright 2026 Fredrik Dahlberg

Licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
