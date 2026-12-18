# How a tick runs

`network.Tick(dt)` runs every active Station once. This page explains in what order, and what runs at the same time.

## The order rule

**Every Station behaves as if the Stations ran one at a time, in the order they were added.** A Station sees what
earlier Stations wrote, changed and handled this tick, and never what later Stations did.

That rule decides every result. Threads only decide how long it takes.

## Conflicts decide what waits

Two Stations **conflict** when they use the same event type and at least one of them does more than read it. A
Station waits for every earlier Station it conflicts with. Stations that don't conflict run at the same time on the
thread pool.

| Station A | Station B, added later | Same type? | Result |
| --- | --- | --- | --- |
| Read `T` | Read `T` | yes | run together |
| Write `T` | Read `T` | yes | B waits for A |
| Read `T` | Write `T` | yes | B waits for A, and A never sees B's events |
| Modify `T` | Modify `T` | yes | B waits for A |
| Shared write `T` | Shared write `T` | yes | run together |
| Write `T` | Read `U` | no | run together |

Here's a small network:

```
Window (main thread) --KeyPressed--> Player --PlayerMoved--> Audio
                     --KeyPressed--> UI                  --PlayerMoved--> Renderer (main thread)
```

`Player` and `UI` both only read `KeyPressed`, so they run at the same time. `Audio` and `Renderer` both wait for
`Player`, then run side by side.

## Inside one tick

1. On the first tick, and whenever Stations were added or removed since, Rail rebuilds the order and checks the ports,
   logging any problems (see [debugging](../guides/debugging.md)).
2. Stations run as their dependencies finish: on the pool, or on the calling thread for main-threaded ones.
3. Each Station's emits and handles are committed when it finishes, so the Stations after it see them.
4. If anything emitted `Rail::NetworkEvents::Exit` and nothing handled it, `IsRunning()` becomes `false`.
5. Events are cleared, and deferred events become the next tick's first events.
6. [Listeners](../guides/changing-the-network.md#listeners) run, on the calling thread.

## Deferred events

Events emitted through `RAIL_WRITE_DEFER` don't exist this tick. At the start of the next tick they're there for every
Station, before anything else is emitted. That makes them the way to:

- send events to a Station added earlier;
- break a cycle between two Stations that each read what the other writes;
- schedule something one tick later.

## When order surprises you

- **A reader added before its writer never sees the events.** They're cleared before the reader runs again. Rail warns
  about this on the first tick, with `Rail::EnableRailLogs(Rail::LogType::Warn)`. Move the reader after the writer, or
  make the writer defer.
- **Two writers of the same type run one after the other.** With `Rail::EnableRailLogs(Rail::LogType::Info)`, Rail reports this on the first tick. Use
  `RAIL_WRITE_SHARED`, or give each writer its own type.
- **Need to see why two Stations didn't run in parallel?** `network.DumpGraph()` shows every dependency and the event
  types that cause it.
