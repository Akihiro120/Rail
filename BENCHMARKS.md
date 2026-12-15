# Rail benchmarks

How fast Rail moves events, schedules stations and splits work across threads, measured with `example/Benchmark` and
`example/Parallel`.

## At a glance

| | |
| --- | ---: |
| Moving an event from a producer to a consumer | **4.9 ns** per event |
| Passing an event through a station in a pipeline | **4.4 ns** per event |
| A whole tick of a two-station network with one event | **83 ns** |
| Running a station that has its own stage | **16 ns** per tick |
| 8 independent CPU-heavy stations on 5 threads | **3.1x** faster than on 1 thread |
| Independent pipelines in `example/Parallel` | **3.85x of the best possible 4.0x** on 5 threads |
| `Data::Parallel` over 20,000 heavy elements on 5 threads | **3.2x** faster than a plain `for` loop |

Every scenario consumed exactly the same values on every run, on 1 thread and on 5. Threading changes how long a tick
takes, never what it computes.

## How these were measured

- **Machine:** Apple M4 (4 performance and 6 efficiency cores, 16 GB), macOS
- **Compiler:** Apple Clang 21, CMake Release build (`-O3 -DNDEBUG`)
- **Date:** 2026-12-14
- **Method:** each scenario builds a fresh network, ticks it 100 times to warm up, then times 2,000 ticks (500 for the
  parallel loops). That is repeated 5 times, and the **median** time per tick is reported.
