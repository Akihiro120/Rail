# Rail

[![CI](https://github.com/Akihiro120/Rail/actions/workflows/ci.yml/badge.svg)](https://github.com/Akihiro120/Rail/actions/workflows/ci.yml)

A small C++23 framework for splitting a program into **Stations** that talk only through typed **Events**. Each
Station declares which events it reads and writes, and Rail uses that to run Stations in parallel wherever it is safe.

## Example

```cpp
#include "Rail.h"

struct Ping : Rail::Event
{
    int x = 0;
};

class Producer : public Rail::Station
{
    RAIL_WRITE(m_Out, Ping);

    void OnTick(Rail::TickContext tick) override
    {
        m_Out.Emit(Ping{.x = 1});
    }
};

class Doubler : public Rail::Station
{
    RAIL_MODIFY(m_Pings, Ping);

    void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : m_Pings.Dispatch())
        {
            ping.Mutable().x *= 2;
        }
    }
};

class Printer : public Rail::Station
{
    RAIL_READ(m_Pings, Ping);

    void OnTick(Rail::TickContext tick) override
    {
        for (const Ping& ping : m_Pings.Observe())
        {
            RAIL_LOG("ping {}", ping.x);
        }
    }
};

int main()
{
    Rail::SetLogCallback(Rail::ColoredConsoleLogCallback);

    Rail::Network network;
    network.AddStation<Producer>();
    network.AddStation<Doubler>();
    network.AddStation<Printer>();

    for (int i = 0; i < 3; ++i)
    {
        network.Tick(1.0 / 60.0);  // prints "ping 2" each tick
    }
}
```

## Performance

Measured on an Apple M4 in a Release build ([full results](BENCHMARKS.md)):

- **4.9 ns** to move an event from one station to another, about 200 million events a second on one thread
- **83 ns** for a whole tick of a two-station network
- **3.85x** on 5 threads for independent pipelines, where 4.0x is the most 5 threads allow
- **3.2x** faster than a plain `for` loop for `Data::Parallel` over heavy elements on 5 threads
- the same results on every run and every thread count

## Ports

A Station declares one port per event type it uses. Ports are the only way to touch events.

| Port | Declare | Use |
| --- | --- | --- |
| Read | `RAIL_READ(name, T)` | `Observe()` yields `const T&`; `ParallelObserve(...)`; `Any()`, `Count()` |
| Modify | `RAIL_MODIFY(name, T)` | `Dispatch()` yields refs with `Mutable()` and `Handle()`; `ParallelDispatch(...)`; `Any()`, `Count()` |
| Write | `RAIL_WRITE(name, T)` | `Emit(T&&)`: visible to later Stations this tick |
| Deferred write | `RAIL_WRITE_DEFER(name, T)` | `Emit(T&&)`: visible to every Station next tick |

`Handle()` hides an event from every Station that runs after this one.

## How a tick runs

- Stations run in the order they were added, as far as anyone can tell: a Station sees what earlier Stations wrote,
  changed or handled, and never what later ones did.
- Two Stations **conflict** if they use the same event type and at least one does more than read it. Stations that
  don't conflict run at the same time on a thread pool.
- Events last one tick. Deferred events arrive at the start of the next one.
- Emitting `Rail::NetworkEvents::Exit` stops the network: `IsRunning()` returns false after that tick.

Stations that must run on the thread calling `Tick` (windowing, graphics) opt out of the pool:

```cpp
class Window : public Rail::Station
{
    RAIL_MAIN_THREADED();
    ...
};
```

`network.SetNumberOfWorkers(n)` sets how many threads run Stations, counting the thread that calls `Tick`, so `1` runs
everything on that thread. Call it before the first tick; later calls are ignored. The default is half the hardware
threads. `0`, or more than the hardware threads, logs a fatal message and is corrected.

## Parallel loops

A Station can split its own loops over the thread pool. Every parallel loop takes the `tick`, a chunk size and a
function that is called once per element:

| Loop | Calls `fn` with | For |
| --- | --- | --- |
| `m_In.ParallelObserve(tick, chunkSize, fn)` | `const T&` | every unhandled event of a `RAIL_READ` port |
| `m_In.ParallelDispatch(tick, chunkSize, fn)` | `Rail::EventRef<T>` | every unhandled event of a `RAIL_MODIFY` port |
| `m_Data.Parallel(tick, chunkSize, fn)` | `T&` | every element of a `RAIL_DATA` |

`RAIL_DATA(name, T)` is a Station's own storage for data that isn't an event, such as particles or bodies. It keeps its
contents between ticks and works like a list on the Station's thread: `Add`, `Emplace`, `Remove(index)`, `RemoveIf`,
`Clear`, `Reserve`, `Size`, `Empty`, `[]` and range-`for`. It is not a port, so it never affects scheduling.

```cpp
class Simulation : public Rail::Station
{
    RAIL_DATA(m_Bodies, Body);

    void OnTick(Rail::TickContext tick) override
    {
        float dt = static_cast<float>(tick.DeltaTime);
        m_Bodies.Parallel(tick, 0, [dt](Body& body) { body.Position += body.Velocity * dt; });
    }
};
```

- A chunk size of `0` lets Rail choose. Use a bigger chunk when each element is cheap, a smaller one when it is
  expensive. Rail makes chunks bigger when needed to keep a loop to at most 64 chunks (`RAIL_PARALLEL_CHUNK_LIMIT`).
- `fn` runs on several threads at once. It may only change the element it is given; anything else it writes to must be
  safe to share, such as an atomic.
- Don't `Emit` inside a loop: collect what you need and emit after it. Debug builds assert.
- Don't add or remove elements of a `RAIL_DATA` while it is looping over itself. Debug builds assert.
- `Handle()` inside `ParallelDispatch` hides the event from later Stations, not from the rest of the same loop.
- Loops in a main-threaded Station, and loops that fit in one chunk, run on the calling thread.
- If `fn` throws, the loop still finishes and the first exception is rethrown from the loop on the Station's thread.

## Station lifecycle

| Hook | When |
| --- | --- |
| constructor | `AddStation<T>(args...)` forwards its arguments here |
| `OnAttach()` | once, when added; if it throws, its events are rolled back and the Station is not added |
| `OnTick(TickContext)` | every tick while active; `tick.Tick` and `tick.DeltaTime` |
| `OnDetach()` | once, when the network is destroyed |

`Activate()`, `Deactivate()` and `Toggle()` control whether a Station ticks.

If `OnTick` throws, Rail logs an error, discards the events the Station emitted and handled that tick, and deactivates
it; the rest of the network keeps running. Changes made through `Mutable()` or to a `RAIL_DATA` are not undone.

## Logging

All output goes to one callback. Use `Rail::ColoredConsoleLogCallback` or your own `void(Rail::LogType, const char*)`.
The `RAIL_LOG`, `RAIL_INFO`, `RAIL_WARN`, `RAIL_ERROR` macros take `std::format` arguments and are thread-safe.

On the first tick Rail checks the ports and reports Stations that read an event nothing writes.

## Building

Requires CMake 3.25+ and a C++23 compiler (GCC 14+, Clang 18+ or MSVC 19.37+).

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

Use it from another project:

```cmake
include(FetchContent)
FetchContent_Declare(Rail GIT_REPOSITORY https://github.com/Akihiro120/Rail.git GIT_TAG main)
FetchContent_MakeAvailable(Rail)
target_link_libraries(MyApp PRIVATE Rail::Rail)
```

| Option | Default | |
| --- | --- | --- |
| `RAIL_BUILD_TESTS` | on when top level | GoogleTest suite |
| `RAIL_BUILD_EXAMPLES` | on when top level | everything in `example/` |
| `RAIL_ENABLE_TSAN` | off | ThreadSanitizer (GCC/Clang) |

## Examples

| | |
| --- | --- |
| `example/Basic` | produce, modify, handle and read events |
| `example/GLFW` | key presses as events, a main-threaded window, exiting on Escape |
| `example/Parallel` | checks parallel layouts give correct results and reports how much they overlapped |
| `example/Particles` | a particle simulation using `RAIL_DATA`, `Parallel`, `ParallelDispatch` and `ParallelObserve` |
| `example/Benchmark` | times `Tick` for common layouts and the parallel loops, on one thread and on several |

To add one, create `example/<Name>/` with your sources and a `CMakeLists.txt` containing
`rail_add_example(<Name> Main.cpp)`.
