# Events

An event is a piece of data one Station sends to others. **Any class that can be moved is an event.** It needs no base
class and no registration.

```cpp
struct Damage
{
    std::uint64_t Target = 0;
    float Amount = 0;
};

struct Texture
{
    std::vector<std::byte> Pixels; // events can own memory
};

struct Connection
{
    std::unique_ptr<Socket> Socket; // and can be move-only
};
```

`int`, pointers, references and `const` types aren't events; wrap them in a struct. Inheriting the old `Rail::Event`
base still works, so older code keeps compiling.

## Emitting

A Station emits through a write port. `Emit` takes the event by value, so you can build it in place:

```cpp
m_Damage.Emit({.Target = enemy, .Amount = 10.0f});
m_Damage.Emit(Damage{enemy, 10.0f});
m_Damage.Emit(std::move(prepared));
```

Events are moved into Rail and never copied.

## Lifetime: one tick

An event lives until the end of the tick it was emitted in. Every Station that runs after the writer in that tick can
see it; then it's gone.

- **To keep data between ticks**, store it in a Station (a member or a [`RAIL_DATA`](../guides/parallel-loops.md)).
- **To send something to the next tick**, emit it through a deferred port (`RAIL_WRITE_DEFER`). It arrives at the start
  of the next tick, before anything else is emitted, and every Station can see it.

## Handled events

A Station with a modify port can **handle** an event. Handled events are hidden from every Station that runs after
the one that handled them, and from [listeners](../guides/changing-the-network.md#listeners). Use it for events only
one Station should act on, such as a click that the UI consumed before the game saw it.

## Read-only events

Some events are facts that nobody should change after they're sent: the camera for this frame, the input state, a
view of another Station's data. Mark them read-only:

```cpp
struct CameraState
{
    RAIL_READ_ONLY();
    glm::mat4 ViewProj;
};
```

Read ports and every kind of write port work as usual, but a modify port for the type doesn't compile, so no Station
can change it or handle it. The error names the cause:

```
error: constraints not satisfied for class template 'Modify' [with T = CameraState]
note: because '!IsReadOnlyEvent<CameraState>' evaluated to false
```

The marker is a type alias, so the event stays a plain struct and `{.ViewProj = ...}` still works.

## Choosing event types

- **One type per meaning.** `PlayerMoved` and `EnemyMoved` are better than one `Moved` with a flag, because Rail
  schedules by type: Stations that only care about enemies don't wait for the player.
- **Plain data.** Events are messages: IDs, positions, amounts. Keep big shared state in its owning Station and send a
  [view](../design/patterns.md#read-through-views) instead of copying it.
- **Many producers of one type** (draw lists, sounds, debug lines) should use
  [`RAIL_WRITE_SHARED`](../guides/shared-writes.md).
