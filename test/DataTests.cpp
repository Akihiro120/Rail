// Tests for Rail::Data<T>, a station's own storage for non-event data.
//
// - DataContainer: behaves like an ordered list on the station's thread (add, emplace, remove, remove if, clear,
//   size, indexing, iteration), keeps its contents across ticks, and is not a port, so Validate ignores it.
// - DataParallel: Parallel(tick, chunkSize, fn) calls fn(T&) once for every element, splitting them into chunks that
//   may run on several threads. Changes are visible afterwards in the original order; main-threaded stations and a
//   single thread stay on the ticking thread; an exception deactivates the station and leaves the Data usable.
//   Runs with 1 thread, 2 threads and the default thread count.
// - DataDeathTest: changing the size of a Data inside its own loop, looping over it again from inside the loop, and
//   emitting inside the loop all assert in Debug.

#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace RailTest;

namespace
{
    constexpr std::size_t DefaultChunkSize = 64;

    // plain data, deliberately not an event
    struct Body
    {
        int Id = 0;
        int Value = 0;
    };

    // a type that can only be moved, so Data must never copy
    struct MoveOnlyBody
    {
        explicit MoveOnlyBody(int value) : Value(std::make_unique<int>(value))
        {
        }

        std::unique_ptr<int> Value;
    };

    std::vector<int> Ids(const Rail::Data<Body>& data)
    {
        std::vector<int> ids;
        for (const Body& body : data)
        {
            ids.push_back(body.Id);
        }
        return ids;
    }

    // ---- stations ----

    // owns `count` bodies with Id 0 .. count - 1, and runs `step` over them in parallel every tick
    template <int N = 0>
    class BodyStation : public Rail::Station
    {
    public:
        using Step = std::function<void(Body&)>;

        BodyStation(int count, Step step, std::size_t chunkSize = DefaultChunkSize, Rail::Data<Body>** out = nullptr)
            : m_Step(std::move(step)), m_ChunkSize(chunkSize)
        {
            for (int i = 0; i < count; ++i)
            {
                m_Bodies.Add(Body{.Id = i});
            }
            if (out)
            {
                *out = &m_Bodies;
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Bodies.ParallelForEach(tick, m_ChunkSize, m_Step);
        }

    private:
        RAIL_DATA(m_Bodies, Body);
        Step m_Step;
        std::size_t m_ChunkSize;
    };

    class MainThreadBodyStation : public Rail::Station
    {
    public:
        RAIL_MAIN_THREADED();

        MainThreadBodyStation(int count, std::function<void(Body&)> step) : m_Step(std::move(step))
        {
            for (int i = 0; i < count; ++i)
            {
                m_Bodies.Add(Body{.Id = i});
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Bodies.ParallelForEach(tick, DefaultChunkSize, m_Step);
        }

    private:
        RAIL_DATA(m_Bodies, Body);
        std::function<void(Body&)> m_Step;
    };

    // a station whose only member is a Data; it reads and writes no events
    class DataOnlyStation : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            m_Values.ParallelForEach(tick, DefaultChunkSize, [](int& value) { ++value; });
        }

    private:
        RAIL_DATA(m_Values, int);
    };

    // what a parallel step saw; shared between threads, so every field is safe to write concurrently
    struct Visits
    {
        explicit Visits(int count) : PerElement(count)
        {
        }

        void Record(const Body& body)
        {
            ++PerElement[body.Id];
            ++Calls;

            std::lock_guard lock(Mutex);
            Threads.insert(std::this_thread::get_id());
        }

        std::vector<std::atomic<int>> PerElement;
        std::atomic<int> Calls = 0;

        std::mutex Mutex;
        std::set<std::thread::id> Threads;
    };

    void ExpectEachVisited(const Visits& visits, int times)
    {
        for (std::size_t i = 0; i < visits.PerElement.size(); ++i)
        {
            ASSERT_EQ(visits.PerElement[i].load(), times) << "element " << i;
        }
    }

