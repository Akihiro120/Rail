# Logging, profiling and debugging

## Logging

All of Rail's messages go to one callback, shared by the whole program. Until you set one, nothing is printed.

```cpp
network.EnableDefaultCallbacks();                         // colored output to the terminal
Rail::SetLogCallback(Rail::ColoredConsoleLogCallback);    // the same, before the network exists
Rail::SetLogCallback([](Rail::LogType type, const char* message) {
    MyEngineLog(type, message);                           // or your own
});
```

`EnableDefaultCallbacks()` replaces any callback set before, and messages logged before it (such as the network's own
startup messages) aren't printed. Set the callback before creating the network to see those too.

Your own code can log through the same callback, with `std::format` arguments, from any thread:

```cpp
RAIL_LOG("spawned {} enemies", count);
RAIL_INFO("level {} loaded", name);
RAIL_WARN("texture {} missing", path);
RAIL_ERROR("save failed: {}", reason);
```

| `Rail::LogType` | Used for |
| --- | --- |
| `Log` | general messages |
| `Info` | things worth knowing, such as Stations that run one after the other |
| `Warn` | probable mistakes, such as a reader added before its writer |
| `Validation` | broken setups, such as reading a type nothing writes |
| `Error` | a Station or listener threw |
| `Fatal` | the program can't go on safely |

## What Rail checks for you

On the first tick, and after Stations are added or removed, Rail checks every port and reports:

| Message | Meaning | Fix |
| --- | --- | --- |
| *reads X, but no other station writes it* | nothing produces what this Station waits for | add the writer, or remove the port |
| *reads X, but Y writes it later* | the reader runs first, so it never sees those events | add the reader after Y, or make Y defer |
| *writes X, but no other station reads it* | the events go nowhere | fine while building; otherwise remove the port |
| *A and B both write X, so they run one after the other* | the two writers can't run in parallel | `RAIL_WRITE_SHARED` in both, or separate types |
| *modifies Exit* | handling `Exit` would stop the program from exiting | don't modify `Rail::NetworkEvents::Exit` |

## Seeing the schedule

`network.DumpGraph()` returns the schedule as a [Mermaid](https://mermaid.js.org) flowchart. An arrow means the second
Station waits for the first, labelled with the event types that cause it:

```cpp
std::cout << network.DumpGraph();
```

```
flowchart LR
    s0["Window (#0, main thread)"]
    s1["Player (#1)"]
    s2["Audio (#2)"]
    s0 -->|"InputState"| s1
    s1 -->|"PlayerMoved"| s2
```

Paste it into any Mermaid viewer (GitHub renders it in markdown) to see which Stations run in parallel and why the
others wait.

## Profiling

`SetProfilerHooks` calls your functions right before and after each Station's `OnTick`, with its name, on the thread
that runs it:

```cpp
network.SetProfilerHooks(
    [](std::string_view station) { ProfilerBeginZone(station); },
    [](std::string_view station) { ProfilerEndZone(station); }
);
```

That's enough to show every Station in Tracy, Superluminal, Instruments or your own timer. Set the hooks before
ticking, and don't throw from them. The end hook runs even when the Station throws, so zones always close.

## Debugging tips

- **Reproduce on one thread.** `network.SetNumberOfWorkers(1)` gives the same results as any thread count, and runs
  everything on the calling thread, which is easier to step through.
- **Use a debug build** while developing. The asserts catch emitting inside parallel loops, misuse of `Single()` and
  similar mistakes at the line where they happen.
- **Build with ThreadSanitizer** (`-DRAIL_ENABLE_TSAN=ON`) if you suspect a Station is sharing data behind Rail's back.
