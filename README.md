# Rail

[![CI](https://github.com/Akihiro120/Rail/actions/workflows/ci.yml/badge.svg)](https://github.com/Akihiro120/Rail/actions/workflows/ci.yml)

Rail is a small C++23 framework for splitting a program into Stations that talk to each other only through typed
Events. Each Station declares which events it reads and writes, and Rail uses that to run Stations in parallel
wherever it's safe, without you writing any locks or jobs.

Stations behave as if they ran one at a time in the order you added them, so the thread count changes how long a tick
takes but never what it computes.

**Documentation:** [akihiro120.github.io/Rail](https://akihiro120.github.io/Rail/) has a getting-started guide, every
concept in depth, patterns for structuring a game, rendering with any graphics API, and a full API reference.
**Upgrading:** [CHANGELOG.md](CHANGELOG.md) lists what changed in each version, with every rename.

## Example

```cpp
#include "Rail.h"

struct Ping
{
    int x = 0;
};

class Producer : public Rail::Station
{
    RAIL_WRITE(m_Out, Ping);

    void OnTick(Rail::TickContext tick) override
    {
        m_Out.Emit({.x = 1});
    }
};

class Doubler : public Rail::Station
{
    RAIL_MODIFY(m_Pings, Ping);

    void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : m_Pings)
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
        for (const Ping& ping : m_Pings)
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

## Using Rail

### 1. Add it to your project

```cmake
include(FetchContent)
FetchContent_Declare(Rail GIT_REPOSITORY https://github.com/Akihiro120/Rail.git GIT_TAG v0.4.1)
FetchContent_MakeAvailable(Rail)
target_link_libraries(MyGame PRIVATE Rail::Rail)
```

It needs CMake 3.25+ and GCC 14+, Clang 18+ or MSVC 19.37+. Then `#include "Rail.h"`.

### 2. Define events

Any class that can be moved is an event. Events carry data between Stations and last one tick.

```cpp
struct KeyPressed { int Key = 0; };
struct PlayerMoved { float X = 0, Y = 0; };
```

### 3. Write Stations

A Station declares a port for each event type it uses, and does its work in `OnTick`. Keep data that lasts between
ticks in members or a `RAIL_DATA`.

```cpp
class Player : public Rail::Station
{
    RAIL_READ(m_Keys, KeyPressed);
    RAIL_WRITE(m_Moved, PlayerMoved);
    float m_X = 0;

    void OnTick(Rail::TickContext tick) override
    {
        for (const KeyPressed& key : m_Keys)
        {
            if (key.Key == 'D') m_X += 5.0f * static_cast<float>(tick.DeltaTime);
        }
        m_Moved.Emit({.X = m_X});
    }
};
```

### 4. Build the network and run it

```cpp
int main()
{
    Rail::Network network;
    Rail::EnableConsoleLogging();  // print Rail's messages in color

    network.AddStation<Window>();      // writers before the Stations that read them
    network.AddStation<Player>();
    network.AddStation<Audio>();

    while (network.IsRunning())        // until a Station emits Rail::NetworkEvents::Exit
    {
        network.Tick(FrameTime());
    }
}
```

On the first tick Rail checks the ports and reports broken setups, such as a Station reading a type nothing writes.
While developing, `Rail::EnableRailLogs(Rail::LogType::Warn)` also shows likely mistakes, such as a reader added
before its writer.

### Choosing a port

| You want to | Use |
| --- | --- |
| look at events | `RAIL_READ` |
| change events, or stop later Stations seeing them | `RAIL_MODIFY` |
| send events to Stations added after you | `RAIL_WRITE` |
| send events to Stations added before you, or to the next tick | `RAIL_WRITE_DEFER` |
| send a type many Stations produce, in parallel | `RAIL_WRITE_SHARED` |
| keep your own data between ticks, and loop over it in parallel | `RAIL_DATA` |

### Common recipes

```cpp
// something that comes once per tick, such as input or the camera
if (const CameraState* camera = m_Camera.Latest()) { /* ... */ }

// a system that must run on the main thread, such as a window or OpenGL
class Window : public Rail::Station { RAIL_MAIN_THREADED(); /* ... */ };

// split one Station's work over the thread pool
m_Bodies.ParallelForEach(tick, 0, [dt](Body& body) { body.Position += body.Velocity * dt; });

// let other Stations read your data without copying it: a const view, valid for this tick
m_View.Emit({.World = &m_World});

// a Station asking the network to remove it, through a listener
network.AddListener([](Rail::Network& network, const RemoveMe& request) { network.RemoveStation(request.Station); });

// stop the program
m_Exit.Emit({});  // with RAIL_WRITE(m_Exit, Rail::NetworkEvents::Exit)

// see why two Stations don't run at the same time
std::cout << network.DumpGraph();
```

## How a tick runs

```mermaid
flowchart LR
    W["Window (main thread)"] -- KeyPressed --> P[Player]
    W -- KeyPressed --> U[UI]
    P -- PlayerMoved --> A[Audio]
    P -- PlayerMoved --> R["Renderer (main thread)"]
```

In this network, Player and UI only read `KeyPressed`, so they run at the same time. Audio and Renderer both wait for
Player, then run side by side.

- Stations run in the order they were added, as far as anyone can tell: a Station sees what earlier Stations wrote,
  changed or handled, and never what later ones did.
- Two Stations conflict if they use the same event type and at least one does more than read it. Stations that don't
  conflict run at the same time on a thread pool.
- Events last one tick. Deferred events arrive at the start of the next one.
- Emitting `Rail::NetworkEvents::Exit` stops the network: `IsRunning()` returns false after that tick.

Only one `Rail::Network` can exist at a time. Create it once when your program starts, for example in `main`, and keep
it alive until the program ends. Creating a second one while the first exists logs a fatal error and exits, in every
build.

## Performance

Measured on an Apple M4 in a Release build, on 1 thread and on 5. [BENCHMARKS.md](BENCHMARKS.md) also has the raw
output and how to reproduce it.

| | 1 thread | 5 threads | |
| --- | ---: | ---: | ---: |
| Move 10,000 events from one station to another | 33.8 µs | 32.7 µs | 3.3 ns per event |
| Move 1,000,000 events in one tick | 3.65 ms | 3.73 ms | 3.7 ns per event |
| A whole tick of a two-station network | 35 ns | 86 ns | |
| 64 independent CPU-heavy stations | 1.10 ms | 260 µs | 4.25x |
| A game-like frame: 13 systems, 2.7 million elements | 6.68 ms | 1.90 ms | 3.5x |
| `ParallelForEach` over 1,000,000 heavy elements | 31.8 ms | 8.8 ms | 3.6x |
| `example/Parallel`: 8 independent pipelines | | | 3.83x (4.0x is the best possible) |

Stations that depend on each other have to run in order, so they don't get faster with more threads. A network made
only of very light stations is fastest on one thread (`SetThreadCount(1)`).

The full results follow. Times are per tick, the median of 5 runs. Rows marked *noisy* varied by more than about 20%
between runs.

### Moving events

Stations that depend on each other run one after the other, so this is the cost of Rail itself.

| Scenario | Events per tick | 1 thread | 5 threads | Per event |
| :--- | ---: | ---: | ---: | ---: |
| 1 producer → 1 consumer | 1 | 35 ns *(noisy)* | 86 ns | – |
| 1 producer → 1 consumer | 100 | 523 ns | 527 ns | 5.3 ns |
| 1 producer → 1 consumer | 10,000 | 33.8 µs | 32.7 µs | 3.3 ns |
| 1 producer → 1 consumer | 1,000,000 | 3.65 ms | 3.73 ms | 3.7 ns |
| source → 8 relays → sink | 9,000 | 27.3 µs | 28.9 µs | 3.2 ns |
| deferred to the next tick (`RAIL_WRITE_DEFER`) | 1,000 | 3.79 µs | 4.42 µs *(noisy)* | 3.8 ns |
| 1 KiB move-only payloads | 1,000 | 60.8 µs | 59.1 µs | 59 ns |

The cost per event stays between 3 and 4 ns from 10,000 events to a million, so Rail doesn't slow down as the event
count grows. Payloads cost more because each event owns a heap buffer: that's the allocator, not Rail.

### Running stations in parallel

Stations that share no event types, or only read the same ones, run at the same time.

| Scenario | 1 thread | 5 threads | Speedup |
| :--- | ---: | ---: | ---: |
| 8 independent stations doing CPU work | 128.5 µs | 43.6 µs | 2.95x |
| 64 independent stations, about 20 µs each | 1.10 ms | 260 µs | 4.25x |
| 16 independent pipelines of 4 stations, 10,000 heavy events each | 10.20 ms | 3.87 ms | 2.64x |
| 1 producer → 64 observers, 10,000 events | 501 µs | 198 µs | 2.52x *(noisy)* |

`example/Parallel` puts real work in every station and compares the result with the best the thread count allows
(8 equal stations on 5 threads take 2 rounds, so at best 4.0x):

| Layout | Parallelism | Best possible | Correct |
| :--- | ---: | ---: | :---: |
| 8 independent pipelines | 3.83x | 4.0x | yes |
| 1 source → 8 observers | 3.81x | 4.0x | yes |
| chain of 8 dependent workers | 1.00x | 1.0x | yes, stayed in order |

The chain staying at 1.00x is the point: those workers depend on each other, and Rail never overlaps them.

### A game frame

`example/Stress` builds a network shaped like a game's frame. Input and rendering stay on the main thread;
everything between runs on the pool, and each system splits its own work with `ParallelForEach`.

```
Input (main thread) -> Physics     500,000 bodies
                       Particles   2,000,000 particles
                       8 x AI      25,000 heavy agents each
                       Audio       one heavy station, no parallel loop
                    -> Renderer (main thread), reading the systems' reports
```

| Threads | 1 | 2 | 3 | 4 | 5 | 6 | 8 | 10 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Time per frame | 8.02 ms | 4.07 ms | 2.98 ms | 2.44 ms | 2.10 ms | 1.94 ms | 2.16 ms | 2.06 ms |
| Speedup | 1.00x | 1.97x | 2.69x | 3.29x | 3.82x | 4.13x | 3.71x | 3.89x |

On one thread this frame runs at about 125 fps. On 5 threads it runs at about 500 fps, leaving most of a 60 fps
frame free for rendering.

### Parallel loops

One station loops over its own elements, or over its events, with `ParallelForEach`. The plain loop is a `std::vector` updated in a `for` loop, for comparison. Light elements cost
about 1.2 ns each, heavy ones about 28 ns.

| Scenario | Elements | 1 thread | 5 threads | Speedup |
| :--- | ---: | ---: | ---: | ---: |
| plain `for` loop, light | 100,000 | 115.8 µs | 117.8 µs | 0.98x |
| `ParallelForEach` on data, light | 100,000 | 120.4 µs | 40.9 µs | 2.95x |
| `ParallelForEach` on data, light, chunk size 4,096 | 100,000 | 125.7 µs | 38.0 µs | 3.31x |
| plain `for` loop, heavy | 20,000 | 566.2 µs | 541.3 µs | 1.05x |
| `ParallelForEach` on data, heavy | 20,000 | 581.5 µs | 175.3 µs | 3.32x |
| `ParallelForEach` on a read port, heavy | 20,000 events | 645.9 µs | 275.8 µs | 2.34x |
| `ParallelForEach` on a modify port, heavy | 20,000 events | 661.2 µs | 299.6 µs | 2.21x |
| `ParallelForEach` on data, small | 64 | 103 ns | 163 ns *(noisy)* | – |

And at stress-test sizes:

| Scenario | Elements | 1 thread | 5 threads | Speedup |
| :--- | ---: | ---: | ---: | ---: |
| plain `for` loop, heavy | 1,000,000 | 28.64 ms | 30.68 ms | 0.93x |
| `ParallelForEach` on data, heavy | 1,000,000 | 31.79 ms | 8.77 ms | 3.62x |
| `ParallelForEach` on a read port, heavy | 200,000 events | 7.43 ms | 2.78 ms | 2.68x |
| `ParallelForEach` on a modify port, heavy | 200,000 events | 7.62 ms | 3.00 ms | 2.54x |
| plain `for` loop, light | 4,000,000 | 816 µs | 842 µs | 0.97x |
| `ParallelForEach` on data, light | 4,000,000 | 782 µs | 441 µs | 1.77x |

- On one thread a parallel loop costs about the same as a plain `for` loop, so writing a loop with `ParallelForEach`
  is free even when nothing runs in parallel.
- A loop that fits in one chunk runs straight on the calling thread, so small loops never pay for the thread pool.
- Bigger chunks help cheap elements: 4,096 per chunk gave 3.31x, against 2.95x with the default.
- 4,000,000 light elements is 32 MB touched in under a millisecond. That's limited by memory bandwidth, not by the
  CPU, so more threads can only help so much.
- Loops over events scale less than loops over data because their producer emits all the
  events on one thread first.

### Thread scaling

The stress test reruns three scenarios at every thread count:

| Threads | 1 | 2 | 3 | 4 | 5 | 6 | 8 | 10 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| game frame: 13 systems | 1.00x | 1.97x | 2.69x | 3.29x | 3.82x | 4.13x | 3.71x | 3.89x |
| pipelines: 16 × 4 stations | 1.00x | 1.63x | 2.07x | 2.59x | 3.00x | 2.83x | 3.10x | 3.17x |
| heavy: 64 independent stations | 1.00x | 2.04x | 3.04x | 4.02x | 4.70x | 5.66x | 6.58x | 5.99x |

Up to 4 threads Rail scales almost perfectly: 64 heavy stations reach 4.02x on 4 threads. Past that, the M4 only has
4 performance cores; the other 6 are efficiency cores that run this work at roughly half the speed, so each extra
thread adds less. That's why Rail's default is half the hardware threads.

### When threads don't help

Handing stations to the thread pool costs a few microseconds. A network made only of very light stations is faster on
one thread:

| Scenario | 1 thread | 5 threads |
| :--- | ---: | ---: |
| 1 producer → 16 observers, 1,000 events | 10.2 µs | 13.8 µs *(noisy)* |
| 64 empty stations sharing nothing | 0.45 µs | 8.74 µs |
| 256 empty stations sharing nothing | 1.72 µs | 12.79 µs |
| 64 empty stations that each depend on the one before | 2.00 µs | 4.06 µs *(noisy)* |

An empty station costs about 7 ns per tick on one thread. For a network made only of light stations,
`network.SetThreadCount(1)` runs everything on the calling thread. Even the slowest case here is under 0.1% of a
60 fps frame.

## Ports

A Station declares one port per event type it uses. Ports are the only way to touch events. Any class that can be
moved can be an event; it doesn't need a base class.

| Port | Declare | Use |
| --- | --- | --- |
| Read | `RAIL_READ(name, T)` | a range of `const T&`; `ParallelForEach(...)`; `Latest()`, `Single()`; `Empty()`, `Size()` |
| Modify | `RAIL_MODIFY(name, T)` | a range of refs with `Mutable()` and `Handle()`; `ParallelForEach(...)`; `Empty()`, `Size()` |
| Write | `RAIL_WRITE(name, T)` | `Emit(T&&)`: visible to later Stations this tick |
| Deferred write | `RAIL_WRITE_DEFER(name, T)` | `Emit(T&&)`: visible to every Station next tick |
| Shared write | `RAIL_WRITE_SHARED(name, T)` | `Emit(T&&)`: like a write, but other shared writers of `T` don't wait for it |

Read and modify ports are ranges of their unhandled events, so they go straight into a range-`for` or a
`std::views` pipeline (`m_In.Observe()` and `m_In.Dispatch()` do the same). `Emit({.x = 1})` builds the event in place.
`Handle()` hides an event from every Station that runs after this one.

An event can be marked read-only, so no Station can change or handle it once it's emitted; a modify port for it is a
compile error. Reading and every kind of write still work:

```cpp
struct CameraState
{
    RAIL_READ_ONLY();
    glm::mat4 ViewProj;
};
```

`Latest()` returns the most recent unhandled event, or `nullptr` if there are none. `Single()` returns the only one, and
debug builds assert there is exactly one. Both are for events emitted once per tick, such as input or a camera.

Two Stations that write the same type normally run one after the other. Stations that only share-write it run at the
same time, and their events still end up in the order the Stations were added, so the result is the same on any number
of threads. It suits types many Stations produce, such as draw lists, sounds or debug lines. A Station that also reads
or modifies the type it share-writes still waits for the others.

## Resources

Long-lived things such as shaders, textures and sounds belong to a **resource station**, which owns every resource of
one type. The simplest one just fills Rail's built-in storage; requests, work after each tick and your own storage are
all opt in:

```cpp
class Textures : public Rail::ResourceStation<Texture>
{
public:
    Textures()
    {
        Requests.Handle(&Textures::Load);              // opt in: other Stations can ask for textures
    }

private:
    void Load(LoadTexture&& request);                  // stores it with Storage.Set(Rail::Id<Texture>(path), texture)
    void OnAfterTick() override;                       // opt in: after each tick, alone
};

// in any Station
RAIL_RESOURCES(m_Textures, Texture);
m_Textures.Request(LoadTexture{"rock.png"});
const Texture* rock = m_Textures.Find(Rail::Id<Texture>("rock.png"));
```

During a tick resources never change, so any Station can `Find` from any thread with no locks, and resources never
make one Station wait for another. Requests are delivered after the tick, in the order the requesting Stations were
added, and the changes are visible from the next tick. One resource station per type; a resource station can use
other resources too, such as materials that need textures.

| | Station | Resource station |
| --- | --- | --- |
| Override | `OnAttach`, `OnTick`, `OnDetach` | `OnAttach`, request handlers, `OnAfterTick`, `Find`, `OnDetach` (not `OnTick`) |
| Rail's built-ins | `Self` | `Self`, `Storage`, `Requests` |
| Gives others | events, for one tick | resources, until removed |

The docs' [Stations and resource stations](https://akihiro120.github.io/Rail/concepts/stations-and-resources.html) page
covers both in full.

## Threads

Stations that must run on the thread calling `Tick` (windowing, graphics) opt out of the pool:

```cpp
class Window : public Rail::Station
{
    RAIL_MAIN_THREADED();
    ...
};
```

`network.SetThreadCount(n)` sets how many threads run Stations, counting the thread that calls `Tick`, so `1` runs
everything on that thread. Call it before the first tick; later calls are ignored. The default is half the hardware
threads. `0`, or more than the hardware threads, logs a fatal message and is corrected.

## Parallel loops

A Station can also split its own loops over the thread pool. Every parallel loop takes the `tick`, a chunk size and a
function that is called once per element:

| Loop | Calls `fn` with | For |
| --- | --- | --- |
| `m_In.ParallelForEach(tick, chunkSize, fn)` | `const T&` | every unhandled event of a `RAIL_READ` port |
| `m_In.ParallelForEach(tick, chunkSize, fn)` | `Rail::EventRef<T>` | every unhandled event of a `RAIL_MODIFY` port |
| `m_Data.ParallelForEach(tick, chunkSize, fn)` | `T&` | every element of a `RAIL_DATA` |

`RAIL_DATA(name, T)` is a Station's own storage for data that isn't an event, such as particles or bodies. It keeps its
contents between ticks and works like a list on the Station's thread: `Add`, `Emplace`, `Remove(index)`, `RemoveIf`,
`Clear`, `Reserve`, `Size`, `Empty`, `[]` and range-`for`. It isn't a port, so it never affects scheduling.

```cpp
class Simulation : public Rail::Station
{
    RAIL_DATA(m_Bodies, Body);

    void OnTick(Rail::TickContext tick) override
    {
        float dt = static_cast<float>(tick.DeltaTime);
        m_Bodies.ParallelForEach(tick, 0, [dt](Body& body) { body.Position += body.Velocity * dt; });
    }
};
```

- A chunk size of `0` lets Rail choose. Use a bigger chunk when each element is cheap, a smaller one when it's
  expensive. Rail makes chunks bigger when needed to keep a loop to at most 64 chunks (`RAIL_PARALLEL_CHUNK_LIMIT`).
- `fn` runs on several threads at once. It may only change the element it's given; anything else it writes to must be
  safe to share, such as an atomic.
- Don't `Emit` inside a loop: collect what you need and emit after it. Debug builds assert.
- Don't add or remove elements of a `RAIL_DATA` while it's looping over itself. Debug builds assert.
- `Handle()` inside `ParallelForEach` on a modify port hides the event from later Stations, not from the rest of the same loop.
- Loops in a main-threaded Station, and loops that fit in one chunk, run on the calling thread.
- If `fn` throws, the loop still finishes and the first exception is rethrown from the loop on the Station's thread.
- `fn` can take the chunk index as a second argument. Chunks are below `Rail::MaxChunks` and no two threads work on the
  same chunk at once, so it can index per-chunk resources, such as scratch buffers or command lists, without locks:

```cpp
std::array<std::vector<Hit>, Rail::MaxChunks> hits;
m_Bodies.ParallelForEach(tick, 0, [&hits](Body& body, std::size_t chunk) { hits[chunk].push_back(Test(body)); });
```

## Station lifecycle

| Hook | When |
| --- | --- |
| constructor | `AddStation<T>(args...)` forwards its arguments here, and returns the Station, or `nullptr` if it failed |
| `OnAttach()` | once, when added; if it throws, its events are rolled back and the Station is not added |
| `OnTick(TickContext)` | every tick while active; `tick.Number` and `tick.DeltaTime` |
| `OnDetach()` | once, when the Station is removed or the network is destroyed |

Every Station has `Self`, Rail's built-in state for it: `Self.Name()`, and `Self.Activate()`, `Self.Deactivate()`,
`Self.Toggle()` and `Self.IsActive()` to control whether it ticks. From outside, use `station->Self`.

If `OnTick` throws, Rail logs an error, discards the events the Station emitted and handled that tick, and deactivates
it; the rest of the network keeps running. Changes made through `Mutable()` or to a `RAIL_DATA` are not undone.

`network.RemoveStation(station)` removes one Station, such as the one `AddStation` returned, and
`network.RemoveStation<T>()` removes every Station of type `T`. `OnDetach` runs, the Station stops ticking, and the
rest keep their order. Events it already emitted, including deferred ones, are still delivered. Remove Stations between
ticks or from a listener, never from inside a tick.

## Listeners

A listener gets every unhandled event of a type once all Stations have finished the tick, on the thread that calls
`Tick`. It's how Stations reach the network: a Station emits an event, and the listener changes the network.

```cpp
struct RemoveMe
{
    Rail::Station* Station = nullptr;
};

network.AddListener([](Rail::Network& network, const RemoveMe& request) {
    network.RemoveStation(request.Station);
});

// in a Station, with RAIL_WRITE(m_Remove, RemoveMe)
m_Remove.Emit({.Station = this});
```

- The event type comes from the listener's second parameter. A generic lambda (`const auto&`) needs it written:
  `AddListener<RemoveMe>(...)`.
- Listeners can add or remove Stations, call `Exit()`, or add more listeners, which start the next tick. They can't
  call `Tick`; debug builds assert.
- Listeners of one type run in the order they were added, once per event. Handled events are skipped, and deferred
  events reach listeners on the tick they arrive.
- Stations added by a listener emit their `OnAttach` events for the next tick, like any Station added between ticks.
- A type with a listener counts as read, so writing it isn't reported as unread.
- If a listener throws, Rail logs an error and carries on with the next one.

## Patterns

These are ways of structuring a program that keep Stations independent and let Rail run them in parallel.

**One owner per piece of data.** Every piece of state (enemies, physics bodies, GPU resources) belongs to one Station,
kept in its members or a `RAIL_DATA`. Only the owner changes it, and only inside its own `OnTick`.

**Read through views, change through requests.** Other Stations never touch the owner's data directly:

- To read it, the owner emits an event holding a `const` pointer to its data, such as
  `struct PhysicsView { const PhysicsWorld* World; };`. Readers are scheduled after the owner, and the
  owner doesn't run again until the next tick, so no locks are needed.
- To change it, a Station emits a request, such as `DamageEnemy{id, amount}`, which the owner applies in its own tick.

**Views last one tick.** Don't keep the pointer in a member, and never emit a view with `RAIL_WRITE_DEFER`: by the
next tick the owner may have changed or moved the data.

**Refer to things by ID.** Store an ID, not a pointer to another Station's data, and look it up through the owner's view.
A lookup that finds nothing means the thing is gone. Events about an ID (`Interacted{actor, target}`) can go to every
Station; the one that owns that ID acts on it and the rest ignore it.

**Break cycles with a deferred write.** If A reads what B writes and B reads what A writes, one of them has to use
`RAIL_WRITE_DEFER`, so its events arrive next tick.

**One Station per kind of thing, not per object.** `Doors` owns every door and `Enemies` owns every enemy. Variants
(a locked door, a key or a potion) are data inside that Station. Stations of the same kind would write the same events
and run one after the other anyway.

**Share-write types that many Stations produce.** Two Stations writing the same type with `RAIL_WRITE` run one after
the other, and Rail reports this on the first tick (with `Rail::EnableRailLogs(Rail::LogType::Info)`). With
`RAIL_WRITE_SHARED` they run at the same time, and every
reader still has one port:

```cpp
RAIL_WRITE_SHARED(m_Draws, Draws); // in Doors, Enemies, Items ...
RAIL_READ(m_Draws, Draws);         // in the renderer, which sees every Station's draws in add order
```

## Logging

`Rail::EnableConsoleLogging()` prints messages to the terminal:

```
17:14:53.820  INFO   level forest loaded
17:14:53.821  LOG    spawned 12 enemies
17:14:53.821  WARN   rail  Player (#0) reads KeyPressed, but Keyboard (#1) writes it later, ...
17:14:53.821  ERROR  rail  Enemies threw and was deactivated: index out of range
```

**Your messages** come from the `RAIL_LOG`, `RAIL_INFO`, `RAIL_WARN`, `RAIL_ERROR` macros, which take `std::format`
arguments and are thread-safe. They're all shown by default; a level drops the less important ones:

```cpp
Rail::SetLogLevel(Rail::LogType::Info);   // drop your RAIL_LOG details
// types go from least to most severe: Log, Info, Warn, Validation, Error, Fatal
```

**Rail's own messages** are tagged `rail`, and only its errors are shown by default (`Validation`, `Error`, `Fatal`).
Turn on each other type when you want it:

```cpp
Rail::EnableRailLogs(Rail::LogType::Warn);                       // likely mistakes, like a reader before its writer
Rail::EnableRailLogs(Rail::LogType::Info);                       // hints, such as Stations that run one after the other
Rail::EnableRailLogs(Rail::LogType::Log);                        // every detail, such as each Station added
Rail::DisableRailLogs(Rail::LogType::Validation);                // or turn a type off
Rail::SetRailLogs({Rail::LogType::Warn, Rail::LogType::Error});  // exactly these
Rail::EnableAllRailLogs();                                       // everything
Rail::ResetRailLogs();                                           // back to errors only
```

Messages that are filtered out are dropped before they're formatted, so they cost almost nothing. Asserts always print.

The callback is shared by the whole program. For your own, pass `Rail::SetLogCallback` either a
`void(Rail::LogType, const char*)` or a `void(const Rail::LogMessage&)`, which also gets `Source` (`Rail::LogSource::App`
or `Rail::LogSource::Rail`). Either only receives messages that pass the filters.

When Rail has to stop the program (a failed assert in a debug build, or a second network), it logs the reason, then
calls `Rail::SetFatalHandler`'s function, once, before exiting, so a game can save its logs or write a crash report.

On the first tick Rail checks the ports. It reports Stations that read an event nothing writes as an error; Stations
that read an event a later Station writes as a warning; and Stations that write the same event type as another (which
makes them run one after the other) as a hint.

## Profiling

`network.SetProfilerHooks(onBegin, onEnd)` calls `onBegin` and `onEnd` with a Station's name, on the thread that runs
it, right before and after its `OnTick`, so each Station can be timed or shown in a profiler such as Tracy. Set them
before ticking; they must not throw.

`network.DumpGraph()` returns the order Stations run in as a Mermaid flowchart. An arrow means the second Station waits
for the first, labelled with the event types that cause it, so it shows why two Stations don't run at the same time.

```cpp
std::cout << network.DumpGraph();
// flowchart LR
//     s0["Window (#0, main thread)"]
//     s1["Player (#1)"]
//     s0 -->|"InputState"| s1
```

## Testing

Besides the unit tests, `test/FuzzTests.cpp` builds random networks that use every feature (reading, modifying,
handling, writing, share-writing and deferring events, parallel loops, main-threaded Stations, Stations that throw, are
toggled or are added or removed mid-run) and checks them on several thread counts against a simple model that runs
the same network one Station at a time, including the order each Station sees events in. To run it for longer:

```sh
RAIL_FUZZ_ITERATIONS=20000 RAIL_SOAK_TICKS=200000 build/test/RailTests --gtest_filter='Fuzz.*'
```

A failure prints the seed that reproduces it (`RAIL_FUZZ_SEED`).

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
FetchContent_Declare(Rail GIT_REPOSITORY https://github.com/Akihiro120/Rail.git GIT_TAG v0.4.1)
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
| `example/Particles` | a particle simulation using `RAIL_DATA` and `ParallelForEach` over data, read and modify ports |
| `example/Benchmark` | times `Tick` for common layouts and the parallel loops, on one thread and on several |
| `example/Stress` | the benchmark at a much bigger scale: millions of events, hundreds of Stations, a game frame, thread scaling |
| `example/Resources` | a resource station loading a texture on request, and two Stations passing an event, in about 100 lines |

To add one, create `example/<Name>/` with your sources and a `CMakeLists.txt` containing
`rail_add_example(<Name> Main.cpp)`.
