# Changelog

## v0.4.0

This release makes the API consistent across the library, and makes resource stations simpler. It breaks code written
for v0.3.0; every change is a rename or a small reshape, listed below.

### Renamed

| v0.3.0 | v0.4.0 | Why |
| --- | --- | --- |
| `m_In.ParallelObserve(tick, chunk, fn)` | `m_In.ParallelForEach(tick, chunk, fn)` | one name for every parallel loop |
| `m_In.ParallelDispatch(tick, chunk, fn)` | `m_In.ParallelForEach(tick, chunk, fn)` | |
| `m_Data.Parallel(tick, chunk, fn)` | `m_Data.ParallelForEach(tick, chunk, fn)` | |
| `m_In.Count()` | `m_In.Size()` | the same words as `RAIL_DATA` and the standard library |
| `m_In.Any()` | `!m_In.Empty()` | note the `!`: `Empty()` is the opposite of `Any()` |
| `tick.Tick` | `tick.Number` | it read like the `Tick()` function |
| `network.EnableDefaultCallbacks()` | `Rail::EnableConsoleLogging()` | it's about logging, and lives next to the other logging functions |
| `network.SetNumberOfWorkers(n)` | `network.SetThreadCount(n)` | it counts the calling thread too |
| `station.GetName()` | `station->Self.Name()`, or `Self.Name()` inside it | Rail's built-ins are grouped, so they can't be mistaken for your own functions |
| `Activate()`, `Deactivate()`, `Toggle()`, `IsActive()` | `Self.Activate()`, `Self.Deactivate()`, `Self.Toggle()`, `Self.IsActive()` | |
| `Rail::Internal::...` | `Rail::Detail::...` | one namespace for Rail's internals |
| `Rail::Id("name")` | `Rail::Id<T>("name")` | ids are typed: a texture's id can't look up a mesh |
| `m_Resources.Available()` | `m_Resources.IsProvided()` | says what it checks |

### Added

- **A fatal handler:** `Rail::SetFatalHandler(fn)` is called once, with the reason, before Rail stops the program
  after a failed assert or a second network, so a game can save its logs or write a crash report. It runs once even if
  several threads fail together, and a failure inside it can't hang the program.

- **Ids know their names in debug builds:** `id.Name()` and `std::format("{}", id)` give `"textures/rock.png"` instead
  of a number, and two names with the same hash stop the program with a clear message. Release builds are unchanged.

### Changed

- **`Emit` and `Data::Add` take their value by value** instead of `T&&`, so they accept copies as well as temporaries.
  `Emit({.x = 1})` and `Emit(std::move(event))` work as before.
- **`Resources<T>::Request` takes its request by value,** like `Emit`.

### Resource stations

| v0.3.0 | v0.4.0 |
| --- | --- |
| `ResourceStation<Texture, LoadTexture, UnloadTexture>` | `ResourceStation<Texture>` |
| `void OnRequest(LoadTexture&&) override`, required for every listed type | `Requests.Handle(&Textures::Load)` in the constructor, only if you want requests; any name, a lambda, by value, `const&` or `&&` |
| `const Texture* Find(Rail::Id) const override`, required | optional: use the built-in `Storage` (`Storage.Set`, `Storage.Remove`, `Storage.Get`, …), or override `Find(Rail::Id<T>)` for your own |
| `void OnUpdate() override` | `void OnAfterTick() override` |

Rail's built-ins are grouped under three members, so nothing inherited from Rail looks like your own code: `Self` in
every Station, and `Storage` and `Requests` in resource stations. Don't give your own members those names.

## v0.3.0

- Resource stations: long-lived resources any Station can look up and request, without adding dependencies.

## v0.2.0

- Logging separates your messages from Rail's, shows only Rail's errors by default with a switch per type, and has a
  cleaner format.

## v0.1.1

- Log messages print in light gray.

## v0.1.0

- First tagged version.