    void Spin(std::chrono::microseconds duration)
    {
        auto end = std::chrono::steady_clock::now() + duration;
        while (std::chrono::steady_clock::now() < end)
        {
        }
    }

    std::size_t HardwareThreads()
    {
        return std::max<std::size_t>(1, std::thread::hardware_concurrency());
    }

    // the parameter is the thread count passed to SetThreadCount; 0 keeps the default
    class DataParallel : public ::testing::TestWithParam<std::size_t>
    {
    protected:
        void SetUp() override
        {
            if (HardwareThreads() < GetParam())
            {
                GTEST_SKIP() << "needs " << GetParam() << " hardware threads";
            }
            UseThreads(network);
        }

        void UseThreads(Rail::Network& target) const
        {
            if (GetParam() != 0)
            {
                target.SetThreadCount(GetParam());
            }
        }

        void TickN(int ticks)
        {
            for (int i = 0; i < ticks; ++i)
            {
                network.Tick(0.0);
            }
        }

        LogCapture logs;
        // only one network can exist at a time, so tests that build their own call m_Fixture.reset() first
        std::optional<Rail::Network> m_Fixture{std::in_place};
        Rail::Network& network = *m_Fixture;
    };
}

// ---- container ----

TEST(DataContainer, StartsEmpty)
{
    Rail::Data<Body> data;
    EXPECT_TRUE(data.Empty());
    EXPECT_EQ(data.Size(), 0u);
    EXPECT_EQ(data.begin(), data.end());
}

TEST(DataContainer, AddAppendsInOrder)
{
    Rail::Data<Body> data;
    data.Add(Body{.Id = 1});
    data.Add(Body{.Id = 2});
    data.Add(Body{.Id = 3});

    EXPECT_FALSE(data.Empty());
    EXPECT_EQ(data.Size(), 3u);
    EXPECT_EQ(Ids(data), (std::vector<int>{1, 2, 3}));
}

TEST(DataContainer, EmplaceConstructsInPlace)
{
    Rail::Data<MoveOnlyBody> data;
    data.Emplace(7);
    data.Emplace(8);

    ASSERT_EQ(data.Size(), 2u);
    EXPECT_EQ(*data[0].Value, 7);
    EXPECT_EQ(*data[1].Value, 8);
}

TEST(DataContainer, HoldsMoveOnlyTypes)
{
    Rail::Data<MoveOnlyBody> data;
    data.Add(MoveOnlyBody(5));

    ASSERT_EQ(data.Size(), 1u);
    EXPECT_EQ(*data[0].Value, 5);
}

TEST(DataContainer, IndexingReadsAndWrites)
{
    Rail::Data<Body> data;
    data.Add(Body{.Id = 0, .Value = 10});
    data.Add(Body{.Id = 1, .Value = 20});

    data[1].Value = 25;

    const Rail::Data<Body>& constData = data;
    EXPECT_EQ(constData[0].Value, 10);
    EXPECT_EQ(constData[1].Value, 25);
}

TEST(DataContainer, RemoveErasesTheElementAtTheIndexAndKeepsTheOrder)
{
    Rail::Data<Body> data;
    for (int id : {10, 11, 12, 13, 14})
    {
        data.Add(Body{.Id = id});
    }

    // index 1 holds Id 11; the value 1 appears nowhere, so this only passes if Remove uses the index
    data.Remove(1);
    EXPECT_EQ(Ids(data), (std::vector<int>{10, 12, 13, 14}));

    data.Remove(0);
    EXPECT_EQ(Ids(data), (std::vector<int>{12, 13, 14}));

    data.Remove(2);
    EXPECT_EQ(Ids(data), (std::vector<int>{12, 13}));
}

TEST(DataContainer, RemoveIfErasesMatchesAndKeepsTheOrder)
{
    Rail::Data<Body> data;
    for (int id = 0; id < 10; ++id)
    {
        data.Add(Body{.Id = id});
    }

    data.RemoveIf([](const Body& body) { return body.Id % 3 == 0; });

    EXPECT_EQ(Ids(data), (std::vector<int>{1, 2, 4, 5, 7, 8}));
}

