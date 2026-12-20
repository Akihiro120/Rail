# Building and testing

## Building Rail itself

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

Rail needs CMake 3.25+ and GCC 14+, Clang 18+ or MSVC 19.37+. CI builds and tests every push with GCC 14, Clang 18 and
MSVC.

| Option | Default | |
| --- | --- | --- |
| `RAIL_BUILD_TESTS` | on when top level | the GoogleTest suite |
| `RAIL_BUILD_EXAMPLES` | on when top level | everything in `example/` |
| `RAIL_ENABLE_TSAN` | off | build with ThreadSanitizer (GCC and Clang) |

## Tests

The suite covers every feature with unit tests, and adds a fuzzer: `test/FuzzTests.cpp` builds random networks that
use everything at once (reading, modifying, handling, writing, share-writing and deferring events, parallel loops,
main-threaded Stations, Stations that throw, are toggled, or are added and removed mid-run), runs them on several
thread counts, and compares every Station's result, including the order it saw events in, with a simple model that
runs the same network one Station at a time.

To run the fuzzer for longer:

```sh
RAIL_FUZZ_ITERATIONS=20000 RAIL_SOAK_TICKS=200000 build/test/RailTests --gtest_filter='Fuzz.*'
```

A failure prints the seed that reproduces it; set `RAIL_FUZZ_SEED` to replay it.

## Examples

| | |
| --- | --- |
| `example/Basic` | produce, modify, handle and read events |
| `example/GLFW` | key presses as events, a main-threaded window, exiting on Escape |
| `example/Parallel` | checks parallel layouts give correct results and reports how much they overlapped |
| `example/Particles` | a particle simulation using `RAIL_DATA` and `ParallelForEach` over data, read and modify ports |
| `example/Benchmark` | times `Tick` for common layouts and the parallel loops, on one thread and on several |
| `example/Stress` | the benchmark at a much bigger scale: millions of events, hundreds of Stations, a game frame |
| `example/Resources` | a resource station loading a texture on request, and two Stations passing an event, in about 100 lines |

To add one, create `example/<Name>/` with your sources and a `CMakeLists.txt` containing
`rail_add_example(<Name> Main.cpp)`.

## This documentation

The site is built with [mdBook](https://rust-lang.github.io/mdBook/) from `docs/`, and published to GitHub Pages by
`.github/workflows/docs.yml` on every push to `main` that changes it. To preview it locally:

```sh
mdbook serve docs --open
```
