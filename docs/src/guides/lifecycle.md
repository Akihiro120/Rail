# Lifecycle and errors

## A Station's life

```
AddStation -> constructor -> OnAttach -> OnTick, OnTick, ... -> OnDetach
                                          (while active)       (removed, or the network is destroyed)
```

| Step | Notes |
| --- | --- |
| constructor | gets the arguments passed to `AddStation`; ports exist but can't be used yet |
| `OnAttach()` | runs once when added; it can emit, and those events arrive in the next tick |
| `OnTick(tick)` | runs every tick while active |
| `OnDetach()` | runs once, on `RemoveStation` or when the network is destroyed (in reverse add order) |

## When a Station throws

Rail isolates failures so one broken system doesn't take the program down.

**From the constructor or `OnAttach`:** the Station isn't added, anything it emitted is thrown away, the error is
logged, and `AddStation` returns `nullptr`.

**From `OnTick`:**

1. Rail logs the error.
2. Everything the Station emitted and handled that tick is thrown away, as if it never ran.
3. The Station is deactivated, and the rest of the network keeps running.

Changes it made through `Mutable()` or to its own `RAIL_DATA` before throwing are **not** undone; Rail can only roll
back what goes through its ports.

To bring the Station back, call `station->Self.Activate()`.

**From `OnDetach`:** the error is logged, and the next Station is still detached.

**From a listener:** the error is logged, and the next listener still runs.

## Errors inside parallel loops

If the function of a parallel loop throws, the loop still finishes the other chunks, then rethrows the first exception
on the Station's thread. From there it's an `OnTick` throw like any other.

## Program-wide rules

These stop the program in every build, because carrying on would be unsafe:

- Creating a second `Rail::Network` while one exists.

These are asserts, checked only in debug builds:

- using a port in a Station's constructor;
- emitting inside a parallel loop;
- adding or removing elements of a `RAIL_DATA` while it loops over itself;
- `Single()` when there isn't exactly one event;
- an index past the end of a port;
- removing a Station during a tick, or ticking from a listener.

## Before the program stops

When Rail stops the program, for any of the reasons above, it logs the reason first, whatever the log levels, then
calls your **fatal handler** if you set one, then exits with `EXIT_FAILURE`:

```cpp
Rail::SetFatalHandler([](const char* reason) {
    FlushLogFiles();
    WriteCrashReport(reason);
});
```

- The program ends when the handler returns; it can't keep the program running. It's the place to save what you need,
  or to break into a debugger.
- It runs once, even if several threads fail at the same moment; the others wait for the program to end.
- If the handler fails itself, the program ends at once instead of hanging.
- Use a plain function or a lambda that captures nothing. `Rail::SetFatalHandler(nullptr)` removes it.
