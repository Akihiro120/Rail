cmake_minimum_required(VERSION 3.25)
project(Rail LANGUAGES CXX)

# on when building Rail directly, off when Rail is pulled in by another project
option(RAIL_BUILD_TESTS "Build the Rail test suite" ${PROJECT_IS_TOP_LEVEL})
option(RAIL_BUILD_EXAMPLES "Build the Rail examples" ${PROJECT_IS_TOP_LEVEL})
option(RAIL_ENABLE_TSAN "Build everything with ThreadSanitizer to catch data races (GCC/Clang only)" OFF)

# applied before any target is created, so Rail, the tests, the examples and their dependencies are all instrumented
if (RAIL_ENABLE_TSAN)
    if (MSVC)
        message(FATAL_ERROR "RAIL_ENABLE_TSAN needs GCC or Clang; MSVC has no ThreadSanitizer")
    endif()
    add_compile_options(-fsanitize=thread -g -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()

# the thread pool uses std::jthread, which needs the platform's thread library on some systems
find_package(Threads REQUIRED)

add_library(Rail STATIC
    src/Rail/Network/Network.cpp
    src/Rail/Station/Station.cpp
    src/Rail/Event/EventStore.cpp
    src/Rail/Threading/ThreadPool.cpp
)
add_library(Rail::Rail ALIAS Rail)

# consumers only need #include "Rail.h"; C++23 and threads carry over to anything linking Rail
target_include_directories(Rail PUBLIC src)
target_compile_features(Rail PUBLIC cxx_std_23)
target_link_libraries(Rail PUBLIC Threads::Threads)

if (RAIL_BUILD_EXAMPLES)
    add_subdirectory(example)
endif()

if (RAIL_BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    # MSVC: use the same runtime library as Rail instead of GoogleTest's static one
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()
    add_subdirectory(test)
endif()
