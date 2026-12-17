# Ports

A port is how a Station touches events. It declares **which type** and **what the Station does with it**, and that's
all Rail needs to schedule Stations safely.

| Port | Declare | Gives you | Runs |
| --- | --- | --- | --- |
| Read | `RAIL_READ(name, T)` | the unhandled `T`s, as `const T&` | after earlier writers and modifiers of `T` |
| Modify | `RAIL_MODIFY(name, T)` | the unhandled `T`s, to change or handle | after every earlier Station using `T` |
| Write | `RAIL_WRITE(name, T)` | `Emit`, seen by later Stations this tick | after every earlier Station using `T` |
| Deferred write | `RAIL_WRITE_DEFER(name, T)` | `Emit`, seen by every Station next tick | after every earlier Station using `T` |
| Shared write | `RAIL_WRITE_SHARED(name, T)` | `Emit`, alongside other shared writers of `T` | at the same time as other shared writers |

Declare one port per type and role. A Station can have as many ports as it needs.

## Read

```cpp
RAIL_READ(m_Hits, Hit);

for (const Hit& hit : m_Hits)              // every unhandled Hit this tick
{
}

if (m_Hits.Any()) { }                       // is there at least one?
std::size_t count = m_Hits.Count();         // how many
const Hit& third = m_Hits[2];               // by position
const Hit* last = m_Hits.Latest();          // the newest one, or nullptr
const Hit& only = m_Hits.Single();          // exactly one (asserted in debug builds)
```

The port is a range, so it also works with `std::views`:

```cpp
for (const Hit& big : m_Hits | std::views::filter([](const Hit& h) { return h.Amount > 50; }))
{
}
```

`m_Hits.Observe()` gives the same range, if you prefer to name it.

**`Latest()` and `Single()`** are for things that come once per tick: input, the camera, a frame context.
`Single()` asserts in debug builds and doesn't check in release builds, so use `Latest()` wherever the event might be
missing.

## Modify

```cpp
RAIL_MODIFY(m_Hits, Hit);

for (auto hit : m_Hits)          // each one is a Rail::EventRef<Hit>
{
    float amount = hit->Amount;  // read through -> or *
    hit.Mutable().Amount *= 0.5f; // change it
    if (amount < 1.0f)
    {
        hit.Handle();            // hide it from every later Station
    }
}
```

Events marked [`RAIL_READ_ONLY()`](events.md#read-only-events) can't have a modify port; it doesn't compile.

`Mutable()` is deliberately explicit, so the places that change events stand out. `Handle()` takes effect when the
Station finishes its tick: later Stations don't see the event, but the rest of this Station's loop still does.
`m_Hits.Dispatch()` gives the same range.

## Write

```cpp
RAIL_WRITE(m_Hits, Hit);

m_Hits.Emit({.Target = id, .Amount = 10.0f});
```

Events are committed when the Station's tick finishes, so a Station never sees its own writes in the same tick. If the
Station throws, its events from that tick are thrown away.

## Deferred write

```cpp
RAIL_WRITE_DEFER(m_Respawn, Respawn);

m_Respawn.Emit({.Player = id}); // arrives at the start of the next tick
```

Use it to send events **backwards** (to a Station added earlier) and to break cycles: if A reads what B writes and B
reads what A writes, one of them must defer.

## Shared write

```cpp
RAIL_WRITE_SHARED(m_Draws, DrawList);
```

Several Stations writing one type normally run one after the other. Shared writers run at the same time, and their
events still come out in add order. See [Many Stations writing one type](../guides/shared-writes.md).

## Ports without the macros

The macros only save typing. These are the same:

```cpp
RAIL_READ(m_Hits, Hit);
Rail::Read<Hit> m_Hits{this};
```

The classes are `Rail::Read<T>`, `Rail::Modify<T>`, `Rail::Write<T>`, `Rail::WriteDefer<T>` and
`Rail::WriteShared<T>`.

## Choosing a port

- You only look at the events: **Read**.
- You change them or stop later Stations from seeing them: **Modify**.
- You produce them for Stations added after you: **Write**.
- You produce them for Stations added before you, or for next tick: **Deferred write**.
- Many Stations produce the same type and should run in parallel: **Shared write**.
