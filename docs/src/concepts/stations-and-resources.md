# Stations and resource stations

Rail has two kinds of Station. A **Station** does work every tick. A **resource station** keeps long-lived things that
other Stations look up. This page compares them side by side, and lists exactly what each one can override and what
Rail gives it.

## Which one?

Ask: **does other code need this for longer than one tick?**

- **No**: it's a message about now ("this frame's image", "a key was pressed", "the player moved"). A **Station**
  emits it as an event.
- **Yes**: it's a thing that exists for a while ("the device", "the door shader", "the window"). A **resource
  station** stores it.

Many subsystems need both, so they become **two Stations**:

| Subsystem | Resource station: the long-lived part | Station: the per-tick part |
| --- | --- | --- |
| Window | `WindowResources`: the window handle and size | `Input`: polls, emits key and mouse events |
| GPU | `Gpu`: instance, device, queues | `Frame`: acquires an image, emits this frame's state |
| Assets | `Shaders`, `Meshes`, `Textures` | the Stations that draw with them |

## Side by side

| | Station | Resource station |
| --- | --- | --- |
| Derives from | `Rail::Station` | `Rail::ResourceStation<T>`, one per type `T` |
| Is for | doing work every tick | owning things others look up |
| Its own work runs | in `OnTick`, during the tick | in request handlers and `OnAfterTick`, **between** ticks |
| Gives others | events, which last one tick | resources, which last until it removes them |
| Others reach it by | reading its events with a read port | `RAIL_RESOURCES(m_X, T)`, then `m_X.Find(id)` |
| Others ask it for things by | events it reads | `m_X.Request(...)`, handled after the tick |
| Makes other Stations wait | yes: its ports order the schedule | no: lookups never wait |
| Usable in another Station's `OnAttach` | no: there are no events between ticks | yes, if it was added earlier |
| How many | any number, of any type | one per resource type |
| Rail's built-ins | `Self` | `Self`, `Storage`, `Requests` |

## A Station

### What you can override

| Hook | When it runs | Needed? |
| --- | --- | --- |
| constructor | when you call `AddStation`, with its arguments; ports exist but can't be used yet | no |
| `OnAttach()` | once, right after it's added | no |
| `OnTick(Rail::TickContext tick)` | every tick while it's active, on the pool or the main thread | no, but it's where a Station does its work |
| `OnDetach()` | once, when it's removed or the network is destroyed, in reverse add order | no |

### What Rail gives you

| Built-in | What it is |
| --- | --- |
| `Self.Name()`, `Self.IsActive()`, `Self.Activate()`, `Self.Deactivate()`, `Self.Toggle()` | the Station's name, and whether it ticks |
| `RAIL_READ`, `RAIL_MODIFY`, `RAIL_WRITE`, `RAIL_WRITE_DEFER`, `RAIL_WRITE_SHARED` | ports for events |
| `RAIL_DATA` | its own storage that lasts between ticks, with `ParallelForEach` |
| `RAIL_RESOURCES` | access to a resource station's resources |
| `RAIL_MAIN_THREADED()` | run it on the thread that calls `Tick` |

## A resource station

### What you can override

| Hook | When it runs | Needed? |
| --- | --- | --- |
| constructor | when you call `AddStation`; the place to add request handlers | no |
| `OnAttach()` | once, right after it's added: create what others need straight away (a window, a device) | no |
| your request handlers | after a tick, once per request, if you added them with `Requests.Handle` | no |
| `OnAfterTick()` | after every tick, once its requests are handled, while nothing else runs | no |
| `const T* Find(Rail::Id<T>) const` | whenever another Station looks a resource up, from any thread, during a tick | no: by default it looks in `Storage` |
| `OnDetach()` | once, when it's removed or the network is destroyed: free what it owns | no |
| ~~`OnTick`~~ | **can't be overridden**: resource stations don't tick | |

`OnAttach`, request handlers, `OnAfterTick` and `OnDetach` are the only places a resource station may change its
resources. `Find` must only read.

### What Rail gives you

| Built-in | What it is |
| --- | --- |
| `Self` | the same as in every Station |
| `Storage.Set(id, resource)`, `Remove`, `Get`, `Find`, `Contains`, `Size`, `Empty`, `All` | built-in storage, if you don't keep resources yourself |
| `Requests.Handle(handler)`, `Requests.Handle<R>(handler)`, `Requests.Handles<R>()` | opting in to requests |
| `RAIL_WRITE` ports | events it emits between ticks, which every Station sees at the start of the next tick |
| `RAIL_RESOURCES` | access to other resource stations, such as `Gpu` for a `Shaders` station |

Use `RAIL_WRITE`, not `RAIL_WRITE_DEFER`, for its events: they're already sent between ticks, and deferring would push
them a further tick. Don't give it read ports: its code runs after the tick's events are cleared, so anything it needs
to be told should come in as a request.

### Built-in storage or your own

| You keep | Use |
| --- | --- |
| many of the thing, added and removed (shaders, meshes, textures) | the built-in `Storage` |
| exactly one of the thing (the window, the GPU context) | a plain member, returned by your own `Find` |
| a special layout (a pool, an array, a cache that evicts) | your own containers, returned by your own `Find` |

```cpp
// one window: a member and its own Find
class WindowResources : public Rail::ResourceStation<Window>
{
public:
    const Window* Find(Rail::Id<Window> id) const override
    {
        return id == Main ? &m_Window : nullptr;
    }

private:
    static constexpr Rail::Id<Window> Main{"main"};
    Window m_Window;

    void OnAttach() override { m_Window.Handle = glfwCreateWindow(1920, 1080, "Game", nullptr, nullptr); }
    void OnDetach() override { glfwDestroyWindow(m_Window.Handle); }
};
```

## One tick, with both

```
during the tick     Stations run: OnTick, in parallel where their events allow.
                    They read and emit events, Find resources, and queue Requests.
                    Resources don't change.

after the tick      Each resource station, in add order: its request handlers, then OnAfterTick.
                    Nothing else runs, so it can create, load and free freely.

next tick           Every Station sees the new resources, and the events resource stations emitted.
```

## Rules to remember

1. **Add a resource station before the Stations that need it in their `OnAttach`.** By the first `OnTick` everything
   has been added, so order only matters for `OnAttach`. Adding resource stations first also keeps Rail's
   add-order check from warning about the events they emit.
2. **Don't keep a pointer from `Find` for a later tick.** Look it up again, or copy out what you need, such as a raw
   handle.
3. **Requests describe what you want; the resource station creates it.** A request carries names, paths and settings,
   never objects you made yourself, so one owner creates, shares and frees everything.
