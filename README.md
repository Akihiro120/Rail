# Rail

Rail is a small C++23 event-passing framework. Systems, called **Stations**, are attached to a **Network**. Each tick, the Network runs every active Station. Stations talk to each other only through typed **Events**. A Station can produce events, read events another Station produced, change them, or mark them as handled so later Stations skip them.

## Concepts

| Concept | Description |
| --- | --- |
| `Rail::Network` | Top-level object. Owns the railing, runs ticks, and holds the log callback. |
| `Rail::NetworkRailing` | Holds the Stations and the shared `EventStore`. You fill it through `Network::CreateRailing`. |
| `Rail::Station` | Base class for your systems. Override `OnAttach()` and `OnTick()`. |
| `Rail::Event` | Base struct for event types. Derive from it and add your own fields. |
| `Rail::EventStore` | Type-erased storage, with one `EventBatch<T>` per event type. |
| `Rail::EventRef<T>` | What `Dispatch<T>()` returns for each event. Gives read access, `Mutable()` for write access, and `Handle()` to consume the event. |

### Event lifecycle

1. **Produce:** `Produce(event, order)` adds an event of type `T`.
   - `EventOrder::Continue` (the default) stages the event. It becomes visible once the producing Station finishes its `OnTick` (or `OnAttach`), so Stations later in the same tick can see it.
   - `EventOrder::Defer` holds the event back until the **next** tick.
2. **Commit:** After each Station runs, the Network moves staged events into the current event list.
3. **Dispatch:** `Dispatch<T>()` returns a lazy range over the current events of type `T` that are not handled yet.
4. **Handle:** Calling `Handle()` on an event hides it from every Station that runs after this one.
5. **Clear:** At the end of a tick, current events are dropped and deferred events become the next tick's current events.

### Station activity

You can turn a Station off or on with `Deactivate()`, `Activate()` and `Toggle()`. `IsActive()` reports its state. `Network::Tick()` skips inactive Stations.

### Logging

Rail logs through a callback you supply with `Network::SetLogCallback`. It receives a `Rail::LogType` (`Info`, `Warn`, `Fatal`, `Validation`, `Error`) and a message. If you don't set a callback, Rail logs nothing.

## Example

```cpp
#include "Event/Event.h"
#include "Network/Network.h"
#include "Station/Station.h"
#include <print>

struct Ping : public Rail::Event
{
    int x;
};

class Producer : public Rail::Station
{
public:
    void OnAttach() override
    {
        Produce(Ping{ .x = 32 });
    }
};

class Doubler : public Rail::Station
{
public:
    void OnTick() override
    {
        for (const auto& ping : Dispatch<Ping>())
        {
            ping.Mutable().x *= 2;
            ping.Handle(); // later stations will no longer see this event
        }
    }
};

int main()
{
    Rail::Network network;
    network.SetLogCallback(
        [](Rail::LogType, const char* msg) { std::print("{}\n", msg); }
    );

    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<Doubler>();
        }
    );

    network.Tick();
}
```

`Main.cpp` has a fuller example with three Stations that pass a `Ping` event along the chain.

## Building

Requirements:

- CMake 3.25 or newer
- A compiler with C++23 support, including `<print>` (for example MSVC 19.37+, GCC 14+ or Clang 18+ with libc++)

```sh
cmake -S . -B build
cmake --build build
```

This builds the `Rail` executable from `Main.cpp`. The `build/` directory is git-ignored.

## Project layout

```
Rail/
├── CMakeLists.txt
├── Main.cpp                  # Example / sandbox program
└── src/
    ├── Logging.h             # Log types, callback and RAIL_* macros
    ├── Event/
    │   ├── Event.h           # Event base type
    │   ├── EventStore.h      # EventSlot, EventBatch, EventRef, EventStore
    │   └── EventStore.cpp
    ├── Network/
    │   ├── Network.h/.cpp    # Network: ticking and setup
    │   └── NetworkRailing.h  # Station registration and the shared EventStore
    └── Station/
        └── Station.h/.cpp    # Station base class, Produce / Dispatch
```

## Current limitations

- Stations are stored in an `std::unordered_map` keyed by type, so their order within a tick is **not** guaranteed to match the order they were added.
- You can add each Station type only once. Adding the same type again logs a warning and is ignored.
- Calling `Dispatch<T>()` for an event type that has never been produced is not guarded yet.
