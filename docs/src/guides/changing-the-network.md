# Changing the network

Stations can be added and removed while the program runs, for levels that load and unload, debug tools you open and
close, or switching renderer at runtime.

## Adding Stations

`AddStation` works before the first tick and between ticks. It returns the Station, so you can keep it:

```cpp
LevelGeometry* level = network.AddStation<LevelGeometry>("forest.level");
if (!level)
{
    // its constructor or OnAttach threw; the error is in the log
}
```

The new Station joins the order at the end, and its `OnAttach` events arrive in the next tick.

## Removing Stations

```cpp
network.RemoveStation(level);              // one Station
network.RemoveStation<DebugOverlay>();     // every Station of that type
```

- `OnDetach` runs, and the Station stops ticking.
- The rest keep their order, and the schedule is rebuilt on the next tick.
- Events it already emitted, including deferred ones for the next tick, are still delivered.
- Removing a Station that isn't in the network logs a warning.

**Remove Stations between ticks or from a listener, never from inside a tick.** Debug builds assert if you try.

## Listeners

Stations can't reach the network directly, because they run on worker threads in the middle of a tick. Instead, a
Station emits an event, and a **listener** acts on it after the tick.

```cpp
struct RemoveMe
{
    Rail::Station* Station = nullptr;
};

network.AddListener([](Rail::Network& network, const RemoveMe& request) {
    network.RemoveStation(request.Station);
});
```

```cpp
class Pickup : public Rail::Station
{
    RAIL_WRITE(m_Remove, RemoveMe);

    void OnTick(Rail::TickContext tick) override
    {
        if (Collected())
        {
            m_Remove.Emit({.Station = this});
        }
    }
};
```

### When listeners run

After every Station has finished the tick, on the thread that calls `Tick`. Nothing else is running, so a listener can
safely:

- add or remove Stations;
- call `Exit()`;
- add more listeners (they start with the next tick).

A listener can't call `Tick`; debug builds assert.

### What they receive

- Every **unhandled** event of their type from that tick, once each. Handled events are skipped.
- Deferred events, on the tick they arrive.
- Listeners of the same type run in the order they were added.

### The event type

It comes from the listener's second parameter. A generic lambda has no type to read, so name it:

```cpp
network.AddListener<RemoveMe>([](Rail::Network& network, const auto& request) { /* ... */ });
```

Plain functions work too: `network.AddListener(&OnRemoveMe);`.

### Other details

- A type with a listener counts as read, so writing it isn't reported as "no other station reads it".
- Stations a listener adds emit their `OnAttach` events for the next tick, like any Station added between ticks.
- If a listener throws, Rail logs an error and carries on with the next listener.

## Examples of listener events

| Event | Listener does |
| --- | --- |
| `RemoveMe{this}` | `network.RemoveStation(e.Station)` |
| `LoadLevel{"forest"}` | remove the old level's Stations, add the new ones |
| `SwitchRenderer{Api::Vulkan}` | remove the current renderer, add the other |
| `QuitToDesktop{}` | `network.Exit()` |
