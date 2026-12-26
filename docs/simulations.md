# Simulations

[Back to the readme](../README.md)

The simulations are of market data: the flows are instruments, and trades make them popular.

**With the same bandwidth, the traded instruments get more of their updates through, and fresher ones: up to 60 times
more in this made-up market.** Its trading is very concentrated: the traded instruments are the ten of 2,000 that have
85 % of the trades. Where trading is more spread out, they gain less: try it [with your own
market](#a-market-that-was-measured). How many of their updates were sent, instead of merged into
newer ones / the p50, p99 and p99.9 of their age at a trade, in sends, for seed 1:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 60 % / 0.0 / 18 / 24 | 4.2 % / 126 / 286 / 316 | 0.5 % / 552 / 1,089 / 1,121 | 76 % / 0.0 / 1,874 / 1,975 |
| **By count, limits 10 and 100** | 83 % / 0.0 / 5.7 / 8.4 | 56 % / 0.1 / 13 / 17 | 32 % / 4.0 / 18 / 23 | 96 % / 0.0 / 5.2 / 9.5 |
| Square root, limits 10 and 100 | 66 % / 0.0 / 13 / 17 | 19 % / 18 / 58 / 66 | 6.2 % / 42 / 105 / 120 | 83 % / 0.0 / 95 / 123 |

The schedulers conflate nothing: here the application has chosen to keep only the latest update of each flow, as with
`LatestMessages`. More updates sent is data of a higher resolution. The load is updates per send, so at a load of 4
three of four updates cannot be sent. The rest of this section has the details, and what the other flows pay.

`quotepress_simulation [seed]` compares ways of weighting, with `WheelScheduler`, over 2,000 flows, with made-up updates
and trades. Half of the updates follow the trades and half are spread evenly. Time is counted in sends, and the load is
updates per send. Each cell has, for seed 1:

1. how many of the dominant flows' updates were merged into newer ones: **lower is better**, as those are never seen by
   receivers, and at 99 % they get one update of a hundred,
2. **the p50, p99 and p99.9 of the age of the dominant flows' data**, the traded instruments: for how long receivers had
   lacked a newer update of a flow at the moment it traded. At a p99 of 5, one trade of a hundred had data that was
   older than 5 sends,
3. the longest that any flow waited.

There is no mean, as most ages are short and a few very long. The p50 shows how it is most of the time, the p99 and
p99.9 how it is when much waits.

One flow has 90 % of the trades:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 49 % / 0.9 / 7.4 / 11 / 17 | 99 % / 77 / 191 / 221 / 250 | 100 % / 531 / 1,058 / 1,090 / 1,137 | 29 % / 0.0 / 1,902 / 1,988 / 2,000 |
| **By count, limits 10 and 100** | 26 % / 0.3 / 2.4 / 3.1 / 858 | 49 % / 1.0 / 3.7 / 4.8 / 3,433 | 72 % / 1.4 / 4.6 / 5.8 / 4,936 | 8 % / 0.0 / 1.8 / 2.6 / 2,590 |
| By count, 10 buckets | 25 % / 0.2 / 2.2 / 2.9 / 1,092 | 44 % / 0.9 / 3.2 / 4.5 / 4,640 | 66 % / 1.3 / 3.7 / 5.1 / 7,972 | 7 % / 0.0 / 1.7 / 2.5 / 2,694 |
| By count, limits from a past day | 29 % / 0.4 / 3.1 / 4.5 / 1,112 | 61 % / 1.4 / 11 / 15 / 4,509 | 78 % / 1.9 / 19 / 24 / 8,037 | 14 % / 0.0 / 12 / 23 / 2,688 |
| Square root, limits 10 and 100 | 36 % / 0.5 / 3.8 / 5.7 / 164 | 90 % / 5.6 / 16 / 19 / 789 | 98 % / 15 / 37 / 44 / 1,803 | 24 % / 0.0 / 34 / 39 / 2,083 |
| Square root, 10 buckets | 35 % / 0.5 / 3.6 / 4.9 / 236 | 88 % / 4.6 / 14 / 17 / 997 | 97 % / 11 / 31 / 37 / 2,048 | 23 % / 0.0 / 27 / 35 / 2,162 |

Ten flows have 85 %:

| | Load 1.2 | Load 2 | Load 4 | Bursts |
|---|---|---|---|---|
| Plain conflation | 40 % / 0.0 / 18 / 24 / 41 | 96 % / 126 / 286 / 316 / 348 | 100 % / 552 / 1,089 / 1,121 / 1,166 | 24 % / 0.0 / 1,874 / 1,975 / 2,000 |
| **By count, limits 10 and 100** | 17 % / 0.0 / 5.7 / 8.4 / 1,457 | 44 % / 0.1 / 13 / 17 / 3,840 | 68 % / 4.0 / 18 / 23 / 5,798 | 4 % / 0.0 / 5.2 / 9.5 / 2,616 |
| By count, 10 buckets | 14 % / 0.0 / 6.9 / 20 / 2,025 | 39 % / 0.0 / 34 / 58 / 5,861 | 66 % / 2.7 / 61 / 87 / 8,838 | 3 % / 0.0 / 3.1 / 16 / 2,748 |
| By count, limits from a past day | 13 % / 0.0 / 5.6 / 12 / 2,029 | 38 % / 0.0 / 26 / 45 / 5,795 | 65 % / 2.6 / 41 / 73 / 8,869 | 3 % / 0.0 / 3.2 / 14 / 2,762 |
| Square root, limits 10 and 100 | 34 % / 0.0 / 13 / 17 / 365 | 81 % / 18 / 58 / 66 / 1,284 | 94 % / 42 / 105 / 120 / 2,056 | 17 % / 0.0 / 95 / 123 / 2,199 |
| Square root, 10 buckets | 33 % / 0.0 / 14 / 27 / 485 | 80 % / 14 / 82 / 116 / 1,545 | 94 % / 32 / 168 / 221 / 2,483 | 16 % / 0.0 / 83 / 187 / 2,293 |

Bursts are of an update for every flow, each 10,000 sends, at a load of 0.5 otherwise.

- **By count, the default, merges the least of what popular flows send.** At twice what can be sent, 39 to 49 % with
  ten buckets or limits of 10 and 100, and 80 % or more with the square root or plain conflation.
- **Their data is the freshest too.** At a load of 4, the p99 of the ten dominant flows is 18 sends with limits of 10
  and 100, 105 to 168 with the square root, and 1,089 with plain conflation.
- **The others pay for it when overloaded.** They wait for thousands of sends. At a load of 4, the p99 of all trades is
  3,000 to 4,000 with ten buckets or limits of 10 and 100, against less than 1,100 with plain conflation.
- Set `exponent` to 0.5 if the oldest data of all flows matters more than the popular flows. At loads of 2 and 4, the
  p99 of all trades is then much lower than by count: about a third of it at a load of 4.
- Ten buckets merge somewhat less of the dominant flows' updates than limits of 10 and 100. With the limits, the longest
  waits are shorter, and when ten flows dominate and it is overloaded, so is their p99: 18 instead of 61 at a load of 4.
- When all flows trade alike there is nothing to gain. Limits that follow the counts then make for longer waits, up to
  8,356 sends.
- At the opening, history spares the dominant flow: 65 % of its updates are merged, instead of 86 %, and the p99 of its
  age is 3.6 instead of 16. History that points at the wrong flow is worse than none (96 % and 199).

Updates of different sizes, every other flow's seven times as large as those of the rest, at four times what can be
sent. How many of the dominant flows' updates were merged / the p50, p99 and p99.9 of their age, in sends of an average
update:

| | One flow, large updates | One flow, small updates | Ten flows, first large | Ten flows, first small |
|---|---|---|---|---|
| Plain conflation | 100 % / 284 / 574 / 602 | 100 % / 1,011 / 2,049 / 2,101 | 99 % / 483 / 960 / 1,005 | 100 % / 617 / 1,249 / 1,296 |
| Charged by update | 69 % / 1.7 / 4.6 / 6.0 | 72 % / 1.0 / 6.1 / 8.3 | 66 % / 3.1 / 72 / 104 | 67 % / 2.7 / 72 / 114 |
| Charged by the square root of the size | 70 % / 1.7 / 4.8 / 6.3 | 62 % / 0.6 / 4.5 / 6.7 | 60 % / 2.1 / 62 / 116 | 58 % / 1.3 / 64 / 116 |
| Charged by size | 71 % / 1.8 / 5.0 / 6.2 | 54 % / 0.4 / 3.7 / 5.3 | 55 % / 1.5 / 80 / 148 | 51 % / 0.6 / 91 / 166 |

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

## Queues: when every message is kept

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

## Warrants: many changes and few trades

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

## Ordinary books and quoted ones: two classes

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
