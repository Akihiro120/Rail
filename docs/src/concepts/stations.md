# Stations

A Station is one system of your program: input, physics, enemies, audio, a render pass. It derives from
`Rail::Station`, declares ports, and overrides the hooks it needs.

Long-lived things that other Stations look up, such as the window, the GPU device or shaders, belong in a **resource
station** instead. [Stations and resource stations](stations-and-resources.md) compares the two.

```cpp
class Enemies : public Rail::Station
{
public:
    explicit Enemies(int startCount) : m_StartCount(startCount) {}

private:
    RAIL_READ(m_Player, PlayerState);
    RAIL_WRITE(m_Killed, EnemyKilled);
    RAIL_DATA(m_Enemies, Enemy);

    int m_StartCount;

    void OnAttach() override
    {
        for (int i = 0; i < m_StartCount; ++i)
        {
            m_Enemies.Add(Enemy{});
        }
    }

    void OnTick(Rail::TickContext tick) override
    {
        // move, fight, emit kills
    }

    void OnDetach() override
    {
        // save, free resources
    }
};
```

## Adding

```cpp
Enemies* enemies = network.AddStation<Enemies>(50); // arguments go to the constructor
```

`AddStation` returns the Station, or `nullptr` if its constructor or `OnAttach` threw. You can add Stations before the
first tick or between ticks.

## What you can override

Every hook is optional; override the ones you need.

| Hook | When it runs |
| --- | --- |
| constructor | when you call `AddStation`, with its arguments; ports exist but can't be used yet |
| `OnAttach()` | once, right after it's added; it can already emit events, which arrive in the next tick |
| `OnTick(Rail::TickContext tick)` | every tick while the Station is active |
| `OnDetach()` | once, when the Station is removed or the network is destroyed, in reverse add order |

`tick.Number` is the tick number, starting at 0, and `tick.DeltaTime` is the time passed to `Network::Tick`.

Free what a Station owns in `OnDetach`, not in its destructor: `OnDetach` is guaranteed to run in reverse add order, so
a Station always detaches before the Stations it depends on.

## What Rail gives you

| Built-in | What it is |
| --- | --- |
| `Self.Name()` | the Station's type name, such as `"Game::Enemies"` |
| `Self.IsActive()`, `Self.Activate()`, `Self.Deactivate()`, `Self.Toggle()` | whether it ticks |
| `RAIL_READ`, `RAIL_MODIFY`, `RAIL_WRITE`, `RAIL_WRITE_DEFER`, `RAIL_WRITE_SHARED` | [ports](ports.md) for events |
| `RAIL_DATA` | its own storage that lasts between ticks, with [parallel loops](../guides/parallel-loops.md) |
| `RAIL_RESOURCES` | access to a [resource station's](../guides/resources.md) resources |
| `RAIL_MAIN_THREADED()` | run it on the thread that calls `Tick` |

Everything Rail adds to a Station is under `Self`, a port or a macro, so nothing inherited looks like your own code.
Don't name your own members `Self`.

## Active or not

`Self.Activate()`, `Self.Deactivate()` and `Self.Toggle()` switch a Station on and off, and `Self.IsActive()` tells you
which it is; from outside the Station, use `station->Self`. An
inactive Station keeps its data and its place in the order, but doesn't tick. A Station that throws from `OnTick` is
deactivated for you; see [Lifecycle and errors](../guides/lifecycle.md).

## Running on the main thread

Some code must run on the thread that calls `Tick`: window systems, OpenGL contexts, some platform APIs. Mark those
Stations:

```cpp
class Window : public Rail::Station
{
    RAIL_MAIN_THREADED();
    // ...
};
```

They still follow the same ordering rules; Rail just runs them on the calling thread while other Stations run on the
pool.

## What a Station may touch

During `OnTick` a Station may freely use:

- its own members and its `RAIL_DATA`;
- its ports;
- anything that's safe to share between threads (atomics, thread-safe services).

It must not touch another Station's members directly. Rail can only order Stations by what their ports say, so data
shared behind its back is a data race. [Patterns](../design/patterns.md) shows how to share data the safe way.

## How many Stations

Make a Station **per kind of thing**, not per object: one `Enemies` Station owns every enemy, one `Doors` Station every
door. A typical game ends up with 20 to 60 Stations. An idle Station costs about 7 ns per tick.
