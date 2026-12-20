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
    StationErrorTests.cpp
    ParallelObserveTests.cpp
    ParallelDispatchTests.cpp
    DataTests.cpp
    FuzzTests.cpp
    WriteSharedTests.cpp
    ChunkIndexTests.cpp
    ProfilerTests.cpp
    RemoveStationTests.cpp
    ListenerTests.cpp
    SyntaxTests.cpp
    LoggingTests.cpp
    ResourceTests.cpp
    FatalTests.cpp
)

add_executable(RailTests ${RAIL_TEST_SOURCES})
target_link_libraries(RailTests PRIVATE Rail::Rail GTest::gtest_main)

include(GoogleTest)
# a scheduling bug can deadlock a tick; fail that test instead of hanging the whole run
gtest_discover_tests(RailTests PROPERTIES TIMEOUT 60)
