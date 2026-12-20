# Patterns

Rail can only keep Stations safe and parallel if every bit of shared data goes through ports. These patterns are how
to structure a program so that it does.

## One owner per piece of data

Every piece of state belongs to exactly one Station: enemies to `Enemies`, physics bodies to `Physics`, GPU buffers to
the renderer. It's kept in that Station's members or `RAIL_DATA`, and only that Station changes it, only inside its own
`OnTick`.

There's no global registry that every Station reaches into. Rail can't see accesses that don't go through ports, so
two Stations using one shared object could run on different threads at the same time.

## Resources have their own category

Long-lived things such as shaders, textures and item definitions are better as [resources](../guides/resources.md)
than as views: a resource station owns them, any Station looks them up during a tick, and requests are applied between
ticks, so they never add dependencies between Stations. The view pattern below is for data that changes every tick,
such as a physics world.

## Read through views

When others need to read a Station's data, the owner emits a **view**: an event holding a `const` pointer to it.

```cpp
struct PhysicsView
{
    const PhysicsWorld* World = nullptr;
};

class Physics : public Rail::Station
{
    RAIL_WRITE(m_View, PhysicsView);
    PhysicsWorld m_World;

    void OnTick(Rail::TickContext tick) override
    {
        m_World.Step(static_cast<float>(tick.DeltaTime));
        m_View.Emit({.World = &m_World}); // after the last change this tick
    }
};

class Enemies : public Rail::Station
{
    RAIL_READ(m_Physics, PhysicsView);

    void OnTick(Rail::TickContext tick) override
    {
        const PhysicsView* physics = m_Physics.Latest();
        if (!physics)
        {
            return; // Physics didn't run this tick
        }

        auto hit = physics->World->Raycast(from, to); // a const query: safe from many Stations at once
    }
};
```

This is safe without locks because:

- readers of the view are scheduled after the owner;
- the owner changes its data only in its own `OnTick`, which has finished by then;
- the owner doesn't run again until the next tick, when the readers are done.

### Views last one tick

- **Don't keep the pointer** in a member for later. Next tick the data may have moved.
- **Never emit a view with `RAIL_WRITE_DEFER`.** It would arrive after the owner changed the data again.
- **Make the pointer `const`**, so the compiler stops readers from changing the data, and mark the view
  `RAIL_READ_ONLY()`, so no Station can change or handle the view itself.
- **Handle a missing view.** If the owner throws, it's deactivated and stops emitting it.

Views are worth it for large data read by many Stations: a physics world, a navigation mesh, a resource table. For
small or per-tick data, send the data itself in the event.

## Change through requests

Other Stations never change the owner's data. They ask:

```cpp
struct DamageEnemy
{
    EntityId Target = 0;
    float Amount = 0;
};

// in a weapon Station
m_Damage.Emit({.Target = hit.Id, .Amount = 25.0f});

// in Enemies, the owner
for (const DamageEnemy& damage : m_Damage)
{
    if (Enemy* enemy = Find(damage.Target))
    {
        enemy->Health -= damage.Amount;
    }
}
```

The owner applies requests in its own tick, so its data only ever changes in one place, at a known time.

## Refer to things by ID

Store an ID, never a pointer into another Station's data, and look it up through the owner's view or send it in a
request. An ID that finds nothing means the thing is gone, which is safe; a stale pointer isn't.

```cpp
using EntityId = std::uint64_t;

inline EntityId NewEntityId()
{
    static std::atomic<EntityId> next{1}; // an atomic is safe to share, so any Station can make IDs
    return next++;
}
```

If IDs can be reused, add a generation number, so an old ID doesn't silently point at a new object.

## Broadcast, and let the owner act

Events about an ID can go to every Station. The one that owns that ID acts, and the rest ignore it:

```cpp
// Interaction raycasts and reports what the player used
m_Used.Emit({.Actor = player, .Target = hit->Id});

// Doors and Items both read Interacted; each only reacts to its own IDs
for (const Interacted& use : m_Used)
{
    auto door = m_Doors.find(use.Target);
    if (door == m_Doors.end())
    {
        continue; // not a door
    }
    // open it
}
```

Interaction doesn't need to know what a door is, and adding a new interactable kind needs no change to it.

## Break cycles with a deferred write

If A reads what B writes and B reads what A writes, one of them must come first, and it can't see the other's events
this tick. Make the later one's write deferred, so it arrives next tick:

```cpp
// Enemies (added first) reads DamageEnemy; Projectiles (added later) reads EnemyView and writes DamageEnemy
RAIL_WRITE_DEFER(m_Damage, DamageEnemy); // in Projectiles: damage applies next tick
```

## One Station per kind of thing

`Doors` owns every door, `Enemies` every enemy. Variants (a locked door, a key, a potion) are data in that Station,
not new Stations. A Station per object would mean thousands of Stations writing the same events, which would run one
after the other anyway.

Make a new Station for a new **kind** of behaviour, a shared **service** (physics, audio, interaction), or a **render
pass**.

## Keep blocking work off the tick

A Station that waits on a disk, a socket or a slow query stalls every Station that depends on it. Do that work on your
own thread, put the results in a thread-safe queue, and have a Station empty the queue into events each tick.
