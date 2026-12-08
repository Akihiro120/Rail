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

### Build and run

```sh
cmake -S . -B build
cmake --build build
```

This produces a `Rail` executable built from `Main.cpp`, the example below. The `build/` directory is git-ignored.

---

## Example walkthrough

`Main.cpp` builds a four-Station pipeline. One `Ping` event is produced, doubled, read and consumed. A final Station then checks that nothing is left over.

### 1. Define an event

An event is any struct that derives from `Rail::Event`. Rail keeps each event type in its own batch.

```cpp
#include "Event/Event.h"
#include "Network/Network.h"
#include "Station/Station.h"
#include <print>

struct Ping : public Rail::Event
{
    int x;
};
```

### 2. Define the stations

Derive from `Rail::Station` and override one or both of these hooks:

- `OnAttach()` runs once, when the Station is added.
- `OnTick()` runs on every tick.

**Producer** emits a single `Ping` with `x = 32` when it is attached. The event is committed straight away, so it is ready for the first tick.

```cpp
class Producer : public Rail::Station
{
public:
    virtual void OnAttach() override
    {
        Produce(
            Ping{
                .x = 32,
            }
        );
    }
};
```

**Doubler** prints each `Ping` it sees and doubles its value through `Mutable()`. The change is visible to every Station that runs after it.

```cpp
class Doubler : public Rail::Station
{
public:
    virtual void OnTick() override
    {
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("Before: {}\n", ping->x);
            ping.Mutable().x *= 2;
        }
    }
};
```

**Reader** prints the doubled value. It then calls `Handle()`, which consumes the event so later Stations won't receive it.

```cpp
class Reader : public Rail::Station
{
public:
    virtual void OnTick() override
    {
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("After: {}\n", ping->x);
            ping.Handle();
        }
    }
};
```

**Validator** acts as a sanity check. Reader already handled the `Ping`, so `Dispatch<Ping>()` returns nothing here and the message is never printed.

```cpp
class Validator : public Rail::Station
{
public:
    virtual void OnTick() override
    {
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("Ping is not handled?\n");
        }
    }
};
```

### 3. Build the network and tick it

```cpp
int main()
{
    Rail::Network network;
    network.SetLogCallback(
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

    network.Tick();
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
After: 64
```

The first seven lines come from Rail's own logging, routed through the callback. The last two come from the Stations:

| Step | Station | Sees `Ping.x` | Action | `Ping.x` afterwards |
| --- | --- | --- | --- | --- |
| Attach | Producer | — | Produces `Ping{32}` | 32 |
| Tick | Doubler | 32 | Prints `Before: 32`, doubles | 64 |
| Tick | Reader | 64 | Prints `After: 64`, calls `Handle()` | 64 (handled) |
| Tick | Validator | *(nothing)* | — | — |

At the end of the tick, the event store is cleared and the `Ping` is discarded.

---

## Core concepts

| Concept | Description |
| --- | --- |
| `Rail::Network` | Top-level object. It owns the railing, runs ticks, and holds the log callback. |
| `Rail::NetworkRailing` | Holds the ordered list of Stations and the shared `EventStore`. You fill it inside `Network::CreateRailing`. |
| `Rail::Station` | Base class for your systems. Override `OnAttach()` and/or `OnTick()`. |
| `Rail::Event` | Base struct for event types. |
| `Rail::EventStore` | Type-erased storage with one `EventBatch<T>` per event type, created the first time a type is produced or dispatched. |
| `Rail::EventRef<T>` | The handle `Dispatch<T>()` gives you for each event. It provides read access, write access through `Mutable()`, and consumption through `Handle()`. |

---

## Event lifecycle

```
 Produce(e, Continue) ──► staged ──(Station finishes)──► current ──► Dispatch / Handle
 Produce(e, Defer)    ──► next   ──(end of tick)──────► current (next tick)
                                   end of tick: current is cleared
```

1. **Produce:** `Produce(event, order)` queues an event.
   - `EventOrder::Continue` (the default) stages the event. It becomes visible once the producing Station's `OnAttach` or `OnTick` returns, so Stations later in the **same tick** can see it.
   - `EventOrder::Defer` holds the event back until the **next tick**.
2. **Commit:** After each Station runs, the Network moves staged events into the current list.
3. **Dispatch:** `Dispatch<T>()` returns a lazy range over current events of type `T` that have not been handled yet.
4. **Handle:** `Handle()` hides an event from every Station that runs afterwards.
5. **Clear:** At the end of the tick, current events are dropped and deferred events become the current events for the next tick.

---

## API reference

### `Rail::Network`

| Member | Description |
| --- | --- |
| `void SetLogCallback(LogCallback cb)` | Sets the function that receives all log messages. |
| `void CreateRailing(std::function<void(NetworkRailing&)> fn)` | Calls `fn` so you can register Stations. |
| `void Tick()` | Runs `OnTick()` on each active Station in insertion order, commits events after each one, then clears the event store. |

### `Rail::NetworkRailing`

| Member | Description |
| --- | --- |
| `template <T> void AddStation()` | Creates a `T`, connects it to the event store, calls `OnAttach()`, commits any events it produced, and appends it to the Station list. If `T` is already registered, logs a warning and ignores the call. |

### `Rail::Station`

| Member | Description |
| --- | --- |
| `virtual void OnAttach()` | Called once when the Station is added. |
| `virtual void OnTick()` | Called once per tick while the Station is active. |
| `void Produce(T&& event, EventOrder order = Continue)` | Queues an event. |
| `auto Dispatch<T>()` | Returns a range of `EventRef<T>` over unhandled events of type `T`. If no `T` has ever been produced, the range is empty (an empty batch for `T` is created, and `New event batch created` is logged). |
| `Activate()` / `Deactivate()` / `Toggle()` / `IsActive()` | Control whether the Station runs during `Tick()`. |

### `Rail::EventRef<T>`

| Member | Description |
| --- | --- |
| `->`, `*`, `const T&` conversion | Read-only access to the event. |
| `T& Mutable()` | Writable access. Changes are visible to later Stations. |
| `void Handle()` | Marks the event handled, so it is skipped by later Stations' `Dispatch`. |

---

## Logging

`Rail::LogType` has five levels: `Info`, `Warn`, `Fatal`, `Validation` and `Error`. Rail sends every message to the callback set with `Network::SetLogCallback`. Your callback decides what to do with each level, such as print it, ignore it or abort. If no callback is set, logging does nothing.

```cpp
network.SetLogCallback(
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

The library logs internally with the `RAIL_INFO`, `RAIL_WARN`, `RAIL_FATAL`, `RAIL_VALIDATION` and `RAIL_ERROR` macros, which take `std::format`-style arguments.

---

## Project layout

```
Rail/
├── CMakeLists.txt
├── Main.cpp                  # Example program (see walkthrough above)
└── src/
    ├── Logging.h             # LogType, log callback, RAIL_* macros
    ├── Event/
    │   ├── Event.h           # Event base type
    │   ├── EventStore.h      # EventSlot, EventBatch, EventRef, EventStore
    │   └── EventStore.cpp
    ├── Network/
    │   ├── Network.h/.cpp    # Network: setup and ticking
    │   └── NetworkRailing.h  # Ordered Station registration, shared EventStore
    └── Station/
        └── Station.h/.cpp    # Station base class, Produce / Dispatch
```

---

## Current limitations

- **One instance per Station type.** Adding the same type twice logs a warning, and the second call is ignored.
- **Single-threaded.** Stations run one after another on the calling thread.
- **No removal.** Stations can be deactivated, but they cannot be removed from the railing.
