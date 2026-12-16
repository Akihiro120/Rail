# Installation

Rail needs **CMake 3.25+** and a **C++23 compiler**: GCC 14+, Clang 18+ or MSVC 19.37+.

## With FetchContent

The simplest way to use Rail is to let CMake download it:

```cmake
cmake_minimum_required(VERSION 3.25)
project(MyGame LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(Rail GIT_REPOSITORY https://github.com/Akihiro120/Rail.git GIT_TAG main)
FetchContent_MakeAvailable(Rail)

add_executable(MyGame main.cpp)
target_link_libraries(MyGame PRIVATE Rail::Rail)
```

Pin `GIT_TAG` to a commit hash instead of `main` when you want builds to stay the same over time.

## From a local checkout

If Rail sits next to your project, or in it as a git submodule:

```cmake
add_subdirectory(path/to/Rail rail)
target_link_libraries(MyGame PRIVATE Rail::Rail)
```

## Including it

One header brings in everything:

```cpp
#include "Rail.h"
```

## Build options

When Rail is the top-level project, its tests and examples are built too. Inside your project they're off unless you
turn them on.

| Option | Default | |
| --- | --- | --- |
| `RAIL_BUILD_TESTS` | on when top level | the GoogleTest suite |
| `RAIL_BUILD_EXAMPLES` | on when top level | everything in `example/` |
| `RAIL_ENABLE_TSAN` | off | build with ThreadSanitizer (GCC and Clang) |

## Requirements to know about

- Rail uses **exceptions** (a Station that throws is rolled back and switched off) and **RTTI** (`typeid`, to tell
  event types apart). Both are on by default in every major compiler.
- Debug builds keep Rail's asserts, which catch misuse such as emitting inside a parallel loop. Release builds
  (`NDEBUG`) compile them out.