TEST(DataContainer, ClearEmptiesIt)
{
    Rail::Data<Body> data;
    data.Add(Body{.Id = 1});
    data.Add(Body{.Id = 2});
    data.Clear();

    EXPECT_TRUE(data.Empty());
    EXPECT_EQ(data.Size(), 0u);
}

TEST(DataContainer, ReserveKeepsTheContents)
{
    Rail::Data<Body> data;
    data.Add(Body{.Id = 1});
    data.Reserve(1'000);

    EXPECT_EQ(Ids(data), (std::vector<int>{1}));
}

TEST(DataContainer, RangeForCanChangeElements)
{
    Rail::Data<Body> data;
    for (int id = 0; id < 4; ++id)
    {
        data.Add(Body{.Id = id});
    }

    for (Body& body : data)
    {
        body.Value = body.Id * 10;
    }

    std::vector<int> values;
    for (const Body& body : data)
    {
        values.push_back(body.Value);
    }
    EXPECT_EQ(values, (std::vector<int>{0, 10, 20, 30}));
}

TEST(DataContainer, HoldsNonEventTypes)
{
    Rail::Data<int> numbers;
    numbers.Add(1);
    numbers.Add(2);

    Rail::Data<std::string> names;
    names.Add("rail");

    EXPECT_EQ(numbers.Size(), 2u);
    EXPECT_EQ(names[0], "rail");
}

TEST(DataContainer, IsNotAPort)
{
    // a station whose only member is a Data reads and writes nothing, so Validate has nothing to report
    LogCapture logs;
    Rail::Network network;
    network.AddStation<DataOnlyStation>();
    network.Tick(0.0);

    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);
    EXPECT_EQ(logs.Count(Rail::LogType::Validation), 0);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 0);
}

// ---- parallel ----

INSTANTIATE_TEST_SUITE_P(Threads, DataParallel, ::testing::Values(1, 2, 0),
                         [](const auto& info)
                         { return info.param == 0 ? std::string("DefaultThreads") : std::format("{}Threads", info.param); });

