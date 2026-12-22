# API reference

Everything is in the `Rail` namespace, and `#include "Rail.h"` brings it all in.

## `Rail::Network`

| Member | Does |
| --- | --- |
| `T* AddStation<T>(args...)` | constructs `T` with `args`, runs `OnAttach`, and returns it; `nullptr` if either threw |
| `void RemoveStation(Station* station)` | runs `OnDetach` and removes it; between ticks or from a listener only |
| `void RemoveStation<T>()` | removes every Station of type `T` |
| `void Tick(double dt)` | runs every active Station once; `dt` becomes `tick.DeltaTime` |
| `bool IsRunning() const` | `false` once `Exit()` is called or an unhandled `NetworkEvents::Exit` was emitted |
| `void Exit()` | makes `IsRunning()` return `false` |
| `void SetThreadCount(std::size_t n)` | threads in total, counting the caller; once, before the first tick |
| `void AddListener(fn)` | calls `fn(Network&, const T&)` for every unhandled `T` after each tick; `T` comes from `fn` |
| `void AddListener<T>(fn)` | the same, with `T` written out (needed for generic lambdas) |
| `void SetProfilerHooks(onBegin, onEnd)` | called with each Station's name around its `OnTick`, on its thread |
| `std::string DumpGraph()` | the schedule as a Mermaid flowchart, with the event types behind each dependency |

Only one `Network` can exist at a time.

## `Rail::Station`

A Station does work every tick. [Stations and resource stations](../concepts/stations-and-resources.md) compares it with
a resource station.

**Override** (all optional):

| Hook | Runs |
| --- | --- |
| `void OnAttach() override` | once, right after the Station is added |
| `void OnTick(Rail::TickContext tick) override` | every tick while it's active |
| `void OnDetach() override` | once, when it's removed or the network is destroyed, in reverse add order |

**Call:**

| Built-in | Does |
| --- | --- |
| `Self.Name()` | the Station's type name |
| `Self.IsActive()` | whether it ticks |
| `Self.Activate()`, `Self.Deactivate()`, `Self.Toggle()` | switch ticking on and off; `station->Self` from outside |
| `RAIL_MAIN_THREADED()` | inside the class: always run on the thread that calls `Tick` |

## `Rail::ResourceStation<T>`

A Station that owns every resource of type `T`, one per type. It doesn't tick: it changes its resources between ticks.