- **Threads:** every scenario runs twice: on **1 thread**, and on **5 threads** (the thread calling `Tick` plus 4
  workers, Rail's default on this machine).

Numbers depend on the machine and on what else is running, so compare runs taken on the same machine.

## Moving events

One station per stage, so both columns run on the thread calling `Tick`. This is the cost of Rail itself.

| Scenario | Events per tick | 1 thread | 5 threads | Per event |
| --- | ---: | ---: | ---: | ---: |
| 1 producer → 1 consumer | 1 | 83 ns | 86 ns | 86 ns |
| 1 producer → 1 consumer | 100 | 574 ns | 581 ns | 5.8 ns |
| 1 producer → 1 consumer | 10,000 | 49.1 µs | 49.2 µs | **4.9 ns** |
| source → 8 relays → sink | 9,000 | 40.9 µs | 39.6 µs | **4.4 ns** |
| deferred to the next tick (`RAIL_WRITE_DEFER`) | 1,000 | 5.09 µs | 5.15 µs | 5.2 ns |
| 1 KiB move-only payloads | 1,000 | 84.8 µs | 86.9 µs | 86.9 ns |

At 4.9 ns per event, one thread moves about **200 million events a second**. Payloads cost more because each event owns
a heap buffer; that is the cost of allocating and freeing it, not of Rail.

## Running stations in parallel

Stations that share no event types run at the same time.

| Scenario | 1 thread | 5 threads | Speedup |
| --- | ---: | ---: | ---: |
| 8 independent stations doing CPU work | 173.8 µs | 56.4 µs | **3.08x** |

`example/Parallel` runs three layouts with real work in every station and compares the result with the best the thread
count allows (8 equal stations on 5 threads take 2 rounds, so at best 4.0x):

| Layout | Parallelism | Best possible | Correct |
| --- | ---: | ---: | --- |
| 8 independent pipelines | **3.85x** | 4.0x | yes |
| 1 source → 8 observers | **3.91x** | 4.0x | yes |
| chain of 8 dependent workers | 1.00x | 1.0x | yes, stayed in order |

The chain staying at 1.00x is the point: those workers depend on each other, and Rail never overlaps them.

## Parallel loops

One station loops over its own elements with `Data::Parallel`, or over its events with `ParallelObserve` and
`ParallelDispatch`. The plain loop is a `std::vector` updated in a `for` loop, for comparison. Light elements cost about
1.7 ns each, heavy ones about 39 ns.

| Scenario | Elements | 1 thread | 5 threads | Speedup |
| --- | ---: | ---: | ---: | ---: |
| plain `for` loop, light | 100,000 | 171.9 µs | 171.3 µs | 1.00x |
| `Data::Parallel`, light | 100,000 | 173.5 µs | 61.0 µs | **2.84x** |
| `Data::Parallel`, light, chunk size 4,096 | 100,000 | 178.9 µs | 53.3 µs | **3.35x** |
| plain `for` loop, heavy | 20,000 | 846.7 µs | 774.0 µs | 1.09x |
| `Data::Parallel`, heavy | 20,000 | 810.2 µs | 252.6 µs | **3.21x** |
| `ParallelObserve`, heavy | 20,000 events | 939.1 µs | 362.6 µs | **2.59x** |
| `ParallelDispatch`, heavy | 20,000 events | 969.0 µs | 392.9 µs | **2.47x** |
| `Data::Parallel`, small | 64 | 175.9 ns | 175.4 ns | 1.00x |

- On one thread a parallel loop costs the same as a plain `for` loop, so writing the loop with `Data::Parallel` is free
  even when nothing runs in parallel.
- A loop that fits in one chunk runs directly on the calling thread, so small loops never pay for the thread pool.
- Bigger chunks help cheap elements: 4,096 elements per chunk gave 3.35x, against 2.84x with the default.

## Compared with single-threaded Rail

The same scenarios on the same machine, before Rail had a thread pool (2026-12-11, best of 5 runs rather than median):

| Scenario | Before | Now, 1 thread | |
| --- | ---: | ---: | ---: |
| 1 producer → 1 consumer, 10,000 events | 22.0 ns per event | 4.9 ns per event | **4.5x faster** |
| source → 8 relays → sink | 31.5 ns per event | 4.4 ns per event | **7.2x faster** |
| deferred, 1,000 events | 22.4 ns per event | 5.1 ns per event | **4.4x faster** |
| 1 producer → 16 observers | 28.5 ns per event | 15.0 ns per event | **1.9x faster** |
| 1 producer → 1 consumer, 1 event | 261 ns per tick | 83 ns per tick | **3.1x faster** |
| 1 KiB payloads | 85.1 ns per event | 84.8 ns per event | same (allocation bound) |
| 64 empty stations sharing a stage | 3.9 ns per station | 19.0 ns per station | 4.9x slower |

Empty stations cost more now because every station goes through the scheduler. It is 19 ns per station per tick, so
64 stations still take about 1.2 µs.

## When threads don't help

Handing a stage to the thread pool costs a few microseconds, mostly waking the workers. A stage of very light stations
is faster on one thread:

| Scenario | 1 thread | 5 threads |
| --- | ---: | ---: |
| 1 producer → 16 observers, 1,000 events | 15.0 µs | 24.6 µs |
| 64 empty stations sharing a stage | 1.21 µs | 10.62 µs |

Stages with a single station, and loops that fit in one chunk, already skip the pool. For a network made only of light
stations, `network.SetNumberOfWorkers(1)` runs everything on the calling thread.

## Reproduce

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target RailExample_Benchmark RailExample_Parallel
build-release/example/Benchmark/Benchmark [ticks] [runs] [threads]
build-release/example/Parallel/Parallel
```

Build in Release: Debug builds keep every `RAIL_ASSERT` and turn optimisation off.

<details>
<summary>Raw output of <code>example/Benchmark</code></summary>

```
Rail benchmark
==============
2000 ticks per run after 100 warm-up ticks, median of 5 runs
Each scenario runs on 1 thread, then on 5 threads (the thread calling Tick + 4 workers), out of 10
hardware threads. Times are per tick.
  speedup    1 thread time / 5 thread time; below 1.0x, threading costs more than it saves
  per event  5 thread time / events per tick
  spread     (slowest - fastest) / median across runs; above ~10% the numbers are noisy
  check      every run consumed exactly the same values, on any number of threads

scenario                                  events    1 thread   5 threads  speedup   per event  spread  check
------------------------------------------------------------------------------------------------------------
throughput: 1 event                            1     83.4 ns     86.1 ns    0.97x     86.1 ns      6%     ok
  1 producer -> 1 consumer; one station per stage, so both run on the ticking thread
throughput: 100 events                       100    574.1 ns    581.2 ns    0.99x      5.8 ns      6%     ok
  1 producer -> 1 consumer; one station per stage, so both run on the ticking thread
throughput: 10000 events                   10000    49.10 us    49.21 us    1.00x      4.9 ns      5%     ok
  1 producer -> 1 consumer; one station per stage, so both run on the ticking thread
fan-out: 16 observers                       1000    14.99 us    24.61 us    0.61x     24.6 ns      5%     ok
  1 producer -> 16 observers that only read, so the observers share one stage
pipeline: 8 relays                          9000    40.91 us    39.61 us    1.03x      4.4 ns     10%     ok
  source -> 8 relays -> sink, each depending on the one before; no parallelism possible
deferred: 1,000 events                      1000     5.09 us     5.15 us    0.99x      5.2 ns     12%     ok
  RAIL_WRITE_DEFER producer -> consumer; the consumer sees each tick's events on the next tick
payload: 1 KiB events                       1000    84.75 us    86.89 us    0.98x     86.9 ns     10%     ok
  1,000 events each owning a heap buffer, moved through the network
heavy: 8 independent stations                  0   173.83 us    56.35 us    3.08x           -     13%     ok
  8 stations doing CPU work and sharing nothing; should speed up with more threads
idle: 64 stations, 1 stage                     0     1.21 us    10.62 us    0.11x           -     16%     ok
  empty stations sharing nothing: one stage, handed to the thread pool
idle: 64 stations, 64 stages                   0     1.01 us     1.00 us    1.01x           -     27%     ok
  empty stations that all modify the same event: one stage each, run on the ticking thread

Overhead per idle station per tick:
  sharing one stage   19.0 ns on 1 thread, 165.9 ns on 5 threads
  one stage each      15.8 ns on 1 thread, 15.7 ns on 5 threads

Parallel loops (500 ticks per run). One station loops over its elements; compare the 1 thread column
with the plain loop to see the cost of the loop itself, and the speedup to see what the workers add.
Light elements cost a few ns, heavy ones tens of ns.

scenario                                  events    1 thread   5 threads  speedup   per event  spread  check
------------------------------------------------------------------------------------------------------------
plain loop: 100000 light                  100000   171.89 us   171.34 us    1.00x      1.7 ns      3%     ok
  a std::vector updated in a for loop, no parallel loop; the baseline
Data::Parallel: 100000 light              100000   173.54 us    61.02 us    2.84x      0.6 ns      7%     ok
  the same work with Data::Parallel and the default chunk size
plain loop: 20000 heavy                    20000   846.71 us   773.98 us    1.09x     38.7 ns     10%     ok
  a std::vector updated in a for loop; the baseline
Data::Parallel: 20000 heavy                20000   810.24 us   252.59 us    3.21x     12.6 ns     12%     ok
  the same work with Data::Parallel; this is where the workers should pay off
Data::Parallel: 64 light                      64    175.9 ns    175.4 ns    1.00x      2.7 ns      4%     ok
  fits in one chunk, so it runs inline; shows the cost of a loop too small to split
Data::Parallel: 100000 light, chunk 16    100000   174.89 us    60.46 us    2.89x      0.6 ns      6%     ok
  the light loop with a fixed chunk size; too small and handing out chunks dominates
Data::Parallel: 100000 light, chunk 256   100000   181.62 us    63.14 us    2.88x      0.6 ns      9%     ok
  the light loop with a fixed chunk size; too small and handing out chunks dominates
Data::Parallel: 100000 light, chunk 4096  100000   178.93 us    53.33 us    3.35x      0.5 ns      8%     ok
  the light loop with a fixed chunk size; too small and handing out chunks dominates
ParallelObserve: 20000 heavy events        20000   939.13 us   362.61 us    2.59x     18.1 ns      9%     ok
  a producer, then a reader that does heavy work per event with ParallelObserve
ParallelDispatch: 20000 heavy events       20000   969.04 us   392.90 us    2.47x     19.6 ns     10%     ok
  a producer, a modifier changing every event with ParallelDispatch, then a consumer

All scenarios consumed the same values on every run and thread count.
```

</details>

<details>
<summary>Raw output of <code>example/Parallel</code></summary>

```
[1/3] independent: 8 pipelines
  Layout       8 x (source -> worker -> sink), each pipeline with its own event types (24 stations)
  Expected     nothing is shared, so the pipelines run side by side
  Time         953.94 us per tick, of which 3.67 ms was spent inside stations
  Threads      5 of 5 used, including the thread calling Tick
  Parallelism  3.85x, best possible 4.0x (8 heavy stations on 5 threads take 2 rounds)
  Overlapped?  yes, as much as these threads allow
  Correctness  PASS, checksum 0x116cbafbd51c8146 matches the plain loop

[2/3] fan-out: 1 source -> 8 observers
  Layout       1 source writes, then 8 observers only read the same events (9 stations)
  Expected     readers never conflict, so the observers run side by side
  Time         934.94 us per tick, of which 3.66 ms was spent inside stations
  Threads      5 of 5 used, including the thread calling Tick
  Parallelism  3.91x, best possible 4.0x (8 heavy stations on 5 threads take 2 rounds)
  Overlapped?  yes, as much as these threads allow
  Correctness  PASS, checksum 0x67fa6c4b2dd85fb0 matches the plain loop

[3/3] chain: 8 dependent workers
  Layout       source -> worker 1 -> ... -> worker 8 -> sink, each reading the one before (10 stations)
  Expected     every worker needs the previous one's output, so they must run one at a time
  Time         3.62 ms per tick, of which 3.62 ms was spent inside stations
  Threads      1 of 5 used, including the thread calling Tick
  Parallelism  1.00x, best possible 1.0x (the workers depend on each other)
  Overlapped?  no, the workers stayed in order, as required
  Correctness  PASS, checksum 0x5db6a070805ca86c matches the plain loop

Summary
=======
  5 threads
  layout                                parallelism     best  threads   correctness
  independent: 8 pipelines                    3.85x     4.0x      5/5          PASS
  fan-out: 1 source -> 8 observers            3.91x     4.0x      5/5          PASS
  chain: 8 dependent workers                  1.00x     1.0x      1/5          PASS

All layouts produced correct results.
```

</details>
