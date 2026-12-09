cmake_minimum_required(VERSION 3.25)
project(Rail)

set (CMAKE_CXX_STANDARD 23)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

set (RAIL_SOURCES
    src/Network/Network.cpp
    src/Station/Station.cpp
    src/Event/EventStore.cpp
)

add_executable(${PROJECT_NAME} Main.cpp ${RAIL_SOURCES})

target_include_directories(${PROJECT_NAME} PUBLIC src/)
