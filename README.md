# Rail

Rail is a small **C++23 event-passing framework**. You split your program into independent systems called **Stations**. You attach them to a **Network**, and they talk to each other only through typed **Events**. Stations never call each other directly.

Each call to `Network::Tick()` runs every active Station once, **in the order the Stations were added**. During its turn, a Station can:

- **produce** new events,
- **read** events produced by earlier Stations in the same tick, or deferred from the previous tick,
- **change** those events for the Stations that run after it, and
- **consume** events by marking them handled, so later Stations no longer see them.

---

## Contents

- [Quick start](#quick-start)
- [Example walkthrough](#example-walkthrough)
- [Core concepts](#core-concepts)
- [Event lifecycle](#event-lifecycle)
- [API reference](#api-reference)
- [Logging](#logging)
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

Building Rail directly builds the library, the examples and the tests. The `build/` directory is git-ignored:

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
| `RAIL_BUILD_EXAMPLES` | `ON` when Rail is the top-level project, otherwise `OFF` | Builds every example project in `example/`. |
| `RAIL_BUILD_TESTS` | `ON` when Rail is the top-level project, otherwise `OFF` | Builds the GoogleTest suite in `test/`. GoogleTest is downloaded on configure. |

Either option can be overridden, for example `-DRAIL_BUILD_TESTS=OFF`.

### Adding an example

Each folder in `example/` that contains a `CMakeLists.txt` is built as its own example. To add one, create a folder, for example `example/MyExample/`, with your sources and a one-line `CMakeLists.txt`:

```cmake
rail_add_example(MyExample Main.cpp)
```

`rail_add_example(<name> <sources>...)` creates a `RailExample_<name>` target linked against Rail, and outputs it to `build/example/<name>/<name>`. Re-run `cmake -S . -B build` once so the new folder is picked up.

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

Derive from `Rail::Station` and override one or both of these hooks:

- `OnAttach()` runs once, when the Station is added.
- `OnTick(TickContext)` runs on every tick.

**Producer** emits three `Ping` events when it is attached. Events are wrapped in a `Rail::Ticket` with `Rail::CreateTicket`, which lets you either copy an existing event in or move it in. The events are committed straight away, so they are ready for the first tick.

```cpp
class Producer : public Rail::Station
{
public:
    virtual void OnAttach() override
    {
        // copy an existing event into the ticket
        Ping ping = {
            .x = 32,
        };
        Produce(Rail::CreateTicket(ping));

        // move an existing event into the ticket
        Ping ping2 = {
            .x = 19,
        };
        Produce(Rail::CreateTicket(std::move(ping2)));

        // construct the event in place
        Produce(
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
    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : Dispatch<Ping>())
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
    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : Dispatch<Ping>())
        {
            RAIL_LOG("After: {}", ping->x);
            ping.Handle();
        }
    }
};
```

**Validator** acts as a sanity check. Reader already handled every `Ping`, so `Dispatch<Ping>()` returns nothing here and the error is never logged.

```cpp
class Validator : public Rail::Station
{
public:
    virtual void OnTick(Rail::TickContext tick) override
    {
        for (const auto& ping : Dispatch<Ping>())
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
Before: 32
Before: 19
Before: 16
After: 64
After: 38
After: 32
```

The first seven lines come from Rail's own logging. The last six come from the Stations through `RAIL_LOG`. Everything is routed through the same callback:

| Step | Station | Sees `Ping.x` | Action | `Ping.x` afterwards |
| --- | --- | --- | --- | --- |
| Attach | Producer | — | Produces `Ping{32}`, `Ping{19}`, `Ping{16}` | 32, 19, 16 |
| Tick | Doubler | 32, 19, 16 | Logs `Before: …`, doubles | 64, 38, 32 |
| Tick | Reader | 64, 38, 32 | Logs `After: …`, calls `Handle()` | 64, 38, 32 (handled) |
| Tick | Validator | *(nothing)* | — | — |

At the end of the tick, the event store is cleared and the `Ping` events are discarded.

---

## Core concepts

| Concept | Description |
| --- | --- |
| `Rail::Network` | Top-level object. It owns the railing, runs ticks, and holds the log callback. |
| `Rail::NetworkRailing` | Holds the ordered list of Stations and the shared `EventStore`. You fill it inside `Network::CreateRailing`. |
| `Rail::Station` | Base class for your systems. Override `OnAttach()` and/or `OnTick(TickContext)`. |
| `Rail::Event` | Base struct for event types. |
| `Rail::Ticket<T>` | Payload wrapper passed to `Produce`. Build one with `Rail::CreateTicket(event)`. |
| `Rail::EventStore` | Type-erased storage with one `EventBatch<T>` per event type, created the first time a type is produced or dispatched. |
| `Rail::EventBatch<T>` | Holds the staged, current and next-tick events for one event type. |
| `Rail::EventRef<T>` | The handle `Dispatch<T>()` gives you for each event. It provides read access, write access through `Mutable()`, and consumption through `Handle()`. |

---

## Event lifecycle

```
 Produce(e, Continue) ──► staged ──(Station finishes)──► current ──► Dispatch / Handle
 Produce(e, Defer)    ──► staged ──(Station finishes)──► next ──(end of tick)──► current (next tick)
                                   end of tick: current is cleared
```

1. **Produce:** `Produce(Rail::CreateTicket(event), order)` queues an event.
   - `EventOrder::Continue` (the default) stages the event. It becomes visible once the producing Station's `OnAttach` or `OnTick` returns, so Stations later in the **same tick** can see it.
   - `EventOrder::Defer` also stages the event. Once the producing Station returns, it moves to the next-tick list and is held back until the **next tick**.
2. **Commit:** After each Station runs, the Network moves staged `Continue` events into the current list and staged `Defer` events into the next-tick list.
3. **Dispatch:** `Dispatch<T>()` returns a lazy range over current events of type `T` that have not been handled yet.
4. **Handle:** `Handle()` hides an event from every Station that runs afterwards.
5. **Clear:** At the end of the tick, current events are dropped and deferred events become the current events for the next tick.

If a Station's `OnAttach()` throws, every event it staged is discarded, the error is logged, and the Station is not added.

---

## API reference

### `Rail::Network`

| Member | Description |
| --- | --- |
| `void CreateRailing(std::function<void(NetworkRailing&)> fn)` | Calls `fn` so you can register Stations. |
| `void Tick(double dt)` | Runs `OnTick(TickContext)` on each active Station in insertion order, commits events after each one, then clears the event store. |

### `Rail::NetworkRailing`

| Member | Description |
| --- | --- |
| `template <Concept::IsStation T> void AddStation()` | Creates a `T`, connects it to the event store, calls `OnAttach()`, commits any events it produced, and appends it to the Station list. If `T` is already registered, logs a warning and ignores the call. If construction or `OnAttach()` throws, discards the staged events, logs an error and does not add the Station. |

### `Rail::Station`

| Member | Description |
| --- | --- |
| `virtual void OnAttach()` | Called once when the Station is added. |
| `virtual void OnTick(TickContext tick)` | Called once per tick while the Station is active. |
| `void Produce(Ticket<T>&& ticket, EventOrder order = Continue)` | Queues the event held by `ticket`. |
| `auto Dispatch<T>()` | Returns a range of `EventRef<T>` over unhandled events of type `T`. If no `T` has ever been produced, the range is empty (an empty batch for `T` is created, and `New event batch created` is logged). |
| `Activate()` / `Deactivate()` / `Toggle()` / `IsActive()` | Control whether the Station runs during `Tick()`. |

`Produce` and `Dispatch` are `protected` and only accept types that satisfy `Concept::IsEvent`. Both assert that the Station has been attached to a railing.

### `Rail::CreateTicket`

| Function | Description |
| --- | --- |
| `Ticket<E> CreateTicket(E event)` | Wraps an event in a `Ticket`. Pass an lvalue to copy it in, or use `std::move` / a temporary to move it in. |

### `Rail::EventRef<T>`

| Member | Description |
| --- | --- |
| `->`, `*`, `const T&` conversion | Read-only access to the event. |
| `T& Mutable()` | Writable access. Changes are visible to later Stations. |
| `void Handle()` | Marks the event handled, so it is skipped by later Stations' `Dispatch`. |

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

`RAIL_ASSERT(condition, fmt, ...)` logs a `Validation` message and calls `std::exit(EXIT_FAILURE)` if `condition` is false.

---

## Project layout

```
Rail/
├── CMakeLists.txt            # Rail static library, RAIL_BUILD_* options (ON when top level)
├── example/
│   ├── CMakeLists.txt        # rail_add_example(), picks up every example folder
│   └── Basic/
│       ├── CMakeLists.txt
│       └── Main.cpp          # Example program (see walkthrough above)
├── test/                     # GoogleTest suite (EventStore, Station, Network)
└── src/
    ├── Rail.h                # Single include for the whole library
    └── Rail/                 # Library headers/sources, included as "Rail/..."
        ├── Logging.h             # LogType, log callback, RAIL_* and RAIL_ASSERT macros
        ├── Event/
        │   ├── Event.h           # Event base type, IsEvent concept
        │   ├── Ticket.h          # Ticket payload, CreateTicket
        │   ├── EventBatch.h      # EventSlot, IEventBatch, EventBatch
        │   ├── EventRef.h        # EventRef handle returned by Dispatch
        │   ├── EventStore.h      # EventOrder, EventStore
        │   └── EventStore.cpp
        ├── Network/
        │   ├── Network.h/.cpp    # Network: setup and ticking
        │   └── NetworkRailing.h  # Ordered Station registration, shared EventStore
        └── Station/
            └── Station.h/.cpp    # Station base class, Produce / Dispatch, IsStation concept
```

---

## Current limitations

- **One instance per Station type.** Adding the same type twice logs a warning, and the second call is ignored.
- **Single-threaded.** Stations run one after another on the calling thread.
- **No removal.** Stations can be deactivated, but they cannot be removed from the railing.
