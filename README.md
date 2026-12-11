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

## Ports

A Station declares one port per event type it uses. Ports are the only way to touch events.

| Port | Declare | Use |
| --- | --- | --- |
| Read | `RAIL_READ(name, T)` | `Observe()` yields `const T&`; `Any()`, `Count()` |
| Modify | `RAIL_MODIFY(name, T)` | `Dispatch()` yields refs with `Mutable()` and `Handle()`; `Any()`, `Count()` |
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

Set the number of worker threads with `network.SetNumberOfWorkers(n)` before the first tick. The default is half the
hardware threads.

## Station lifecycle

| Hook | When |
| --- | --- |
| constructor | `AddStation<T>(args...)` forwards its arguments here |
| `OnAttach()` | once, when added; if it throws, its events are rolled back and the Station is not added |
| `OnTick(TickContext)` | every tick while active; `tick.Tick` and `tick.DeltaTime` |
| `OnDetach()` | once, when the network is destroyed |

`Activate()`, `Deactivate()` and `Toggle()` control whether a Station ticks.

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
| `example/Benchmark` | times `Tick` for common layouts |

To add one, create `example/<Name>/` with your sources and a `CMakeLists.txt` containing
`rail_add_example(<Name> Main.cpp)`.