**Override** (all optional; `OnTick` can't be overridden):

| Hook | Runs |
| --- | --- |
| `void OnAttach() override` | once, right after it's added |
| request handlers you add with `Requests.Handle` | after a tick, once per request |
| `void OnAfterTick() override` | after every tick, once its requests are handled, while nothing else runs |
| `const T* Find(Rail::Id<T> id) const override` | when another Station looks a resource up, from any thread; by default it looks in `Storage` |
| `void OnDetach() override` | once, when it's removed or the network is destroyed |

**Call:**

| Built-in | Does |
| --- | --- |
| `Self` | as in every Station |
| `Storage.Set(id, resource)`, `Storage.Remove(id)`, `Storage.Get(id)` | change the built-in storage, only between ticks |
| `Storage.Find(id)`, `Storage.Contains(id)`, `Storage.Size()`, `Storage.Empty()`, `Storage.All()` | read the built-in storage |
| `Requests.Handle(handler)` | opt in to requests of the handler's parameter type |
| `Requests.Handle<R>(handler)` | the same, with the type written out, for generic lambdas |
| `Requests.Handles<R>()` | whether it handles requests of type `R` |

## Using resources

| Name | Does |
| --- | --- |
| `RAIL_RESOURCES(name, T)` | in any Station: `Rail::Resources<T> name{this}` |
| `name.Find(id)`, `name.Contains(id)` | look a resource up; `nullptr` or `false` if it doesn't exist |
| `name.Request(request)` | send the resource station a request, handled after this tick |
| `name.IsProvided()` | whether a resource station provides `T` |
| `Rail::Id<T>("name")` | the id of a resource of type `T`: a compile-time hash of its name, usable as an `unordered_map` key; ids of different types don't mix |
| `id.Name()`, `std::format("{}", id)` | the name it was made from, in debug builds; release builds print the hash |

## `Rail::TickContext`

| Member | |
| --- | --- |
| `std::uint64_t Number` | the tick number, from 0 |
| `double DeltaTime` | the value passed to `Network::Tick` |

## Ports

| Macro | Class |
| --- | --- |
| `RAIL_READ(name, T)` | `Rail::Read<T> name{this}` |
| `RAIL_MODIFY(name, T)` | `Rail::Modify<T> name{this}` |
| `RAIL_WRITE(name, T)` | `Rail::Write<T> name{this}` |
| `RAIL_WRITE_DEFER(name, T)` | `Rail::WriteDefer<T> name{this}` |
| `RAIL_WRITE_SHARED(name, T)` | `Rail::WriteShared<T> name{this}` |
| `RAIL_DATA(name, T)` | `Rail::Data<T> name` |

### `Read<T>`

| Member | Does |
| --- | --- |
| `begin()`, `end()` | the unhandled events as `const T&`, for range-`for` and `std::views` |
| `Observe()` | the same range |
| `ParallelForEach(tick, chunkSize, fn)` | calls `fn(const T&)` or `fn(const T&, std::size_t chunk)` on the pool |
| `const T* Latest()` | the newest unhandled event, or `nullptr` |
| `const T& Single()` | the only unhandled event; asserts in debug builds that there's exactly one |
| `bool Empty()` | whether there are no unhandled events |
| `std::size_t Size()` | how many unhandled events there are |
| `const T& operator[](i)` | the `i`th unhandled event |

### `Modify<T>`

| Member | Does |
| --- | --- |
| `begin()`, `end()` | the unhandled events as `EventRef<T>` |
| `Dispatch()` | the same range |
| `ParallelForEach(tick, chunkSize, fn)` | calls `fn(EventRef<T>)` or `fn(EventRef<T>, std::size_t chunk)` on the pool |
| `bool Empty()`, `std::size_t Size()` | as for `Read` |

### `EventRef<T>`

| Member | Does |
| --- | --- |
| `*ref`, `ref->`, `const T&` conversion | read the event |
| `T& Mutable()` | change the event |
| `void Handle()` | hide it from every later Station when this one finishes |

### `Write<T>`, `WriteDefer<T>`, `WriteShared<T>`

| Member | Does |
| --- | --- |
| `void Emit(T event)` | `Write`: seen by later Stations this tick. `WriteDefer`: by every Station next tick. `WriteShared`: like `Write`, alongside other shared writers |

### `Data<T>`

| Member | Does |
| --- | --- |
| `Add(T value)`, `Emplace(args...)` | append an element |
| `Remove(i)`, `RemoveIf(pred)`, `Clear()` | remove elements |
| `Reserve(n)`, `Size()`, `Empty()` | capacity and size |
| `operator[](i)`, `begin()`, `end()` | access |
| `ParallelForEach(tick, chunkSize, fn)` | calls `fn(T&)` or `fn(T&, std::size_t chunk)` on the pool |

## Events

| Name | |
| --- | --- |
| `Rail::Concept::IsEvent<T>` | true for any class that can be moved |
| `Rail::NetworkEvents::Exit` | emit it to stop the network after this tick |
| `RAIL_READ_ONLY()` | inside an event: it can be read and written, but a modify port for it doesn't compile |
| `Rail::Concept::IsReadOnlyEvent<T>` | true for events marked `RAIL_READ_ONLY()` |

## Constants

| Name | |
| --- | --- |
| `Rail::MaxChunks` | the most chunks a parallel loop uses (64); chunk indexes are below it |

## Logging

| Name | |
| --- | --- |
| `Rail::EnableConsoleLogging()` | sets the callback to `ColoredConsoleLogCallback`: print to the terminal |
| `Rail::SetLogCallback(fn)` | sets the program-wide callback: `void(Rail::LogType, const char*)` or `void(const Rail::LogMessage&)` |
| `Rail::ColoredConsoleLogCallback` | a ready-made callback that prints a timestamp, the type and the message |
| `Rail::SetLogLevel(type)` | the lowest type of your own messages that's passed on (default `Log`, everything) |
| `Rail::EnableRailLogs(types...)` | show these types of Rail's own messages (by default only `Validation`, `Error`, `Fatal`) |
| `Rail::DisableRailLogs(types...)` | hide these types of Rail's own messages |
| `Rail::SetRailLogs({types...})` | show exactly these types of Rail's own messages |
| `Rail::EnableAllRailLogs()`, `Rail::ResetRailLogs()` | show all of Rail's messages; back to errors only |
| `Rail::IsRailLogEnabled(type)` | whether that type of Rail's messages is shown |
| `RAIL_LOG`, `RAIL_INFO`, `RAIL_WARN`, `RAIL_ERROR` | log your own messages with `std::format` arguments, from any thread |
| `Rail::LogType` | `Log`, `Info`, `Warn`, `Validation`, `Error`, `Fatal`, from least to most severe |
| `Rail::SetFatalHandler(fn)` | `void(const char* reason)`, called once before Rail stops the program; `nullptr` for none |
| `Rail::LogSource` | `App` for your messages, `Rail` for Rail's own |
| `Rail::LogMessage` | `Type`, `Source` and `Text` (a `std::string_view`, valid during the callback) |