TEST_P(DataParallel, VisitsEveryElementExactlyOnce)
{
    m_Fixture.reset();

    for (int count : {1, 2, 63, 64, 65, 127, 1000, 10'007})
    {
        Visits visits(count);
        Rail::Network local;
        UseThreads(local);
        local.AddStation<BodyStation<>>(count, [&](Body& body) { visits.Record(body); });
        local.Tick(0.0);

        SCOPED_TRACE(std::format("{} elements", count));
        EXPECT_EQ(visits.Calls.load(), count);
        ExpectEachVisited(visits, 1);
    }
}

TEST_P(DataParallel, AnyChunkSizeVisitsEveryElementExactlyOnce)
{
    m_Fixture.reset();

    constexpr int Count = 1'000;
    for (std::size_t chunkSize : {std::size_t{1}, std::size_t{7}, std::size_t{64}, std::size_t{999}, std::size_t{5'000}})
    {
        Visits visits(Count);
        Rail::Network local;
        UseThreads(local);
        local.AddStation<BodyStation<>>(Count, [&](Body& body) { visits.Record(body); }, chunkSize);
        local.Tick(0.0);

        SCOPED_TRACE(std::format("chunk size {}", chunkSize));
        EXPECT_EQ(visits.Calls.load(), Count);
        ExpectEachVisited(visits, 1);
    }
}

TEST_P(DataParallel, ManyChunksVisitEveryElementExactlyOnce)
{
    constexpr int Count = 20'000;
    Visits visits(Count);
    network.AddStation<BodyStation<>>(Count, [&](Body& body) { visits.Record(body); }, 16);
    network.Tick(0.0);

    EXPECT_EQ(visits.Calls.load(), Count);
    ExpectEachVisited(visits, 1);
}

TEST_P(DataParallel, EmptyDataMeansNoCalls)
{
    std::atomic<int> calls = 0;
    network.AddStation<BodyStation<>>(0, [&](Body&) { ++calls; });
    TickN(3);

    EXPECT_EQ(calls.load(), 0);
}

TEST_P(DataParallel, ChangesAreVisibleAfterTheLoopInOrder)
{
    constexpr int Count = 2'000;
    Rail::Data<Body>* bodies = nullptr;
    network.AddStation<BodyStation<>>(Count, [](Body& body) { body.Value = body.Id * 2; }, DefaultChunkSize, &bodies);
    network.Tick(0.0);

    ASSERT_NE(bodies, nullptr);
    ASSERT_EQ(bodies->Size(), static_cast<std::size_t>(Count));
    for (int i = 0; i < Count; ++i)
    {
        ASSERT_EQ((*bodies)[i].Id, i);
        ASSERT_EQ((*bodies)[i].Value, i * 2);
    }
}

TEST_P(DataParallel, ContentsPersistAcrossTicks)
{
    // unlike events, a station's data is kept between ticks
    constexpr int Count = 500;
    Rail::Data<Body>* bodies = nullptr;
    network.AddStation<BodyStation<>>(Count, [](Body& body) { ++body.Value; }, DefaultChunkSize, &bodies);
    TickN(5);

    ASSERT_NE(bodies, nullptr);
    for (int i = 0; i < Count; ++i)
    {
        ASSERT_EQ((*bodies)[i].Value, 5) << "element " << i;
    }
}

TEST_P(DataParallel, UsesSeveralThreadsWhenThereAreWorkers)
{
    if (GetParam() == 1)
    {
        GTEST_SKIP() << "one thread has no workers to spread over";
    }

    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<BodyStation<>>(
        Count,
        [&](Body& body)
        {
            visits.Record(body);
            Spin(std::chrono::microseconds(20));
        }
    );
    network.Tick(0.0);

    ExpectEachVisited(visits, 1);
    EXPECT_GE(visits.Threads.size(), 2u);
}

TEST_P(DataParallel, OneThreadRunsOnTheTickingThread)
{
    if (GetParam() != 1)
    {
        GTEST_SKIP() << "only meaningful with one thread";
    }

    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<BodyStation<>>(Count, [&](Body& body) { visits.Record(body); });
    network.Tick(0.0);

    ExpectEachVisited(visits, 1);
    EXPECT_EQ(visits.Threads, (std::set{std::this_thread::get_id()}));
}

TEST_P(DataParallel, MainThreadedStationRunsOnTheTickingThread)
{
    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<MainThreadBodyStation>(Count, [&](Body& body) { visits.Record(body); });
    TickN(3);

    ExpectEachVisited(visits, 3);
    EXPECT_EQ(visits.Threads, (std::set{std::this_thread::get_id()}));
}

TEST_P(DataParallel, SeveralStationsLoopAtTheSameTime)
{
    // stations without ports share a stage, so all four loops can run at once
    constexpr int Count = 2'000;
    Visits a(Count), b(Count), c(Count), d(Count);
    network.AddStation<BodyStation<0>>(Count, [&](Body& body) { a.Record(body); });
    network.AddStation<BodyStation<1>>(Count, [&](Body& body) { b.Record(body); });
    network.AddStation<BodyStation<2>>(Count, [&](Body& body) { c.Record(body); });
    network.AddStation<BodyStation<3>>(Count, [&](Body& body) { d.Record(body); });
    TickN(3);

    for (Visits* visits : {&a, &b, &c, &d})
    {
        ExpectEachVisited(*visits, 3);
    }
}

TEST_P(DataParallel, ResultIsTheSameOnEveryThreadCount)
{
    constexpr int Count = 5'000;
    Rail::Data<Body>* bodies = nullptr;
    network.AddStation<BodyStation<>>(Count, [](Body& body) { body.Value += body.Id; }, DefaultChunkSize, &bodies);
    TickN(4);

    ASSERT_NE(bodies, nullptr);
    std::int64_t sum = 0;
    for (const Body& body : *bodies)
    {
        sum += body.Value;
    }
    // 4 ticks of 0 + 1 + ... + (Count - 1)
    EXPECT_EQ(sum, 4ll * Count * (Count - 1) / 2);
}

// ---- exceptions ----

TEST_P(DataParallel, ExceptionDeactivatesTheStation)
{
    std::atomic<int> calls = 0;
    network.AddStation<BodyStation<>>(
        1'000,
        [&](Body& body)
        {
            ++calls;
            if (body.Id == 500)
            {
                throw std::runtime_error("body 500 failed");
            }
        }
    );

    EXPECT_NO_THROW(TickN(5));

    // it only ran on the first tick
    EXPECT_LE(calls.load(), 1'000);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(DataParallel, ExceptionsFromEveryChunkAreReportedOnce)
{
    network.AddStation<BodyStation<>>(10'000, [](Body&) { throw std::runtime_error("every body fails"); });

    EXPECT_NO_THROW(TickN(3));

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(DataParallel, DataIsUsableAfterAnException)
{
    // the loop must be marked as finished even when it throws, or every later Add would assert
    Rail::Data<Body>* bodies = nullptr;
    network.AddStation<BodyStation<>>(
        1'000, [](Body&) { throw std::runtime_error("fails"); }, DefaultChunkSize, &bodies
    );
    network.Tick(0.0);

    ASSERT_NE(bodies, nullptr);
    bodies->Add(Body{.Id = 1'000});
    bodies->Remove(0);
    EXPECT_EQ(bodies->Size(), 1'000u);
}

TEST_P(DataParallel, OtherStationsKeepRunningAfterAnException)
{
    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<BodyStation<0>>(Count, [](Body&) { throw std::runtime_error("fails"); });
    network.AddStation<BodyStation<1>>(Count, [&](Body& body) { visits.Record(body); });
    TickN(4);

    ExpectEachVisited(visits, 4);
}

// ---- misuse ----

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

namespace
{
    // emits from inside its loop
    class EmitsInsideDataLoop : public Rail::Station
    {
    public:
        EmitsInsideDataLoop()
        {
            for (int i = 0; i < 100; ++i)
            {
                m_Bodies.Add(Body{.Id = i});
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Bodies.ParallelForEach(tick, DefaultChunkSize, [this](Body& body) { m_Out.Emit(Ping{.x = body.Id}); });
        }

    private:
        RAIL_DATA(m_Bodies, Body);
        RAIL_WRITE(m_Out, Ping);
    };

    void RunOneTick(std::function<void(Body&, Rail::Data<Body>&, const Rail::TickContext&)> step)
    {
        Rail::Data<Body>* bodies = nullptr;
        Rail::Network network;
        network.AddStation<BodyStation<>>(
            100, [&](Body& body) { step(body, *bodies, Rail::TickContext{}); }, DefaultChunkSize, &bodies
        );
        network.Tick(0.0);
    }
}

TEST(DataDeathTest, AddInsideItsOwnLoopExits)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        RunOneTick([](Body&, Rail::Data<Body>& bodies, const Rail::TickContext&) { bodies.Add(Body{}); }),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        ""
    );
}

TEST(DataDeathTest, RemoveInsideItsOwnLoopExits)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        RunOneTick([](Body&, Rail::Data<Body>& bodies, const Rail::TickContext&) { bodies.Remove(0); }),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        ""
    );
}

TEST(DataDeathTest, ClearInsideItsOwnLoopExits)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        RunOneTick([](Body&, Rail::Data<Body>& bodies, const Rail::TickContext&) { bodies.Clear(); }),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        ""
    );
}

TEST(DataDeathTest, LoopingAgainInsideItsOwnLoopExits)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        RunOneTick(
            [](Body&, Rail::Data<Body>& bodies, const Rail::TickContext& tick)
            { bodies.ParallelForEach(tick, DefaultChunkSize, [](Body&) {}); }
        ),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        ""
    );
}

TEST(DataDeathTest, EmittingInsideTheLoopExits)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            Rail::Network network;
            network.AddStation<EmitsInsideDataLoop>();
            network.Tick(0.0);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        ""
    );
}

#endif
