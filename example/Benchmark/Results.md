# Benchmark results

Results from `example/Benchmark`, built in Release. Each scenario builds a fresh network, ticks it 100 times to warm up, then times 2000 ticks; this is repeated 5 times and the best and median time per tick are reported.

To reproduce:

```
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target RailExample_Benchmark
build-release/example/Benchmark/Benchmark [ticks] [runs]
```

Numbers depend on the machine, so compare runs taken on the same machine.

## Before parallelism

Single-threaded tick loop, measured on 2026-12-11 on top of commit `b927b39`. Release build, clang, Ninja.

| Scenario | Events/tick | Best/tick | Median/tick | Per event | Events/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| throughput: 1 producer -> 1 consumer | 1 | 261.4 ns | 287.5 ns | 261.4 ns | 3.82 M |
| throughput: 1 producer -> 1 consumer | 100 | 2.38 us | 3.28 us | 23.8 ns | 41.99 M |
| throughput: 1 producer -> 1 consumer | 10000 | 219.79 us | 222.42 us | 22.0 ns | 45.50 M |
| fan-out: 1 producer -> 16 observers | 1000 | 28.51 us | 28.82 us | 28.5 ns | 35.07 M |
| pipeline: source -> 8 relays -> sink | 9000 | 283.88 us | 284.98 us | 31.5 ns | 31.70 M |
| deferred: produce for next tick -> consumer | 1000 | 22.36 us | 23.68 us | 22.4 ns | 44.72 M |
| payload: 1 KiB move-only events | 1000 | 85.11 us | 89.78 us | 85.1 ns | 11.75 M |
| idle: 64 empty stations | 0 | 251.7 ns | 251.7 ns | - | - |

Idle stations cost 3.9 ns each per tick.

Raw output:

```
Rail benchmark: 2000 ticks per run, 100 warm-up ticks, best and median of 5 runs

scenario                                         events    best/tick  median/tick    per event     events/s
-----------------------------------------------------------------------------------------------------------
throughput: 1 producer -> 1 consumer                  1     261.4 ns     287.5 ns     261.4 ns       3.82 M
throughput: 1 producer -> 1 consumer                100      2.38 us      3.28 us      23.8 ns      41.99 M
throughput: 1 producer -> 1 consumer              10000    219.79 us    222.42 us      22.0 ns      45.50 M
fan-out: 1 producer -> 16 observers                1000     28.51 us     28.82 us      28.5 ns      35.07 M
pipeline: source -> 8 relays -> sink               9000    283.88 us    284.98 us      31.5 ns      31.70 M
deferred: produce for next tick -> consumer        1000     22.36 us     23.68 us      22.4 ns      44.72 M
payload: 1 KiB move-only events                    1000     85.11 us     89.78 us      85.1 ns      11.75 M
idle: 64 empty stations                               0     251.7 ns     251.7 ns            -            -

3.9 ns per idle station per tick
(checksum 940161727250)
```
