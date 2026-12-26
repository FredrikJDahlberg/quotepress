# Simulations

[Back to the readme](../README.md)

The simulations are of market data: the flows are instruments, and trades make them popular.

**The traded instruments have a much lower latency with the same bandwidth, above all in bursts, and more of their
updates get through.** This made-up market is very concentrated: the traded instruments are the ten of 2,000 that have
85 % of the trades. Where trading is more spread out, they gain less: try it [with your own
market](#a-market-that-was-measured). The p50, p99 and p99.9 of their latency at a trade, in sends / how many of
their updates were sent, instead of merged into newer ones, for seed 1:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 0.0 / 18 / 24 / 60 % | 126 / 286 / 316 / 4.2 % | 552 / 1,089 / 1,121 / 0.5 % | 0.0 / 1,874 / 1,975 / 76 % |
| **By count, the default** | 0.0 / 5.7 / 11 / 87 % | 0.0 / 18 / 31 / 63 % | 2.4 / 31 / 48 / 36 % | 0.0 / 2.6 / 10 / 97 % |
| Square root, limits 10 and 100 | 0.0 / 13 / 17 / 66 % | 18 / 58 / 66 / 19 % | 42 / 105 / 120 / 6.2 % | 0.0 / 95 / 123 / 83 % |

The schedulers conflate nothing: here the application has chosen to keep only the latest update of each flow, as with
`LatestMessages`. More updates sent is data of a higher resolution. The load is updates per send, so at a load of 4
three of four updates cannot be sent. The rest of this section has the details, and what the other flows pay.

`quotepress_simulation [seed]` compares ways of weighting, with `WheelScheduler`, over 2,000 flows, with made-up updates
and trades. Half of the updates follow the trades and half are spread evenly. Time is counted in sends, and the load is
updates per send. Each cell has, for seed 1:

1. how many of the dominant flows' updates were merged into newer ones: **lower is better**, as those are never seen by
   receivers, and at 99 % they get one update of a hundred,
2. **the p50, p99 and p99.9 of the latency of the dominant flows**, the traded instruments: for how long receivers had
   lacked a newer update of a flow at the moment it traded, and 0 if they had the latest. At a p99 of 5, that was more
   than 5 sends at one trade of a hundred,
3. the longest that any flow waited.

There is no mean, as most latencies are short and a few very long. The p50 shows how it is most of the time, the p99 and
p99.9 how it is when much waits.

One flow has 90 % of the trades:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 49 % / 0.9 / 7.4 / 11 / 17 | 99 % / 77 / 191 / 221 / 250 | 100 % / 531 / 1,058 / 1,090 / 1,137 | 29 % / 0.0 / 1,902 / 1,988 / 2,000 |
| By count, limits 10 and 100 | 26 % / 0.3 / 2.4 / 3.1 / 858 | 49 % / 1.0 / 3.7 / 4.8 / 3,433 | 72 % / 1.4 / 4.6 / 5.8 / 4,936 | 8 % / 0.0 / 1.8 / 2.6 / 2,590 |
| **By count, 20 buckets, the default** | 25 % / 0.2 / 2.2 / 2.9 / 1,098 | 44 % / 0.9 / 3.3 / 4.4 / 4,698 | 66 % / 1.3 / 3.8 / 4.9 / 8,113 | 7 % / 0.0 / 1.8 / 2.7 / 2,685 |
| By count, limits from a past day | 25 % / 0.2 / 2.1 / 2.8 / 1,079 | 44 % / 0.9 / 3.2 / 4.3 / 4,618 | 66 % / 1.3 / 3.7 / 5.2 / 8,045 | 7 % / 0.0 / 1.7 / 2.4 / 2,682 |
| Square root, limits 10 and 100 | 36 % / 0.5 / 3.8 / 5.7 / 164 | 90 % / 5.6 / 16 / 19 / 789 | 98 % / 15 / 37 / 44 / 1,803 | 24 % / 0.0 / 34 / 39 / 2,083 |
| Square root, 20 buckets | 36 % / 0.5 / 3.7 / 5.3 / 227 | 88 % / 4.7 / 15 / 18 / 1,005 | 97 % / 11 / 31 / 37 / 2,064 | 23 % / 0.0 / 27 / 36 / 2,175 |

Ten flows have 85 %:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 40 % / 0.0 / 18 / 24 / 41 | 96 % / 126 / 286 / 316 / 348 | 100 % / 552 / 1,089 / 1,121 / 1,166 | 24 % / 0.0 / 1,874 / 1,975 / 2,000 |
| By count, limits 10 and 100 | 17 % / 0.0 / 5.7 / 8.4 / 1,457 | 44 % / 0.1 / 13 / 17 / 3,840 | 68 % / 4.0 / 18 / 23 / 5,798 | 4 % / 0.0 / 5.2 / 9.5 / 2,616 |
| **By count, 20 buckets, the default** | 13 % / 0.0 / 5.7 / 11 / 2,165 | 37 % / 0.0 / 18 / 31 / 6,081 | 64 % / 2.4 / 31 / 48 / 9,217 | 3 % / 0.0 / 2.6 / 10 / 2,764 |
| By count, limits from a past day | 13 % / 0.0 / 5.5 / 11 / 2,090 | 37 % / 0.0 / 17 / 30 / 5,942 | 64 % / 2.4 / 29 / 42 / 9,061 | 3 % / 0.0 / 2.7 / 11 / 2,759 |
| Square root, limits 10 and 100 | 34 % / 0.0 / 13 / 17 / 365 | 81 % / 18 / 58 / 66 / 1,284 | 94 % / 42 / 105 / 120 / 2,056 | 17 % / 0.0 / 95 / 123 / 2,199 |
| Square root, 20 buckets | 32 % / 0.0 / 14 / 20 / 532 | 79 % / 14 / 66 / 88 / 1,580 | 93 % / 30 / 125 / 163 / 2,478 | 16 % / 0.0 / 77 / 136 / 2,311 |

Bursts are of an update for every flow, each 10,000 sends, at a load of 0.5 otherwise.

- **By count, the default, merges the least of what popular flows send.** At twice what can be sent, 37 to 49 % with
  20 buckets or limits of 10 and 100, and 79 % or more with the square root or plain conflation.
- **Their latency is the lowest too.** At a load of 4, the p99 of the ten dominant flows is 18 sends with limits of 10
  and 100, 105 to 125 with the square root, and 1,089 with plain conflation.
- **The others pay for it when overloaded.** They wait for thousands of sends. At a load of 4, the p99 of all trades is
  3,000 to 4,300 with 20 buckets or limits of 10 and 100, against less than 1,100 with plain conflation.
- Set `exponent` to 0.5 if the highest latency of all flows matters more than the popular flows. At loads of 2 and 4,
  the p99 of all trades is then much lower than by count: about a third of it at a load of 4.
- 20 buckets merge somewhat less of the dominant flows' updates than limits of 10 and 100. With the limits, the longest
  waits are shorter, and when ten flows dominate and it is overloaded, so is their p99: 18 instead of 31 at a load of 4.
- When all flows trade alike there is nothing to gain. Limits that follow the counts then make for longer waits, up to
  8,869 sends.
- At the opening, history spares the dominant flow: 65 % of its updates are merged, instead of 85 %, and the p99 of its
  latency is 3.7 instead of 16. History that points at the wrong flow is worse than none (92 % and 30).

Updates of different sizes, every other flow's seven times as large as those of the rest, at four times what can be
sent. How many of the dominant flows' updates were merged / the p50, p99 and p99.9 of their latency, in sends of an
average update:

| | One flow, large updates | One flow, small updates | Ten flows, first large | Ten flows, first small |
|---|---|---|---|---|
| Plain conflation | 100 % / 284 / 574 / 602 | 100 % / 1,011 / 2,049 / 2,101 | 99 % / 483 / 960 / 1,005 | 100 % / 617 / 1,249 / 1,296 |
| Charged by update | 69 % / 1.7 / 4.6 / 6.1 | 72 % / 1.0 / 6.3 / 8.7 | 64 % / 2.6 / 33 / 50 | 67 % / 2.7 / 37 / 52 |
| Charged by the square root of the size | 70 % / 1.7 / 4.8 / 6.2 | 63 % / 0.6 / 4.5 / 6.8 | 58 % / 1.9 / 32 / 51 | 57 % / 1.2 / 36 / 57 |
| Charged by size | 71 % / 1.8 / 5.0 / 6.6 | 55 % / 0.5 / 3.8 / 5.3 | 54 % / 1.5 / 38 / 72 | 50 % / 0.6 / 48 / 89 |

Charging by size merges fewer of the dominant flows' updates, unless the only dominant flow has the large ones. The
longest waits are then about twice as long. Charge by size where the shares of bandwidth themselves matter.

## A market that was measured

`quotepress_simulation seed file [sends]` takes how much each flow changes and trades from a file, in place of the
made-up markets:

```
updates,trades
1200,35
800,2
```

There is a line for each flow, with how many updates and trades it had. It shows the 10 and the 100 most traded flows,
at loads from 0.9 to 4, and keeps the number of updates for each trade as it was. It simulates a million sends if not
told otherwise.

Only how much each flow has is measured, not when. Real updates come in bursts, and many flows change at the same
moment, which this leaves out.

## Order books: DRR or a wheel

`quotepress_book_simulation [seed]` has books of ten levels, whose messages grow while they wait. Latencies are in what
an average update takes if sent by itself. By count with limits 10 and 100, the p50 / p99 of the latency of the dominant
books / the p99 of all books / the longest wait, for seed 1:

| | Load 1 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| **One flow has 90 % of trades** | | | | |
| Plain conflation | 0.5 / 6.2 / 6.1 / 15 | 81 / 198 / 197 / 243 | 1,120 / 2,228 / 2,228 / 2,353 | 0.0 / 1,877 / 1,867 / 2,008 |
| `DrrScheduler`, charged by update | 0.3 / 6.5 / 6.4 / 80 | 19 / 59 / 347 / 784 | 83 / 266 / 2,432 / 3,401 | 0.0 / 1,877 / 1,866 / 2,008 |
| `DrrScheduler`, by size | 0.3 / 6.5 / 6.4 / 74 | 35 / 85 / 110 / 1,164 | 140 / 314 / 2,654 / 5,313 | 0.0 / 1,877 / 1,866 / 2,139 |
| `WheelScheduler`, by update | 0.0 / 2.2 / 2.2 / 88 | 1.9 / 7.8 / 3,362 / 6,019 | 4.3 / 14 / 7,907 / 11,315 | 0.0 / 2.1 / 3.0 / 2,625 |
| `WheelScheduler`, by size | 0.0 / 2.2 / 2.2 / 84 | 1.9 / 8.0 / 4,356 / 11,039 | 3.9 / 13 / 9,405 / 15,414 | 0.0 / 2.4 / 4.6 / 2,938 |
| Square root, `WheelScheduler`, by update | 0.0 / 2.5 / 2.4 / 65 | 12 / 32 / 317 / 1,245 | 33 / 75 / 2,298 / 3,507 | 0.0 / 37 / 42 / 2,183 |
| **Ten flows have 85 %** | | | | |
| Plain conflation | 0.0 / 8.5 / 8.2 / 24 | 201 / 430 / 428 / 492 | 1,194 / 2,358 / 2,358 / 2,488 | 0.0 / 1,848 / 1,828 / 2,008 |
| `DrrScheduler`, charged by update | 0.0 / 8.6 / 8.3 / 179 | 37 / 105 / 984 / 1,479 | 114 / 291 / 3,164 / 3,966 | 0.0 / 1,848 / 1,826 / 2,008 |
| `DrrScheduler`, by size | 0.0 / 8.7 / 8.3 / 105 | 70 / 162 / 685 / 2,496 | 171 / 361 / 3,291 / 5,697 | 0.0 / 1,848 / 1,826 / 2,203 |
| `WheelScheduler`, by update | 0.0 / 2.1 / 2.0 / 153 | 3.5 / 25 / 4,336 / 6,744 | 15 / 55 / 9,517 / 13,390 | 0.0 / 5.3 / 280 / 2,611 |
| `WheelScheduler`, by size | 0.0 / 2.1 / 1.9 / 221 | 3.0 / 34 / 5,972 / 12,437 | 13 / 55 / 12,333 / 18,269 | 0.0 / 5.7 / 276 / 3,035 |
| Square root, `WheelScheduler`, by update | 0.0 / 3.2 / 3.1 / 115 | 39 / 100 / 1,062 / 2,092 | 101 / 232 / 3,103 / 4,557 | 0.0 / 96 / 265 / 2,307 |

- **In bursts, `DrrScheduler` is no better than plain conflation.** A book has one message at a time, and one without
  debt sends that at its first turn, whatever its weight. The wheel lets the popular books go first.
- When overloaded, the dominant books gain the most with the wheel, and the others pay the most for it. The p99 of all
  books is lower with `DrrScheduler`, but mostly higher than with plain conflation too.
- The wheel's strength is precision: a test finds each flow within 1 % of its share of the bytes, whatever the sizes.
- Limits that follow the counts, charged by size, can make for very long waits: up to 28,126.

## Queues: when every message is kept

`quotepress_queue_simulation [seed]` has messages of 157 and 1,100 bytes, of which none is merged. Ten of 2,000 flows
are popular, each with 200 counts against 1. Times are in average messages, for seed 1.

How far the flow that is furthest from it is from its fair share of the bytes, while all shown keep waiting, and the p50
/ p99 of the latency of the popular flows' messages when they send 80 % of their share and the others always have more:

| Others that wait | 1 | 100 | 1,990 |
|---|---|---|---|
| Round robin | 0.27 × / 7.1 / 34 | 0.25 × / 229 / 1,095 | 0.25 × / 4,285 / 20,276 |
| `WheelScheduler` | 1.00 × / 3.1 / 27 | 1.00 × / 9.9 / 58 | 1.00 × / 254 / 770 |
| `DrrScheduler`, 1 round | 1.00 × / 9.1 / 38 | 1.00 × / 304 / 646 | 1.00 × / 2,265 / 4,489 |
| `DrrScheduler`, 16 rounds | 1.00 × / 4.3 / 24 | 1.00 × / 26 / 75 | 1.00 × / 271 / 831 |
| `DrrScheduler`, 64 rounds | 1.00 × / 4.2 / 23 | 1.00 × / 14 / 56 | 1.00 × / 266 / 796 |
| `ExactDrrScheduler`, 1 round | 1.00 × / 9.0 / 37 | 1.00 × / 303 / 641 | 1.00 × / 2,252 / 4,483 |
| `ExactDrrScheduler`, 16 rounds | 1.00 × / 3.8 / 22 | 1.00 × / 27 / 76 | 1.00 × / 287 / 827 |

A market in which trades set the weights, and other flows become popular every 50,000. The p50 / p99 of the latency of
the popular flows' messages, and the p99 of the others':

| | Load 0.7 | Load 0.95 | Load 0.7 and bursts |
|---|---|---|---|
| Round robin | 2.0 / 13 / 10 | 9.3 / 285 / 24 | 293 / 3,814 / 2,216 |
| `WheelScheduler` | 1.8 / 7.3 / 24 | 2.3 / 35 / 240 | 5.0 / 2,493 / 4,302 |
| `DrrScheduler`, 16 rounds, the default | 2.0 / 11 / 12 | 7.6 / 61 / 225 | 51 / 2,475 / 3,900 |
| `ExactDrrScheduler`, 1 round | 2.0 / 11 / 12 | 8.6 / 66 / 84 | 174 / 2,300 / 3,010 |
| `ExactDrrScheduler`, 16 rounds | 1.8 / **6.1** / 17 | 3.4 / **18** / 123 | 30 / **2,249** / 3,353 |

- With one round, the two rules of DRR give nearly the same latency. With 16, the published rule has a much lower p99
  for the popular flows, except in bursts. Most flows have one message at a time here. With `DrrScheduler`, a flow
  without debt sends that at its first turn, whatever its weight. With the published rule, it has to wait until its
  quantums cover the message, which takes a popular flow fewer rounds.
- The wheel has the lowest p50 of the popular flows, but not the lowest p99.
- In bursts, a message waits for every flow at once, and the p99 of the popular flows is much the same with all of the
  weighted schedulers. The p50 is where they differ.
- The published rule also favors small messages, which are covered sooner. That is part of the gain, but not all: with
  messages of one size, the p99 of the popular flows at load 0.95 is 13 instead of 41.
- When the popular flows compete with others that always have more to send, as in the table before, the rules differ
  little.

## Warrants: many changes and few trades

`quotepress_warrant_simulation [seed]` has 10,000 warrants on 100 underlyings. When one of those moves, all its warrants
change at once, and only the latest price of each is kept. The most popular warrant has 100 trades a day, 7 % have one
or more a day, and half have none at all. These are rounded assumptions, for a market where warrants are quoted all the
time and seldom trade.

**So few trades say little about which warrant trades next.** The table has what the counts can follow instead. The p90
/ p99 of the latency, in sends, of warrants when they trade / the p99 of any warrant, with `WheelScheduler`. They are of
all that was measured with seeds 1 to 8, for which the argument is `1-8`. The p50 is 0, except with round robin at a
load of 4, where it is 239, and by the underlying, where it is 2,295:

| | Load 0.9 | Load 2 | Load 4 |
|---|---|---|---|
| Round robin, all alike | 0 / 149 / 94 | 1,133 / 2,197 / 2,146 | 3,903 / 5,030 / 5,014 |
| Its trades of the last hour | 0 / 118 / 94 | 845 / 2,569 / 2,605 | 3,992 / 6,151 / 6,180 |
| Its trades of half a day | 0 / 79 / 95 | 621 / 2,655 / 2,844 | 3,604 / 6,561 / 6,769 |
| Its trades of ten days, if it stays as popular | 0 / 0 / 126 | 33 / 1,968 / 6,310 | 1,677 / 5,936 / 15,014 |
| The same, but 40 % of those that trade are new | 0 / 94 / 119 | 1,022 / 4,470 / 4,658 | 6,253 / 10,977 / 11,234 |
| How much its underlying moves | 0 / 279 / 269 | 7,541 / 16,164 / 16,679 | 14,339 / 24,130 / 24,572 |

- **When overloaded, none of these counts makes the p99 at trades much lower than round robin does, and most make it
  higher.** Those that were not counted wait longer for those that were, and they trade too.
- The trades of ten days help the p90, if the same warrants stay popular. The others pay for it: when overloaded, their
  p99 is about three times that of round robin. Where many of the warrants that trade are newly listed, there is little
  or nothing to gain.
- Weights by the underlying do harm. Those that move most have the most changes to send, but not most of the trades.
- `DrrScheduler` has a lower p99 than the wheel when overloaded, but the same pattern.
- So let warrants take turns, and keep them apart from the books that do trade: see [two
  classes](#ordinary-books-and-quoted-ones-two-classes). Weights pay off if something is known that trades do not tell,
  such as which warrants receivers have asked for.

A common alternative is to conflate with a fixed hold-back time, alike for all. Time is divided into periods. The first
change of a warrant in a period is sent at once. Those that follow are held back, and sent as one message at its end.
What was let through is not merged any more. The same as above, with the period that is about the best for each load:

| | Load 0.9 | Load 2 | Load 4 |
|---|---|---|---|
| Fixed hold-back, period of 800, 9,000 and 17,000 sends | 0 / 457 / 337 | 4,208 / 8,022 / 7,656 | 13,167 / 16,815 / 16,656 |
| Round robin | 0 / 149 / 94 | 1,133 / 2,197 / 2,146 | 3,903 / 5,030 / 5,014 |

- **With a fixed hold-back, the p99 is three to four times that of round robin**, as a change is held back even when the
  output could take it.
- **The period has to suit the load.** With 9,000 sends at a load of 4, more is let through than can be sent, and the
  latencies grow for as long as that lasts. With 17,000 at a load of 2, the p99 is twice what it needs to be. The
  schedulers have no period: with only the latest price kept, a change is merged only if it waits because the output is
  busy.
- A hold-back limits what each flow sends without knowing what the output can take, which can be done where the two are
  far apart. The schedulers have to be where the output is.

## Ordinary books and quoted ones: two classes

`quotepress_two_class_simulation [seed [market makers]]` has 1,000 ordinary books with 30,000 changes a second, all of
which are sent, and 60,000 books of warrants, of which only the latest is. When an underlying ticks, all market makers
requote its warrants at once, but only those whose rounded price changes. A few of the 200 underlyings have most of the
warrants and of the ticks. Each of 6 market makers sends 10,000 updates a second when the market is calm and 50,000 when
it is busy.

When it is busy, the p50 / p99 of the latency of the ordinary books' messages / the longest wait of a warrant, in
milliseconds. They are of all that was measured with seeds 1 to 4, for which the argument is `1-4`:

| Messages a second | 50,000 | 100,000 | 200,000 |
|---|---|---|---|
| One round robin | 5,147 / 10,388 / 480 | 1,076 / 2,587 / 189 | 69 / 1,494 / 71 |
| One `WheelScheduler` | 5.7 / 235 / 1,616 | 0.84 / 13 / 337 | 0.15 / 2.3 / 90 |
| One `DrrScheduler` | 61 / 346 / 1,449 | 28 / 94 / 288 | 10 / 42 / 92 |
| **Two classes, 80 %** | **0.06** / **0.24** / 1,497 | **0.02** / **0.05** / 291 | **0.01** / **0.02** / 78 |
| Two classes, 50 % | 55 / 5,575 / 1,128 | 0.03 / 0.11 / 291 | 0.01 / 0.03 / 78 |

- With two classes, the ordinary books do not notice how many warrants there are or how often they are quoted, nor when
  thousands of them change at once.
- The warrants' longest wait is about the same as with one of the weighted schedulers for all.
- A share of 50 % is too little at 50,000 messages a second, as the ordinary books need 60 %.
- A warrant whose update waits when it trades is sent soon: the p99 is at most 0.12 ms, instead of 60 to 1,365 ms with
  one of the weighted schedulers for all.
- With 8 market makers, more is merged, and the warrants' longest wait is up to 19 % longer.

## Stocks, futures, options and warrants: three classes

`quotepress_class_simulation [seed [part]]` has 1,000 stocks with 30,000 changes a second and 20 futures with 5,000, all
of which are sent, and 10,000 options and 60,000 warrants, of which only the latest is. When it is busy, 25,000 options
and 300,000 warrants change in a second, many at once.

When it is busy, the p99 of the latency in milliseconds, of all that was measured with seeds 1 to 4:

| Stocks / futures / options / warrants, at messages a second | 50,000 | 100,000 | 200,000 |
|---|---|---|---|
| One round robin | 10,638 / 11,735 / 537 / 539 | 5,454 / 8,335 / 206 / 206 | 1,733 / 2,547 / 68 / 68 |
| One `WheelScheduler` | 2,774 / 2.3 / 2,003 / 2,018 | 24 / 0.39 / 410 / 413 | 3.5 / 0.09 / 96 / 98 |
| One `DrrScheduler` | 2,273 / 198 / 1,876 / 1,890 | 131 / 103 / 362 / 361 | 50 / 47 / 82 / 84 |
| Two classes, 80 % for stocks and futures | 0.49 / 0.41 / 2,031 / 2,015 | 0.05 / 0.05 / 357 / 358 | 0.02 / 0.02 / 81 / 83 |
| The same, 50 % | 7,555 / 27 / 1,196 / 1,210 | 0.16 / 0.15 / 357 / 358 | 0.03 / 0.03 / 81 / 83 |
| Two classes, 80 % for stocks, futures and options | 314 / 41 / 552 / 2,953 | 11 / 9.4 / 28 / 599 | 4.0 / 3.9 / 5.8 / 97 |
| **Three classes, 75, 15 and 10 %** | 1.8 / 0.61 / 305 / 4,000 | 0.05 / 0.05 / 29 / 576 | 0.02 / 0.02 / 8.5 / 97 |
| Three classes, 75, 20 and 5 % | 1.8 / 0.61 / 192 / 5,321 | 0.05 / 0.05 / 19 / 595 | 0.02 / 0.02 / 6.1 / 97 |

- **Stocks and futures need a class of their own**, away from what is quoted. With that, their p99 is 0.05 ms at
  100,000 messages a second, instead of 24 ms or more for the stocks with one scheduler for all.
- **A third class is for the options.** Together with the warrants, they wait as long as those do. By themselves, their
  p99 is about a tenth of that at 100,000 messages a second. The warrants pay for it, with a p99 that is 1.2 to 2 times
  as high.
- Options that are weighted together with the stocks make these wait: up to 200 times as long at 100,000 messages a
  second.
- The shares have to suit the load. At 50,000 messages a second, stocks and futures need 70 %. With 75 % the p99 of the
  stocks is higher than with 80 %, and with 50 % their queues grow.
- An option or a warrant whose update waits when it trades is sent soon with 75, 15 and 10 %: the p99 is at most 0.23 ms,
  instead of 71 to 1,942 ms with one of the weighted schedulers for all.

The simulations do not cover `OutputLimit` and `RateLimit`. A test runs all three parts together.
These are synthetic flows, not recorded ones. Try it on your own before relying on a setting.
