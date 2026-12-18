# Many Stations writing one type

Some event types have many producers: draw lists, sounds to play, debug lines, damage. With `RAIL_WRITE`, every pair of
Stations writing the same type conflicts, so they run **one after the other**:

```
Doors (writes Draws) -> Enemies (writes Draws) -> Items (writes Draws) -> Renderer
```

With `Rail::EnableRailLogs(Rail::LogType::Info)`, Rail tells you on the first tick:

```
INFO   rail  Doors (#3) and Enemies (#4) both write Draws, so they run one after the other. Use RAIL_WRITE_SHARED in both,
             or give each its own event type, if they should run in parallel
```

## `RAIL_WRITE_SHARED`

Shared writers of a type don't conflict with each other, so they run at the same time:

```cpp
struct Draws
{
    std::vector<DrawItem> Items;
};

class Doors : public Rail::Station
{
    RAIL_WRITE_SHARED(m_Draws, Draws);
    // ...
};

class Enemies : public Rail::Station
{
    RAIL_WRITE_SHARED(m_Draws, Draws);
    // ...
};

class Renderer : public Rail::Station
{
    RAIL_READ(m_Draws, Draws); // one port, every Station's draws

    void OnTick(Rail::TickContext tick) override
    {
        for (const Draws& draws : m_Draws)
        {
            // ...
        }
    }
};
```

## The order is still the add order

Shared writers finish in whatever order the threads allow, but their events end up in the order the Stations were
**added**, exactly as if they had run one at a time. The Renderer above always sees the doors' draws before the
enemies', on any number of threads, every run.

Events emitted in `OnAttach` and deferred events still come first, as with any other port.

## What still waits

Shared writing only frees shared writers from each other. Everything else stays ordered:

- A Station that **reads or modifies** the type waits for every shared writer added before it.
- A **plain writer** of the type is ordered against shared writers by add order.
- A Station that **reads the type it share-writes** still waits for the other shared writers, so what it reads doesn't
  depend on timing.

## The alternative: one type per writer

If you want the renderer to know where each list came from, or to treat them differently, give each writer its own
type with a tag:

```cpp
template <typename Source>
struct Draws
{
    std::vector<DrawItem> Items;
};

struct FromDoors {};
struct FromEnemies {};

RAIL_WRITE(m_Draws, Draws<FromDoors>);   // in Doors
RAIL_WRITE(m_Draws, Draws<FromEnemies>); // in Enemies
```

Different types don't conflict either, but the reader needs one port per type.
