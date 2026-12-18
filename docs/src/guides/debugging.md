# Logging, profiling and debugging

## Logging

All of Rail's messages go to one callback, shared by the whole program. Until you set one, nothing is printed.

```cpp
network.EnableDefaultCallbacks();                         // print to the terminal
Rail::SetLogCallback(Rail::ColoredConsoleLogCallback);    // the same, before the network exists
```

The terminal output looks like this, with warnings and errors in color:

```
17:14:53.820  INFO   level forest loaded
17:14:53.821  LOG    spawned 12 enemies
17:14:53.821  WARN   rail  Player (#0) reads KeyPressed, but Keyboard (#1) writes it later, ...
17:14:53.821  ERROR  rail  Enemies threw and was deactivated: index out of range
```

### Your messages and Rail's

Your code logs through these macros, with `std::format` arguments, from any thread:

```cpp
RAIL_LOG("spawned {} enemies", count);
RAIL_INFO("level {} loaded", name);
RAIL_WARN("texture {} missing", path);
RAIL_ERROR("save failed: {}", reason);
```

All of your messages are shown by default. A level drops the less important ones:

```cpp
Rail::SetLogLevel(Rail::LogType::Info);   // drop your RAIL_LOG details
Rail::SetLogLevel(Rail::LogType::Warn);   // only your warnings and worse
```

Rail's own messages are tagged `rail`, and you choose them **by type**. Only its errors are shown by default
(`Validation`, `Error`, `Fatal`); every other type is off until you turn it on:

```cpp
Rail::EnableRailLogs(Rail::LogType::Warn);                       // likely mistakes, such as a reader before its writer
Rail::EnableRailLogs(Rail::LogType::Info);                       // hints, such as Stations that run one after the other
Rail::EnableRailLogs(Rail::LogType::Log);                        // every detail, such as each Station being added
Rail::EnableRailLogs(Rail::LogType::Warn, Rail::LogType::Info);  // several at once
Rail::DisableRailLogs(Rail::LogType::Validation);                // turn a type off
Rail::SetRailLogs({Rail::LogType::Warn, Rail::LogType::Error});  // exactly these types
Rail::EnableAllRailLogs();                                       // everything Rail says
Rail::ResetRailLogs();                                           // back to errors only
bool on = Rail::IsRailLogEnabled(Rail::LogType::Warn);
```

A good setup while developing is errors plus warnings: `Rail::EnableRailLogs(Rail::LogType::Warn)`. Add `Info` when
you're tuning the schedule.

Messages that are filtered out are dropped before they're formatted, so they cost almost nothing. Asserts always print,
whatever is turned on.

| `Rail::LogType` | Used for |
| --- | --- |
| `Log` | details, such as each Station being added |
| `Info` | things worth knowing, such as Stations that run one after the other |
| `Warn` | probable mistakes, such as a reader added before its writer |
| `Validation` | broken setups, such as reading a type nothing writes |
| `Error` | a Station or listener threw |
| `Fatal` | the program can't go on safely |

They're ordered from least to most severe, so `SetLogLevel` lets through that type and everything after it.

### Your own callback

Pass `Rail::SetLogCallback` either kind of plain function or captureless lambda. Both receive only the messages that
pass the filters.

```cpp
// the type and the text
Rail::SetLogCallback([](Rail::LogType type, const char* text) {
    MyEngineLog(type, text);
});

// the type, the text, and where it came from
Rail::SetLogCallback([](const Rail::LogMessage& message) {
    if (message.Source == Rail::LogSource::Rail)
    {
        MyEngineLog("rail", message.Type, message.Text);
    }
    else
    {
        MyEngineLog("game", message.Type, message.Text);
    }
});
```

`message.Text` is a `std::string_view` that's only valid during the call; copy it to keep it.

## What Rail checks for you

On the first tick, and after Stations are added or removed, Rail checks every port and reports what it finds. The
validation errors show by default; turn on `Warn` and `Info` with `Rail::EnableRailLogs` to see the warnings and the
two hints (a write nothing reads, two writers of one type).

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
