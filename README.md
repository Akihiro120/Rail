# Rail

Rail is a small **C++23 event-passing framework**. You split your program into independent systems called **Stations**. You attach them to a **Network**, and they talk to each other only through typed **Events**. Stations never call each other directly.

Each Station declares the events it uses through typed **ports**: an `Input<T>` to read events of type `T`, and an `Output<T>` to produce them. The ports are the only way to touch events, so the events a Station uses are spelled out in its class, and Rail can check that every event a Station reads is written by a Station before it.

Each call to `Network::Tick()` runs every active Station once, **in the order the Stations were added**. During its turn, a Station can:

- **produce** new events through an `Output<T>`,
- **read** events produced by earlier Stations in the same tick, or deferred from the previous tick, through an `Input<T>`,
- **change** those events for the Stations that run after it, and
- **consume** events by marking them handled, so later Stations no longer see them.

---

## Contents

- [Quick start](#quick-start)
- [Examples](#examples)
- [Example walkthrough](#example-walkthrough)
- [Core concepts](#core-concepts)
- [Ports and validation](#ports-and-validation)
- [Event lifecycle](#event-lifecycle)
- [Running and stopping a network](#running-and-stopping-a-network)
- [API reference](#api-reference)
- [Logging](#logging)
- [Benchmarks](#benchmarks)
- [Project layout](#project-layout)
- [Current limitations](#current-limitations)

---

## Quick start

### Requirements

- CMake **3.25+**
- A compiler with **C++23** support, including `<print>` (for example MSVC 19.37+, GCC 14+, or Clang 18+ with libc++)

### Build

Rail builds as a static library (`Rail`, also available as `Rail::Rail`). Include everything with a single header:

```cpp
#include "Rail.h"
```

Building Rail directly builds the library, the examples and the tests. Build directories (`build/`, `build-*/`) are git-ignored:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
./build/example/Basic/Basic
```

To use Rail from another CMake project, fetch it (or add it as a subdirectory) and link the target. In that case only the library is built:

```cmake
include(FetchContent)
FetchContent_Declare(
    Rail
    GIT_REPOSITORY https://github.com/Akihiro120/Rail.git
    GIT_TAG main
)
FetchContent_MakeAvailable(Rail)
target_link_libraries(MyApp PRIVATE Rail::Rail)
```

| Option | Default | Description |
| --- | --- | --- |
| `RAIL_BUILD_EXAMPLES` | `ON` when Rail is the top-level project, otherwise `OFF` | Builds every example project in `example/`. The GLFW example downloads GLFW on configure. |
| `RAIL_BUILD_TESTS` | `ON` when Rail is the top-level project, otherwise `OFF` | Builds the GoogleTest suite in `test/`. GoogleTest is downloaded on configure. |
| `RAIL_ENABLE_TSAN` | `OFF` | Builds everything with ThreadSanitizer (`-fsanitize=thread`) to catch data races between Stations. Use a separate build directory. |

Either option can be overridden, for example `-DRAIL_BUILD_TESTS=OFF`.

### Adding an example

Each folder in `example/` that contains a `CMakeLists.txt` is built as its own example. To add one, create a folder, for example `example/MyExample/`, with your sources and a one-line `CMakeLists.txt`:

```cmake
rail_add_example(MyExample Main.cpp)
```

`rail_add_example(<name> <sources>...)` creates a `RailExample_<name>` target linked against Rail, and outputs it to `build/example/<name>/<name>`. Re-run `cmake -S . -B build` once so the new folder is picked up.

---

## Examples

| Example | What it shows |
| --- | --- |
| `example/Basic` | A four-Station pipeline that produces, changes, reads and consumes events. Walked through below. |
| `example/GLFW` | A window whose key presses become events. A second Station reads them and stops the network when Escape is pressed. Shows constructor arguments, `OnDetach`, a real-time tick loop and `NetworkEvents::Exit`. |
| `example/Benchmark` | Times `Network::Tick` for common Station layouts. See [Benchmarks](#benchmarks). |
| `example/Parallel` | Runs CPU-heavy Station layouts (independent pipelines, fan-out, a dependent chain) and reports how much of their work overlapped, while checking every result against a plain loop. Usage: `Parallel [ticks] [iterations]`. |

---

## Example walkthrough

`example/Basic/Main.cpp` builds a four-Station pipeline. Three `Ping` events are produced, doubled, read and consumed. A final Station then checks that nothing is left over.

### 1. Define an event

An event is any struct that derives from `Rail::Event` (enforced by the `Rail::Concept::IsEvent` concept). Rail keeps each event type in its own batch.

```cpp
#include "Rail.h"
#include <print>

struct Ping : public Rail::Event
{
    int x;
};
```

### 2. Define the stations

Derive from `Rail::Station`, add a port for each event type the Station uses, and override the hooks you need:

- `OnAttach()` runs once, when the Station is added.
- `OnTick(TickContext)` runs on every tick.
- `OnDetach()` runs once, when the Network is destroyed.

A port is a member constructed with `{this}`, which registers it with its Station.

**Producer** emits three `Ping` events through its `Output<Ping>` when it is attached. Events are wrapped in a `Rail::Ticket` with `Rail::CreateTicket`, which lets you either copy an existing event in or move it in. The events are committed straight away, so they are ready for the first tick.

```cpp
class Producer : public Rail::Station
{
public:
    Rail::Output<Ping> m_PingOut{this};

    virtual void OnAttach() override
    {
        // copy an existing event into the ticket
        Ping ping = {
            .x = 32,
        };
        m_PingOut.Produce(Rail::CreateTicket(ping));

        // move an existing event into the ticket
        Ping ping2 = {
            .x = 19,
        };
        m_PingOut.Produce(Rail::CreateTicket(std::move(ping2)));

        // construct the event in place
        m_PingOut.Produce(
            Rail::CreateTicket(
                Ping{
                    .x = 16,
                }
            )
        );
    }
};
```

**Doubler** logs each `Ping` it sees and doubles its value through `Mutable()`. The change is visible to every Station that runs after it.

```cpp
class Doubler : public Rail::Station
{
public:
    Rail::Input<Ping> m_PingIn{this};

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : m_PingIn.Dispatch())
        {
            RAIL_LOG("Before: {}", ping->x);
            ping.Mutable().x *= 2;
        }
    }
};
```

**Reader** logs the doubled value. It then calls `Handle()`, which consumes the event so later Stations won't receive it.

```cpp
class Reader : public Rail::Station
{
public:
    Rail::Input<Ping> m_PingIn{this};

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : m_PingIn.Dispatch())
        {
            RAIL_LOG("After: {}", ping->x);
            ping.Handle();
        }
    }
};
```

**Validator** acts as a sanity check. Reader already handled every `Ping`, so `Dispatch()` returns nothing here and the error is never logged.

```cpp
class Validator : public Rail::Station
{
public:
    Rail::Input<Ping> m_PingIn{this};

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (const auto& ping : m_PingIn.Dispatch())
        {
            RAIL_ERROR("Ping is available?");
        }
    }
};
```

### 3. Build the network and tick it

```cpp
int main()
{
    Rail::Network network;
    Rail::SetLogCallback(
        [](Rail::LogType, const char* msg)
        {
            std::print("{}\n", msg);
        }
    );

    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<Doubler>();
            railing.AddStation<Reader>();
            railing.AddStation<Validator>();
        }
    );

    network.Tick(0.0);
}
```

### Output

```
Enabled log callback
Constructing network railing
New event batch created
Station has been added
Station has been added
Station has been added
Station has been added
Validating network railing
Before: 32
Before: 19
Before: 16
After: 64
After: 38
After: 32
Network shutdown
```

The first eight lines and the last one come from Rail's own logging. The six in between come from the Stations through `RAIL_LOG`. Everything is routed through the same callback. Validation prints nothing, because every Station that reads `Ping` comes after `Producer`, which writes it.

| Step | Station | Sees `Ping.x` | Action | `Ping.x` afterwards |
| --- | --- | --- | --- | --- |
| Attach | Producer | — | Produces `Ping{32}`, `Ping{19}`, `Ping{16}` | 32, 19, 16 |
| Tick | Doubler | 32, 19, 16 | Logs `Before: …`, doubles | 64, 38, 32 |
| Tick | Reader | 64, 38, 32 | Logs `After: …`, calls `Handle()` | 64, 38, 32 (handled) |
| Tick | Validator | *(nothing)* | — | — |

At the end of the tick, the event store is cleared and the `Ping` events are discarded. When `network` goes out of scope, every Station's `OnDetach()` runs in reverse order.

---

## Core concepts

| Concept | Description |
| --- | --- |
| `Rail::Network` | Top-level object. It owns the railing, runs ticks, and tracks whether it is still running. |
| `Rail::NetworkRailing` | Holds the ordered list of Stations and the shared `EventStore`. You fill it inside `Network::CreateRailing`. |
| `Rail::Station` | Base class for your systems. Override `OnAttach()`, `OnTick(TickContext)` and/or `OnDetach()`. Stations can't be copied or moved; Rail owns each one through a `std::unique_ptr`, so its address never changes. |
| `Rail::Input<T>` | A port for reading events of type `T`: `Dispatch()`, `Observe()`, `HasEvents()` and `Count()`. |
| `Rail::Output<T>` | A port for producing events of type `T`: `Produce()`. |
| `Rail::Event` | Base struct for event types. |
| `Rail::Ticket<T>` | Payload wrapper passed to `Produce`, with a priority and metadata. Build one with `Rail::CreateTicket(event)`. |
| `Rail::EventRef<T>` | The handle `Dispatch()` gives you for each event. It provides read access, write access through `Mutable()`, and consumption through `Handle()`. |
| `Rail::TickContext` | Passed to `OnTick`: the tick number and the `dt` given to `Network::Tick`. |
| `Rail::NetworkEvents::Exit` | An event that stops the network at the end of the tick it appears in. |
| `Rail::EventStore` | Type-erased storage with one `EventBatch<T>` per event type. |
| `Rail::EventBatch<T>` | Holds the staged, current and next-tick events for one event type. |

---

## Ports and validation

Ports make a Station's dependencies part of its type:

```cpp
class KeyReaderStation : public Rail::Station
{
public:
    Rail::Input<PressedKeyEvent> m_KeyEvents{this};              // reads key presses
    Rail::Output<Rail::NetworkEvents::Exit> m_NetworkEvents{this}; // can stop the network
};
```

- An `Output<Pong>` can only produce `Pong` events, and an `Input<Ping>` only reads `Ping` events. Using the wrong type doesn't compile.
- Ports must not be used before the Station is attached. Using one in the Station's constructor triggers `RAIL_ASSERT` ("... called before OnAttach?"). `OnAttach()` is the earliest point a port can be used.
- Ports, like Stations, can't be copied or moved.

After `CreateRailing` has added the Stations, the Network checks the railing. For every `Input<T>`, there must be an earlier Station with an `Output<T>`. Otherwise a `Validation` message is logged, for example:

```
Game::Renderer reads Game::FrameReady, but no station before it writes Game::FrameReady
```

Validation only logs; the Network still runs. Writes without readers are fine. Note that the check is about order: a Station that reads events deferred by a Station *after* it is a valid setup, but it is still reported.

---

## Event lifecycle

```
 Produce(e, Continue) ──► staged ──(Station finishes)──► current ──► Dispatch / Observe / Handle
 Produce(e, Defer)    ──► staged ──(Station finishes)──► next ──(end of tick)──► current (next tick)
                                   end of tick: current is cleared
```

1. **Produce:** `m_Out.Produce(Rail::CreateTicket(event), order)` queues an event.
   - `EventOrder::Continue` (the default) stages the event. It becomes visible once the producing Station's `OnAttach` or `OnTick` returns, so Stations later in the **same tick** can see it.
   - `EventOrder::Defer` also stages the event. Once the producing Station returns, it moves to the next-tick list and is held back until the **next tick**.
2. **Commit:** After each Station runs, the Network moves staged `Continue` events into the current list and staged `Defer` events into the next-tick list.
3. **Read:**
   - `Dispatch()` returns a lazy range of `EventRef<T>` over current events that have not been handled yet. Use it to change or handle events.
   - `Observe()` returns a lazy range of `const T*` over the same events. It is read-only and has no side effects.
4. **Handle:** `Handle()` hides an event from every Station that runs afterwards. It takes effect when the Station's turn ends, so the handling Station still sees the event for the rest of its turn.
5. **Clear:** At the end of the tick, current events are dropped and deferred events become the current events for the next tick.

If a Station's constructor or `OnAttach()` throws, every event it staged is discarded, the error is logged, and the Station is not added.

---

## Running and stopping a network

`Network::Tick(dt)` runs one tick. A real-time program usually ticks until the network stops:

```cpp
double lastTime = glfwGetTime();
while (network.IsRunning())
{
    double now = glfwGetTime();
    network.Tick(now - lastTime);
    lastTime = now;
}
```

There are two ways to stop:

- **From outside:** call `network.Exit()`.
- **From a Station:** produce a `Rail::NetworkEvents::Exit` event through an `Output<Rail::NetworkEvents::Exit>`. At the end of that tick the Network calls `Exit()`, even if another Station handled the event.

`IsRunning()` then returns `false`. Stopping doesn't detach anything: `OnDetach()` runs for every Station, in reverse order, when the `Network` is destroyed.

---

## API reference

### `Rail::Network`

| Member | Description |
| --- | --- |
| `void CreateRailing(std::function<void(NetworkRailing&)> fn)` | Calls `fn` so you can register Stations, then validates the railing (see [Ports and validation](#ports-and-validation)). |
| `void Tick(double dt)` | Runs `OnTick(TickContext)` on each active Station in insertion order, commits events after each one, checks for `NetworkEvents::Exit`, then clears the event store. |
| `bool IsRunning() const` | `true` until `Exit()` is called or an `Exit` event is produced. |
| `void Exit()` | Marks the network as stopped. |
| `~Network()` | Calls `OnDetach()` on every Station in reverse order. An exception from one Station is logged and doesn't stop the others. |

### `Rail::NetworkRailing`

| Member | Description |
| --- | --- |
| `template <Concept::IsStation T, typename... Args> void AddStation(Args&&... args)` | Creates a `T` from `args`, connects it to the event store, calls `OnAttach()`, commits any events it produced, and appends it to the Station list. `T` must be constructible from `args`, which is checked at compile time. If `T` is already registered, logs a warning and ignores the call. If construction or `OnAttach()` throws, discards the staged events, logs an error and does not add the Station. |

Constructor arguments let a Station take non-Rail data, such as a window size or a reference to an existing object:

```cpp
railing.AddStation<GLFWStation>(1920, 1080);
```

### `Rail::Station`

| Member | Description |
| --- | --- |
| `virtual void OnAttach()` | Called once when the Station is added. |
| `virtual void OnTick(TickContext tick)` | Called once per tick while the Station is active. |
| `virtual void OnDetach()` | Called once when the Network is destroyed. |
| `std::string_view GetName() const` | The Station's type name, for example `"MyGame::Physics"`. Set when the Station is added; empty before that. |
| `Activate()` / `Deactivate()` / `Toggle()` / `IsActive()` | Control whether the Station runs during `Tick()`. |

### `Rail::Input<T>`

| Member | Description |
| --- | --- |
| `Input(Station* station)` | Registers the port with its Station. Declare it as a member: `Rail::Input<T> m_In{this};`. |
| `auto Dispatch()` | A range of `EventRef<T>` over unhandled events of type `T`. |
| `auto Observe() const` | A range of `const T*` over unhandled events of type `T`. Read-only, and never creates or changes anything in the event store. |
| `bool HasEvents() const` | Whether there is at least one unhandled event of type `T`. |
| `std::size_t Count() const` | The number of unhandled events of type `T`. |

### `Rail::Output<T>`

| Member | Description |
| --- | --- |
| `Output(Station* station)` | Registers the port with its Station. Declare it as a member: `Rail::Output<T> m_Out{this};`. |
| `void Produce(Ticket<T>&& ticket, EventOrder order = EventOrder::Continue)` | Queues the event held by `ticket`. |

### `Rail::Ticket<T>` and `Rail::CreateTicket`

| Member | Description |
| --- | --- |
| `Ticket<E> CreateTicket(E event, TicketPriority priority = TicketPriority::Standard)` | Wraps an event in a `Ticket`. Pass an lvalue to copy it in, or use `std::move` / a temporary to move it in. Only accepts types derived from `Rail::Event`. |
| `T Data` | The event. |
| `TicketPriority Priority` | `Low`, `Standard` (the default) or `Express`. |
| `std::string_view Sender`, `std::uint64_t Tick` | Filled in by `Produce` with the producing Station's name and the current tick. |

### `Rail::EventRef<T>`

| Member | Description |
| --- | --- |
| `->`, `*`, `const T&` conversion | Read-only access to the event. |
| `T& Mutable()` | Writable access. Changes are visible to later Stations. |
| `void Handle()` | Marks the event handled, so later Stations' `Dispatch` and `Observe` skip it. |

`Mutable()` and `Handle()` change the event, so they need a non-const `EventRef`. Loop with `for (auto ref : in.Dispatch())` when you call them; `const auto&` works for read-only loops.

### `Rail::TickContext`

| Member | Description |
| --- | --- |
| `std::uint64_t Tick` | The tick number, starting at 0 and increasing by one per `Network::Tick`. |
| `double DeltaTime` | The `dt` passed to `Network::Tick`. |

---

## Logging

`Rail::LogType` has six levels: `Log`, `Info`, `Warn`, `Fatal`, `Validation` and `Error`. Rail sends every message to the callback set with `Rail::SetLogCallback`. The callback is global to the process, so set it once, before creating a `Network`. Your callback decides what to do with each level, such as print it, ignore it or abort. If no callback is set, logging does nothing.

```cpp
Rail::SetLogCallback(
    [](Rail::LogType type, const char* msg)
    {
        if (type == Rail::LogType::Error)
        {
            std::print("ERROR: {}\n", msg);
            std::exit(EXIT_FAILURE);
        }
        std::print("{}\n", msg);
    }
);
```

Rail provides the `RAIL_LOG`, `RAIL_INFO`, `RAIL_WARN`, `RAIL_FATAL`, `RAIL_VALIDATION` and `RAIL_ERROR` macros, which take `std::format`-style arguments. The library uses them internally, and your Stations can use them too (`RAIL_LOG` is intended for user output, as in the example).

`RAIL_ASSERT(condition, fmt, ...)` logs a `Validation` message and calls `std::exit(EXIT_FAILURE)` if `condition` is false. In builds with `NDEBUG` defined (usually Release), `RAIL_ASSERT` does nothing.

---

## Benchmarks

`example/Benchmark` times `Network::Tick` for common Station layouts: throughput, fan-out to observers, a multi-stage pipeline, deferred events, large move-only payloads and idle Stations. Build it in Release for meaningful numbers:

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target RailExample_Benchmark
./build-release/example/Benchmark/Benchmark [ticks] [runs]
```

Each scenario builds a fresh network, ticks it 100 times to warm up, then times 2000 ticks. This is repeated 5 times, and the best and median time per tick are reported. Numbers depend on the machine, so compare runs taken on the same machine.

### Before parallelism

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

Idle Stations cost 3.9 ns each per tick. The raw output is in [`example/Benchmark/Results.md`](example/Benchmark/Results.md).

---

## Project layout

```
Rail/
├── CMakeLists.txt            # Rail static library, RAIL_BUILD_* options (ON when top level)
├── example/
│   ├── CMakeLists.txt        # rail_add_example(), picks up every example folder
│   ├── Basic/                # Four-Station pipeline (see walkthrough above)
│   ├── GLFW/                 # Key presses as events, Exit from a Station
│   └── Benchmark/
│       ├── Main.cpp          # Tick benchmarks
│       └── Results.md        # Recorded results
├── test/                     # GoogleTest suite
└── src/
    ├── Rail.h                # Single include for the whole library
    └── Rail/                 # Library headers/sources, included as "Rail/..."
        ├── Logging.h             # LogType, log callback, RAIL_* and RAIL_ASSERT macros
        ├── Details/
        │   └── TypeName.h        # Compile-time type names, used for Station and event names
        ├── Event/
        │   ├── Event.h           # Event base type, IsEvent concept
        │   ├── Ticket.h          # Ticket payload and metadata, TicketPriority, CreateTicket
        │   ├── EventBatch.h      # EventSlot, IEventBatch, EventBatch
        │   ├── EventRef.h        # EventRef handle returned by Dispatch
        │   ├── EventStore.h      # EventOrder, EventStore
        │   └── EventStore.cpp
        ├── Network/
        │   ├── Network.h/.cpp    # Network: setup, ticking, running state
        │   ├── NetworkEvents.h   # Built-in events, such as Exit
        │   └── NetworkRailing.h  # Ordered Station registration, validation, shared EventStore
        └── Station/
            ├── Station.h/.cpp    # Station base class, IsStation concept
            ├── TypePool.h        # Input and Output ports
            ├── TypeList.h        # DeclaredType, DepsList
            └── TickContext.h     # TickContext passed to OnTick
```

---

## Current limitations

- **One instance per Station type.** Adding the same type twice logs a warning, and the second call is ignored.
- **Single-threaded.** Stations run one after another on the calling thread.
- **No removal.** Stations can be deactivated, but they cannot be removed from the railing.
- **Ticket metadata isn't delivered yet.** `Produce` fills in `Sender` and `Tick`, and tickets carry a `Priority`, but only the event itself is stored. Reading Stations can't see the metadata, and priority doesn't change the order events are delivered in.
- **Validation ignores deferred events.** A Station that reads events deferred by a later Station is reported as having no writer.
