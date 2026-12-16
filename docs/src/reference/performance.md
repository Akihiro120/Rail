# Performance

Measured on an Apple M4 in a Release build, on 1 thread and on 5. The full results, with the raw output and how to
reproduce them, are in [BENCHMARKS.md](https://github.com/Akihiro120/Rail/blob/main/BENCHMARKS.md).

| | 1 thread | 5 threads | |
| --- | ---: | ---: | ---: |
| Move 10,000 events from one Station to another | 33.8 µs | 32.7 µs | 3.3 ns per event |
| Move 1,000,000 events in one tick | 3.65 ms | 3.73 ms | 3.7 ns per event |
| A whole tick of a two-Station network | 35 ns | 86 ns | |
| 64 independent CPU-heavy Stations | 1.10 ms | 260 µs | 4.25x |
| A game-like frame: 13 systems, 2.7 million elements | 6.68 ms | 1.90 ms | 3.5x |
| `Data::Parallel` over 1,000,000 heavy elements | 31.8 ms | 8.8 ms | 3.6x |

## What this means in practice

- **Rail itself is cheap.** Moving an event costs 3 to 4 ns, and an idle Station about 7 ns per tick. At 60 fps a
  frame is 16.6 ms, so Rail's own cost is a tiny fraction of it.
- **Independent work scales with cores.** 64 heavy Stations reached 4.02x on 4 threads. The M4 has 4 performance cores;
  past that, its efficiency cores add less, which is why the default thread count is half the hardware threads.
- **Dependent work doesn't.** Stations that depend on each other run in order on any thread count. To go faster, split
  work so more of it is independent, or use a [parallel loop](../guides/parallel-loops.md) inside the Station.
- **Very light networks prefer one thread.** Handing Stations to the pool costs a few microseconds per tick. A network
  made only of tiny Stations can be faster with `SetNumberOfWorkers(1)`; it's still well under 0.1% of a 60 fps frame
  either way.

## Running the benchmarks

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
build-release/example/Benchmark/Benchmark
build-release/example/Stress/Stress
```

`Stress` takes optional arguments: `Stress [ticks] [runs] [threads]`.
