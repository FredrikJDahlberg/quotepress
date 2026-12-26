# How it works

[Back to the readme](../README.md)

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

## The methods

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

Both are fair between flows, by bytes. `Scheduler` has either inside, and can divide the flows into classes, for which
it uses deficit round robin too: see [Classes](settings.md#classes).

## Deficit round robin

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
as 1,100 bytes: it is [faster](performance.md), and has the right quantums from the first message on. Shares stay exact
if a message costs more; it is only paid for in more rounds.

```cpp
FixedDrrScheduler scheduler(keyCount, {}, 16, 1'100.0); // settings; rounds; the largest cost
AllMessages<FixedDrrScheduler> events(keyCount, 1'100, { .messages = 100'000 }, {}, 16, 1'100.0);
```

`ExactDrrScheduler` follows the published rule instead: a flow sends only while its deficit counter covers the next
message, keeps the rest for its next turn, and loses it when its queue empties. It has to know what a message costs
before it is sent, so it is for `AllMessages`, and always charges the size, whatever the callback returns. Its quantums
cover any message, as published, unless it is given more `rounds`. A test finds that it sends in the same order as the
algorithm of the paper with such quantums.

## Weights

The weights are the same for all schedulers that have any:

- Flows are in buckets by how often they are counted, with limits between them such as 10 and 100.
  A flow moves up at once when its count passes a limit, also while it is active. The limits can be given. If not,
  they are half of the highest count, a quarter of it and so on, whatever the counts are. The most popular flows are
  told apart, and a dominant one gets a bucket of its own.
- Flows are never sorted. A small table has the number of flows for each range of counts, so choosing new limits takes
  the same time for a thousand flows as for a million.
- Each bucket has a share of the sends: what its flows would get at a rate proportional to their counts, plus a reserve
  that all flows share alike. For this, every flow counts one more than it was counted. A flow's weight is its bucket's
  share divided by the flows in it.

They can also be [given](../README.md#weights-that-are-given), and then nothing is counted.

## Virtual time for each flow

`WheelScheduler` is not DRR: it has no rounds, no quantums and no deficit counters. It is close to start-time fair
queueing.

- Each flow has a turn, which is a point in virtual time, and the flow with the earliest turn sends next. Virtual time
  is counted in cost, not in seconds: it moves on as messages are sent, so no clock is needed.
- After a message, the flow's turn moves on by cost / weight. This does what the deficit counter does in DRR: a flow
  that sent much waits longer for its next turn, and no other flow pays for it.
- A popular flow's turns are close together, so it need not wait for a round to pass. That makes for lower latency than
  with DRR in most cases, above all for flows with one message at a time.
- A flow that becomes active waits for a part of its usual interval, so that popular flows go before it. It saves
  nothing up while idle. What it owes stays, unless no flow was active in between.
- The turns are in a hierarchical timing wheel, as [Varghese and Lauck](#references) published it for timers. Here it
  holds virtual time, and goes straight to the next turn instead of ticking through the empty ones. Flows are never
  sorted, so the work for a message does not grow with their number, but it is more than with DRR in many cases: see
  [Cost](performance.md).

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
