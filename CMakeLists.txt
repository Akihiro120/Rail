cmake_minimum_required(VERSION 3.25)
project(Rail)

set (CMAKE_CXX_STANDARD 23)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

option(RAIL_BUILD_TESTS "Build the Rail test suite" ON)

set (RAIL_SOURCES
    src/Network/Network.cpp
    src/Station/Station.cpp
    src/Event/EventStore.cpp
)

# the library is shared between the example executable and the tests
add_library(RailLib STATIC ${RAIL_SOURCES})
target_include_directories(RailLib PUBLIC src/)

add_executable(${PROJECT_NAME} Main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE RailLib)

if (RAIL_BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    # prevent overriding the parent project's compiler/linker settings on Windows
    set (gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set (INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()
    add_subdirectory(test)
endif()
