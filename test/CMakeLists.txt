set (RAIL_TEST_SOURCES
    EventBatchTests.cpp
    StationTests.cpp
    NetworkTests.cpp
    TickContextTests.cpp
    AddStationTests.cpp
    ObserveTests.cpp
    NameTests.cpp
    DeclarationTests.cpp
    StationMoveTests.cpp
    ParallelTests.cpp
    ScheduleTests.cpp
)

add_executable(RailTests ${RAIL_TEST_SOURCES})
target_link_libraries(RailTests PRIVATE Rail::Rail GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(RailTests)
