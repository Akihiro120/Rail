<div align="center">

# 📊 Rail benchmarks

**How fast Rail moves events, schedules stations and splits work across threads.**

Measured with [`example/Benchmark`](example/Benchmark), [`example/Parallel`](example/Parallel) and
[`example/Stress`](example/Stress).

</div>

---

## ⚡ At a glance

| | |
| :--- | ---: |
| 🚀 Moving an event from one station to another | **3.3 ns** · about 300 million a second on one thread |
| 📦 Moving **1,000,000** events in one tick | **3.7 ms** |
| ⏱️ A whole tick of a two-station network | **35 ns** |
| 🧵 64 independent CPU-heavy stations, 5 threads | **4.25x** faster than 1 thread |
| 🎮 A game-like frame of 13 systems, 5 threads | **3.5x** faster · 6.7 ms → **1.9 ms** |
| 🔀 Independent pipelines in `example/Parallel` | **3.83x** of the best possible **4.0x** |
| 🔁 `Data::Parallel` over 1,000,000 heavy elements | **3.6x** faster than a plain `for` loop |

> [!NOTE]
> ✅ **Every scenario produced exactly the same results on every run, at every thread count.** Threading changes how
> long a tick takes, never what it computes.

---

## 🧪 How these were measured

| | |
| :--- | :--- |
| **Machine** | Apple M4: 4 performance and 6 efficiency cores, 16 GB, macOS |
| **Compiler** | Apple Clang 21, CMake Release build (`-O3 -DNDEBUG`) |
| **Date** | 2026-12-16 |
| **Method** | build a fresh network, warm it up, time a fixed number of ticks (2,000 for the benchmark, 500 for its loops, 50 for the stress test), repeat 5 times and report the **median** |
| **Threads** | every scenario runs on **1 thread** (no parallelism at all) and on **5 threads** (the thread calling `Tick` plus 4 workers, Rail's default here) |

Numbers depend on the machine and on what else is running, so compare runs from the same machine. Rows whose runs
varied by more than about 20% are marked *noisy*.

---

## 🚀 Moving events

Stations that depend on each other run one after the other, so this is the cost of Rail itself.

| Scenario | Events per tick | 1 thread | 5 threads | Per event |
| :--- | ---: | ---: | ---: | ---: |
| 1 producer → 1 consumer | 1 | 35 ns *(noisy)* | 86 ns | – |
| 1 producer → 1 consumer | 100 | 523 ns | 527 ns | 5.3 ns |
| 1 producer → 1 consumer | 10,000 | 33.8 µs | 32.7 µs | **3.3 ns** |
| 1 producer → 1 consumer | **1,000,000** | 3.65 ms | 3.73 ms | **3.7 ns** |
| source → 8 relays → sink | 9,000 | 27.3 µs | 28.9 µs | **3.2 ns** |
| deferred to the next tick (`RAIL_WRITE_DEFER`) | 1,000 | 3.79 µs | 4.42 µs *(noisy)* | 3.8 ns |
| 1 KiB move-only payloads | 1,000 | 60.8 µs | 59.1 µs | 59 ns |

💡 The cost per event stays between 3 and 4 ns from 10,000 events to a million, so Rail doesn't slow down as the event
count grows. Payloads cost more because each event owns a heap buffer: that's the allocator, not Rail.

---

## 🧵 Running stations in parallel

Stations that share no event types, or only read the same ones, run at the same time.

| Scenario | 1 thread | 5 threads | Speedup |
| :--- | ---: | ---: | ---: |
| 8 independent stations doing CPU work | 128.5 µs | 43.6 µs | **2.95x** |
| 64 independent stations, about 20 µs each | 1.10 ms | 260 µs | **4.25x** |
| 16 independent pipelines of 4 stations, 10,000 heavy events each | 10.20 ms | 3.87 ms | **2.64x** |
| 1 producer → 64 observers, 10,000 events | 501 µs | 198 µs | **2.52x** *(noisy)* |

`example/Parallel` puts real work in every station and compares the result with the best the thread count allows
(8 equal stations on 5 threads take 2 rounds, so at best 4.0x):

| Layout | Parallelism | Best possible | Correct |
| :--- | ---: | ---: | :---: |
| 8 independent pipelines | **3.83x** | 4.0x | ✅ |
| 1 source → 8 observers | **3.81x** | 4.0x | ✅ |
| chain of 8 dependent workers | 1.00x | 1.0x | ✅ stayed in order |

🔒 The chain staying at 1.00x is the point: those workers depend on each other, and Rail never overlaps them.

---

## 🎮 A game frame

`example/Stress` builds a network shaped like a game's frame. Input and rendering stay on the main thread;
everything between runs on the pool, and each system splits its own work with `Data::Parallel`.

```mermaid
flowchart LR
    I["🎮 Input<br/><sub>main thread</sub>"] --> P["⚙️ Physics<br/><sub>500,000 bodies</sub>"]
    I --> A["🧠 8 × AI<br/><sub>25,000 heavy agents each</sub>"]
    PA["✨ Particles<br/><sub>2,000,000</sub>"]
    AU["🔊 Audio<br/><sub>one heavy station</sub>"]
    P --> R["🖼️ Renderer<br/><sub>main thread</sub>"]
    PA --> R
    AU --> R
```

| Threads | 1 | 2 | 3 | 4 | 5 | 6 | 8 | 10 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Time per frame | 8.02 ms | 4.07 ms | 2.98 ms | 2.44 ms | 2.10 ms | **1.94 ms** | 2.16 ms | 2.06 ms |
| Speedup | 1.00x | 1.97x | 2.69x | 3.29x | 3.82x | **4.13x** | 3.71x | 3.89x |

🎯 On one thread this frame runs at about 125 fps. On 5 threads it runs at about **500 fps**, leaving most of a 60 fps
frame free for rendering.

---

## 🔁 Parallel loops

One station loops over its own elements with `Data::Parallel`, or over its events with `ParallelObserve` and
`ParallelDispatch`. The plain loop is a `std::vector` updated in a `for` loop, for comparison. Light elements cost
about 1.2 ns each, heavy ones about 28 ns.

| Scenario | Elements | 1 thread | 5 threads | Speedup |
| :--- | ---: | ---: | ---: | ---: |
| plain `for` loop, light | 100,000 | 115.8 µs | 117.8 µs | 0.98x |
| `Data::Parallel`, light | 100,000 | 120.4 µs | 40.9 µs | **2.95x** |
| `Data::Parallel`, light, chunk size 4,096 | 100,000 | 125.7 µs | 38.0 µs | **3.31x** |
| plain `for` loop, heavy | 20,000 | 566.2 µs | 541.3 µs | 1.05x |
| `Data::Parallel`, heavy | 20,000 | 581.5 µs | 175.3 µs | **3.32x** |
| `ParallelObserve`, heavy | 20,000 events | 645.9 µs | 275.8 µs | **2.34x** |
| `ParallelDispatch`, heavy | 20,000 events | 661.2 µs | 299.6 µs | **2.21x** |
| `Data::Parallel`, small | 64 | 103 ns | 163 ns *(noisy)* | – |

And at stress-test sizes:

| Scenario | Elements | 1 thread | 5 threads | Speedup |
| :--- | ---: | ---: | ---: | ---: |
| plain `for` loop, heavy | 1,000,000 | 28.64 ms | 30.68 ms | 0.93x |
| `Data::Parallel`, heavy | **1,000,000** | 31.79 ms | 8.77 ms | **3.62x** |
| `ParallelObserve`, heavy | 200,000 events | 7.43 ms | 2.78 ms | **2.68x** |
| `ParallelDispatch`, heavy | 200,000 events | 7.62 ms | 3.00 ms | **2.54x** |
| plain `for` loop, light | 4,000,000 | 816 µs | 842 µs | 0.97x |
| `Data::Parallel`, light | 4,000,000 | 782 µs | 441 µs | **1.77x** |

- 🆓 On one thread a parallel loop costs about the same as a plain `for` loop, so writing a loop with `Data::Parallel`
  is free even when nothing runs in parallel.
- 🪶 A loop that fits in one chunk runs straight on the calling thread, so small loops never pay for the thread pool.
- 📏 Bigger chunks help cheap elements: 4,096 per chunk gave 3.31x, against 2.95x with the default.
- 🧱 4,000,000 light elements is 32 MB touched in under a millisecond. That's limited by memory bandwidth, not by the
  CPU, so more threads can only help so much.
- 📨 `ParallelObserve` and `ParallelDispatch` scale less than `Data::Parallel` because their producer emits all the
  events on one thread first.

---

## 📈 Thread scaling

The stress test reruns three scenarios at every thread count:

| Threads | 1 | 2 | 3 | 4 | 5 | 6 | 8 | 10 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 🎮 game frame: 13 systems | 1.00x | 1.97x | 2.69x | 3.29x | 3.82x | **4.13x** | 3.71x | 3.89x |
| 🔀 pipelines: 16 × 4 stations | 1.00x | 1.63x | 2.07x | 2.59x | **3.00x** | 2.83x | 3.10x | 3.17x |
| 🏋️ heavy: 64 independent stations | 1.00x | 2.04x | 3.04x | **4.02x** | 4.70x | 5.66x | **6.58x** | 5.99x |

Up to 4 threads Rail scales almost perfectly: 64 heavy stations reach **4.02x on 4 threads**. Past that, the M4 only has
4 performance cores; the other 6 are efficiency cores that run this work at roughly half the speed, so each extra
thread adds less. That's why Rail's default is half the hardware threads.

---

## 🐢 When threads don't help

Handing stations to the thread pool costs a few microseconds. A network made only of very light stations is faster on
one thread:

| Scenario | 1 thread | 5 threads |
| :--- | ---: | ---: |
| 1 producer → 16 observers, 1,000 events | 10.2 µs | 13.8 µs *(noisy)* |
| 64 empty stations sharing nothing | 0.45 µs | 8.74 µs |
| 256 empty stations sharing nothing | 1.72 µs | 12.79 µs |
| 64 empty stations that each depend on the one before | 2.00 µs | 4.06 µs *(noisy)* |

An empty station costs about **7 ns** per tick on one thread. For a network made only of light stations,
`network.SetNumberOfWorkers(1)` runs everything on the calling thread. Even the slowest case here is under 0.1% of a
60 fps frame.

---

## 🕰️ Compared with single-threaded Rail

The same scenarios on the same machine, before Rail had a thread pool (2026-12-11, best of 5 runs rather than median):

| Scenario | Before | Now, 1 thread | |
| :--- | ---: | ---: | ---: |
| 1 producer → 1 consumer, 10,000 events | 22.0 ns per event | 3.3 ns per event | 🚀 **6.7x faster** |
| source → 8 relays → sink | 31.5 ns per event | 3.2 ns per event | 🚀 **9.8x faster** |
| deferred, 1,000 events | 22.4 ns per event | 3.8 ns per event | 🚀 **5.9x faster** |
| 1 producer → 16 observers | 28.5 ns per event | 10.2 ns per event | 🚀 **2.8x faster** |
| 1 producer → 1 consumer, 1 event | 261 ns per tick | 35 ns per tick | 🚀 **7.5x faster** |
| 1 KiB payloads | 85.1 ns per event | 60.8 ns per event | **1.4x faster** |
| 64 empty stations sharing nothing | 3.9 ns per station | 7.0 ns per station | 1.8x slower |

Empty stations cost a little more now because every station goes through the dependency graph. At 7 ns per station
per tick, 64 stations still take under half a microsecond.

---

## 🔧 Reproduce

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target RailExample_Benchmark RailExample_Parallel RailExample_Stress
build-release/example/Benchmark/Benchmark [ticks] [runs] [threads]
build-release/example/Parallel/Parallel
build-release/example/Stress/Stress [ticks] [runs] [threads]
```

> [!TIP]
> Build in **Release**: Debug builds keep every `RAIL_ASSERT` and turn optimisation off. The stress test takes about a
> minute and a half.

<details>
<summary>📄 Raw output of <code>example/Benchmark</code></summary>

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
throughput: 1 event                            1     35.3 ns     86.0 ns    0.41x     86.0 ns     67%     ok
  1 producer -> 1 consumer; one station per stage, so both run on the ticking thread
throughput: 100 events                       100    523.2 ns    527.2 ns    0.99x      5.3 ns      7%     ok
  1 producer -> 1 consumer; one station per stage, so both run on the ticking thread
throughput: 10000 events                   10000    33.76 us    32.73 us    1.03x      3.3 ns     20%     ok
  1 producer -> 1 consumer; one station per stage, so both run on the ticking thread
fan-out: 16 observers                       1000    10.16 us    13.76 us    0.74x     13.8 ns     76%     ok
  1 producer -> 16 observers that only read, so the observers share one stage
pipeline: 8 relays                          9000    27.26 us    28.89 us    0.94x      3.2 ns     10%     ok
  source -> 8 relays -> sink, each depending on the one before; no parallelism possible
deferred: 1,000 events                      1000     3.79 us     4.42 us    0.86x      4.4 ns     29%     ok
  RAIL_WRITE_DEFER producer -> consumer; the consumer sees each tick's events on the next tick
payload: 1 KiB events                       1000    60.82 us    59.09 us    1.03x     59.1 ns     10%     ok
  1,000 events each owning a heap buffer, moved through the network
heavy: 8 independent stations                  0   128.50 us    43.55 us    2.95x           -      8%     ok
  8 stations doing CPU work and sharing nothing; should speed up with more threads
idle: 64 stations, 1 stage                     0    446.1 ns     8.74 us    0.05x           -     16%     ok
  empty stations sharing nothing: one stage, handed to the thread pool
idle: 64 stations, 64 stages                   0     2.00 us     4.06 us    0.49x           -    103%     ok
  empty stations that all modify the same event: one stage each, run on the ticking thread

Overhead per idle station per tick:
  sharing one stage   7.0 ns on 1 thread, 136.6 ns on 5 threads
  one stage each      31.2 ns on 1 thread, 63.4 ns on 5 threads

Parallel loops (500 ticks per run). One station loops over its elements; compare the 1 thread column
with the plain loop to see the cost of the loop itself, and the speedup to see what the workers add.
Light elements cost a few ns, heavy ones tens of ns.

scenario                                  events    1 thread   5 threads  speedup   per event  spread  check
------------------------------------------------------------------------------------------------------------
plain loop: 100000 light                  100000   115.76 us   117.82 us    0.98x      1.2 ns      9%     ok
  a std::vector updated in a for loop, no parallel loop; the baseline
Data::Parallel: 100000 light              100000   120.41 us    40.87 us    2.95x      0.4 ns     10%     ok
  the same work with Data::Parallel and the default chunk size
plain loop: 20000 heavy                    20000   566.18 us   541.27 us    1.05x     27.1 ns      9%     ok
  a std::vector updated in a for loop; the baseline
Data::Parallel: 20000 heavy                20000   581.51 us   175.30 us    3.32x      8.8 ns     11%     ok
  the same work with Data::Parallel; this is where the workers should pay off
Data::Parallel: 64 light                      64    103.2 ns    163.0 ns    0.63x      2.5 ns     37%     ok
  fits in one chunk, so it runs inline; shows the cost of a loop too small to split
Data::Parallel: 100000 light, chunk 16    100000   115.83 us    38.18 us    3.03x      0.4 ns     29%     ok
  the light loop with a fixed chunk size; too small and handing out chunks dominates
Data::Parallel: 100000 light, chunk 256   100000   116.76 us    39.77 us    2.94x      0.4 ns     17%     ok
  the light loop with a fixed chunk size; too small and handing out chunks dominates
Data::Parallel: 100000 light, chunk 4096  100000   125.72 us    37.97 us    3.31x      0.4 ns      3%     ok
  the light loop with a fixed chunk size; too small and handing out chunks dominates
ParallelObserve: 20000 heavy events        20000   645.93 us   275.79 us    2.34x     13.8 ns      6%     ok
  a producer, then a reader that does heavy work per event with ParallelObserve
ParallelDispatch: 20000 heavy events       20000   661.15 us   299.62 us    2.21x     15.0 ns      9%     ok
  a producer, a modifier changing every event with ParallelDispatch, then a consumer

All scenarios consumed the same values on every run and thread count.
```

</details>

<details>
<summary>📄 Raw output of <code>example/Stress</code></summary>

```
Rail stress test
================
50 ticks per run after 5 warm-up ticks, median of 5 runs
Each scenario runs on 1 thread, then on 5 threads (the thread calling Tick + 4 workers), out of 10
hardware threads. Times are per tick.
  items      events or elements handled per tick
  speedup    1 thread time / 5 thread time
  per item   5 thread time / items per tick
  spread     (slowest - fastest) / median across runs; above ~10% the numbers are noisy
  check      every run consumed exactly the same values, on any number of threads

scenario                                        items    1 thread   5 threads  speedup   per item  spread  check
----------------------------------------------------------------------------------------------------------------
throughput: 1,000,000 events                  1000000     3.65 ms     3.73 ms    0.98x     3.7 ns     11%     ok
  1 producer -> 1 consumer; one after the other, so this is the raw cost of moving events
fan-out: 64 observers x 10,000 events          640000   500.74 us   198.33 us    2.52x     0.3 ns     31%     ok
  1 producer -> 64 observers that only read, so all 64 run side by side
pipelines: 16 x 4 stations, 10,000 events      320000    10.20 ms     3.87 ms    2.64x    12.1 ns      8%     ok
  16 independent source -> relay -> relay -> sink pipelines, heavy work per event in the relays
heavy: 64 independent stations                      0     1.10 ms   259.68 us    4.25x          -      5%     ok
  64 stations of about 20 us of CPU work each, sharing nothing
idle: 256 stations                                  0     1.72 us    12.79 us    0.13x          -     23%     ok
  empty stations sharing nothing; the cost of scheduling a wide network
game frame: 13 systems                        2700000     6.68 ms     1.90 ms    3.52x     0.7 ns     23%     ok
  input -> physics (500k bodies), particles (2M), 8 AI (25k heavy agents each), audio -> renderer
plain loop: 4,000,000 light                   4000000   815.93 us   841.70 us    0.97x     0.2 ns     17%     ok
  a std::vector updated in a for loop, no parallel loop; the baseline
Data::Parallel: 4,000,000 light               4000000   781.93 us   440.70 us    1.77x     0.1 ns     11%     ok
  the same work with Data::Parallel; bound by memory bandwidth more than by the CPU
plain loop: 1,000,000 heavy                   1000000    28.64 ms    30.68 ms    0.93x    30.7 ns      7%     ok
  a std::vector updated in a for loop; the baseline
Data::Parallel: 1,000,000 heavy               1000000    31.79 ms     8.77 ms    3.62x     8.8 ns     10%     ok
  the same work with Data::Parallel
ParallelObserve: 200,000 heavy events          200000     7.43 ms     2.78 ms    2.68x    13.9 ns      6%     ok
  a producer, then a reader doing heavy work per event with ParallelObserve
ParallelDispatch: 200,000 heavy events         200000     7.62 ms     3.00 ms    2.54x    15.0 ns      7%     ok
  a producer, a modifier changing every event with ParallelDispatch, then a consumer

Scaling: time per tick at every thread count, and the speedup over 1 thread

threads                                  1         2         3         4         5         6         7         8         9        10
------------------------------------------------------------------------------------------------------------------------------------
game frame: 13 systems             8.02 ms   4.07 ms   2.98 ms   2.44 ms   2.10 ms   1.94 ms   2.36 ms   2.16 ms   2.11 ms   2.06 ms
                                     1.00x     1.97x     2.69x     3.29x     3.82x     4.13x     3.40x     3.71x     3.80x     3.89x
pipelines: 16 x 4 stations        12.13 ms   7.46 ms   5.87 ms   4.69 ms   4.04 ms   4.28 ms   4.49 ms   3.91 ms   3.97 ms   3.83 ms
                                     1.00x     1.63x     2.07x     2.59x     3.00x     2.83x     2.70x     3.10x     3.05x     3.17x
heavy: 64 independent stations     1.50 ms 732.30 us 492.83 us 372.47 us 318.51 us 264.76 us 261.24 us 227.51 us 232.79 us 249.75 us
                                     1.00x     2.04x     3.04x     4.02x     4.70x     5.66x     5.73x     6.58x     6.43x     5.99x

All scenarios consumed the same values on every run and thread count.
```

</details>

<details>
<summary>📄 Raw output of <code>example/Parallel</code> (summary)</summary>

```
Summary
=======
  5 threads
  layout                                parallelism     best  threads   correctness
  independent: 8 pipelines                    3.83x     4.0x      5/5          PASS
  fan-out: 1 source -> 8 observers            3.81x     4.0x      5/5          PASS
  chain: 8 dependent workers                  1.00x     1.0x      1/5          PASS

All layouts produced correct results.
```

</details>
