cmake_minimum_required(VERSION 3.25)
project(Rail)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/03597a01ee50ed33e9dfd640b249b4be3799d395.zip
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(${PROJECT_NAME} Main.cpp src/Network.cpp src/EventStore.cpp)

target_include_directories(${PROJECT_NAME} PUBLIC src/)

enable_testing()

add_executable(
    tests
    tests/tests.cpp
)
target_link_libraries(
    tests
    GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(tests)
