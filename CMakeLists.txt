cmake_minimum_required(VERSION 3.25)
project(Rail)

set (CMAKE_CXX_STANDARD 23)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

# on when building Rail directly, off when Rail is pulled in by another project
option(RAIL_BUILD_TESTS "Build the Rail test suite" ${PROJECT_IS_TOP_LEVEL})
option(RAIL_BUILD_EXAMPLES "Build the Rail examples" ${PROJECT_IS_TOP_LEVEL})
option(RAIL_ENABLE_TSAN "Build everything with ThreadSanitizer to catch data races" OFF)

# applied before any target is created, so Rail, the tests, the examples and GoogleTest are all instrumented
if (RAIL_ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -g -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()

set (RAIL_SOURCES
    src/Rail/Network/Network.cpp
    src/Rail/Station/Station.cpp
    src/Rail/Event/EventStore.cpp
    # src/Rail/Station/TypeList.cpp
)

add_library(${PROJECT_NAME} STATIC ${RAIL_SOURCES})
add_library(Rail::Rail ALIAS ${PROJECT_NAME})

# consumers only need #include "Rail.h"
target_include_directories(${PROJECT_NAME} PUBLIC src/)

# the public headers need C++23, so propagate it to anything linking Rail
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_23)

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
    set (gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set (INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()
    add_subdirectory(test)
endif()
