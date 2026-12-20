// Tests for ParallelForEach on read ports.
//
// ParallelForEach(tick, chunkSize, fn) on a read port calls fn(const T&) once for every unhandled event, splitting the events into
// chunks of chunkSize that may run on several threads. It must:
// - visit every unhandled event exactly once, and skip handled ones, for any chunk size
// - see the same events as Observe, on any number of threads
// - spread the work over the pool when there is one, and stay on the calling thread when there isn't
//   (main-threaded stations, or a single thread)
// - rethrow an exception from fn on the station's thread, so the station is deactivated, without hanging
// - work when several stations in one stage use it at the same time
// - assert, in Debug, when fn emits an event
//
// Every test runs with 1 thread, 2 threads and the default thread count.

#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace RailTest;

namespace
{
    // the chunk size used unless a test says otherwise
    constexpr std::size_t DefaultChunkSize = 64;

    // emits Ping{.x = 0} .. Ping{.x = count - 1} every tick
    class PingSource : public Rail::Station
    {
    public:
        explicit PingSource(int count) : m_Count(count)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            for (int i = 0; i < m_Count; ++i)
            {
                m_Out.Emit(Ping{.x = i});
            }
        }

    private:
        RAIL_WRITE(m_Out, Ping);
        int m_Count;
    };

    // handles every event whose x is even, so later readers only see the odd ones
    class HandleEven : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_In.Dispatch())
            {
                if (ping->x % 2 == 0)
                {
                    ping.Handle();
                }
            }
        }

    private:
        RAIL_MODIFY(m_In, Ping);
    };

    // what a ParallelObserver saw; shared between threads, so every field is safe to write concurrently
    struct Visits
    {
        explicit Visits(int count) : PerEvent(count)
        {
        }

        void Record(const Ping& ping)
        {
            ++PerEvent[ping.x];
            ++Calls;
            Sum += ping.x;

            std::lock_guard lock(Mutex);
            Threads.insert(std::this_thread::get_id());
        }

        std::vector<std::atomic<int>> PerEvent;
        std::atomic<int> Calls = 0;
        std::atomic<std::int64_t> Sum = 0;

        std::mutex Mutex;
        std::set<std::thread::id> Threads;
    };

    // records every event it is given through ParallelForEach. Id lets several of them share a stage
    template <int Id = 0>
    class ParallelObserver : public Rail::Station
    {
    public:
        explicit ParallelObserver(
            Visits* visits, std::chrono::microseconds workPerEvent = {}, std::size_t chunkSize = DefaultChunkSize
        )
            : m_Visits(visits), m_Work(workPerEvent), m_ChunkSize(chunkSize)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_In.ParallelForEach(
                tick,
                m_ChunkSize,
                [this](const Ping& ping)
                {
                    m_Visits->Record(ping);
                    Spin(m_Work);
                }
            );
        }

    private:
        static void Spin(std::chrono::microseconds duration)
        {
            auto end = std::chrono::steady_clock::now() + duration;
            while (std::chrono::steady_clock::now() < end)
            {
            }
        }

        RAIL_READ(m_In, Ping);
        Visits* m_Visits;
        std::chrono::microseconds m_Work;
        std::size_t m_ChunkSize;
    };

    class MainThreadParallelObserver : public Rail::Station
    {
    public:
        RAIL_MAIN_THREADED();

        explicit MainThreadParallelObserver(Visits* visits) : m_Visits(visits)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_In.ParallelForEach(
                tick,
                DefaultChunkSize,
                [this](const Ping& ping)
                {
                    m_Visits->Record(ping);
                }
            );
        }

    private:
        RAIL_READ(m_In, Ping);
        Visits* m_Visits;
    };

    // collects what plain Observe sees, to compare against
    class SerialObserver : public Rail::Station
    {
    public:
        explicit SerialObserver(std::vector<int>* seen) : m_Seen(seen)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_In.Observe())
            {
                m_Seen->push_back(ping.x);
            }
        }

    private:
        RAIL_READ(m_In, Ping);
        std::vector<int>* m_Seen;
    };

    // throws from inside ParallelForEach when it sees an event with x == throwOn, or on every event if throwOn < 0
    class ThrowingObserver : public Rail::Station
    {
    public:
        ThrowingObserver(int throwOn, std::atomic<int>* ticks) : m_ThrowOn(throwOn), m_Ticks(ticks)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            ++*m_Ticks;
            m_In.ParallelForEach(
                tick,
                DefaultChunkSize,
                [this](const Ping& ping)
                {
                    if (m_ThrowOn < 0 || ping.x == m_ThrowOn)
                    {
                        throw std::runtime_error(std::format("observer failed on {}", ping.x));
                    }
                }
            );
        }

    private:
        RAIL_READ(m_In, Ping);
        int m_ThrowOn;
        std::atomic<int>* m_Ticks;
    };

    // emits from inside ParallelForEach, which is not allowed
    class EmitsWhileObserving : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            m_In.ParallelForEach(
                tick,
                DefaultChunkSize,
                [this](const Ping& ping)
                {
                    m_Out.Emit(Pong{.y = ping.x});
                }
            );
        }

    private:
        RAIL_READ(m_In, Ping);
        RAIL_WRITE(m_Out, Pong);
    };

    std::size_t HardwareThreads()
    {
        return std::max<std::size_t>(1, std::thread::hardware_concurrency());
    }

    // the parameter is the thread count passed to SetThreadCount; 0 keeps the default
    class ParallelObserve : public ::testing::TestWithParam<std::size_t>
    {
    protected:
        void SetUp() override
        {
            if (HardwareThreads() < GetParam())
            {
                GTEST_SKIP() << "needs " << GetParam() << " hardware threads";
            }
            if (GetParam() != 0)
            {
                network.SetThreadCount(GetParam());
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

    void ExpectEachVisited(const Visits& visits, int times)
    {
        for (std::size_t x = 0; x < visits.PerEvent.size(); ++x)
        {
            ASSERT_EQ(visits.PerEvent[x].load(), times) << "event " << x;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Threads, ParallelObserve, ::testing::Values(1, 2, 0),
                         [](const auto& info)
                         { return info.param == 0 ? std::string("DefaultThreads") : std::format("{}Threads", info.param); });

// ---- every event exactly once ----

TEST_P(ParallelObserve, VisitsEveryEventExactlyOnce)
{
    m_Fixture.reset();

    // around the chunk size, uneven, and large
    for (int count : {1, 2, 63, 64, 65, 127, 1000, 10'007})
    {
        Visits visits(count);
        Rail::Network local;
        if (GetParam() != 0)
        {
            local.SetThreadCount(GetParam());
        }
        local.AddStation<PingSource>(count);
        local.AddStation<ParallelObserver<>>(&visits);
        local.Tick(0.0);

        SCOPED_TRACE(std::format("{} events", count));
        EXPECT_EQ(visits.Calls.load(), count);
        ExpectEachVisited(visits, 1);
    }
}

TEST_P(ParallelObserve, AnyChunkSizeVisitsEveryEventExactlyOnce)
{
    m_Fixture.reset();

    // one event per chunk, a size that doesn't divide the count, and one chunk bigger than all the events
    constexpr int Count = 1'000;
    for (std::size_t chunkSize : {std::size_t{1}, std::size_t{7}, std::size_t{64}, std::size_t{999}, std::size_t{5'000}})
    {
        Visits visits(Count);
        Rail::Network local;
        if (GetParam() != 0)
        {
            local.SetThreadCount(GetParam());
        }
        local.AddStation<PingSource>(Count);
        local.AddStation<ParallelObserver<>>(&visits, std::chrono::microseconds(0), chunkSize);
        local.Tick(0.0);

        SCOPED_TRACE(std::format("chunk size {}", chunkSize));
        EXPECT_EQ(visits.Calls.load(), Count);
        ExpectEachVisited(visits, 1);
    }
}

TEST_P(ParallelObserve, ManyChunksVisitEveryEventExactlyOnce)
{
    // far more chunks than threads, and more than a fixed-size chunk array is likely to hold
    constexpr int Count = 20'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelObserver<>>(&visits, std::chrono::microseconds(0), 16);
    network.Tick(0.0);

    EXPECT_EQ(visits.Calls.load(), Count);
    ExpectEachVisited(visits, 1);
}

TEST_P(ParallelObserve, NoEventsMeansNoCalls)
{
    Visits visits(0);
    network.AddStation<PingSource>(0);
    network.AddStation<ParallelObserver<>>(&visits);
    TickN(3);

    EXPECT_EQ(visits.Calls.load(), 0);
}

TEST_P(ParallelObserve, VisitsEveryEventOnEveryTick)
{
    constexpr int Count = 500;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelObserver<>>(&visits);
    TickN(10);

    EXPECT_EQ(visits.Calls.load(), Count * 10);
    ExpectEachVisited(visits, 10);
}

// ---- same events as Observe ----

TEST_P(ParallelObserve, SeesTheSameEventsAsObserve)
{
    constexpr int Count = 2'000;
    Visits visits(Count);
    std::vector<int> serial;
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelObserver<>>(&visits);
    network.AddStation<SerialObserver>(&serial);
    network.Tick(0.0);

    ASSERT_EQ(serial.size(), static_cast<std::size_t>(Count));
    std::int64_t serialSum = 0;
    for (int x : serial)
    {
        serialSum += x;
        EXPECT_EQ(visits.PerEvent[x].load(), 1) << "event " << x;
    }
    EXPECT_EQ(visits.Sum.load(), serialSum);
}

TEST_P(ParallelObserve, SkipsHandledEvents)
{
    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<HandleEven>();
    network.AddStation<ParallelObserver<>>(&visits);
    network.Tick(0.0);

    EXPECT_EQ(visits.Calls.load(), Count / 2);
    for (int x = 0; x < Count; ++x)
    {
        ASSERT_EQ(visits.PerEvent[x].load(), x % 2 == 0 ? 0 : 1) << "event " << x;
    }
}

// ---- which threads it runs on ----

TEST_P(ParallelObserve, UsesSeveralThreadsWhenThereAreWorkers)
{
    if (GetParam() == 1)
    {
        GTEST_SKIP() << "one thread has no workers to spread over";
    }

    // slow enough per event that the workers wake up and take chunks before the caller has done them all
    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelObserver<>>(&visits, std::chrono::microseconds(20));
    network.Tick(0.0);

    ExpectEachVisited(visits, 1);
    EXPECT_GE(visits.Threads.size(), 2u);
}

TEST_P(ParallelObserve, OneThreadRunsOnTheTickingThread)
{
    if (GetParam() != 1)
    {
        GTEST_SKIP() << "only meaningful with one thread";
    }

    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelObserver<>>(&visits);
    network.Tick(0.0);

    ExpectEachVisited(visits, 1);
    EXPECT_EQ(visits.Threads, (std::set{std::this_thread::get_id()}));
}

TEST_P(ParallelObserve, MainThreadedStationRunsOnTheTickingThread)
{
    // parallel loops in a main-threaded station stay on the main thread, whatever the thread count
    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<MainThreadParallelObserver>(&visits);
    TickN(3);

    ExpectEachVisited(visits, 3);
    EXPECT_EQ(visits.Threads, (std::set{std::this_thread::get_id()}));
}

// ---- several at once ----

TEST_P(ParallelObserve, SeveralStationsInOneStage)
{
    // readers never conflict, so all four share a stage and run their loops at the same time
    constexpr int Count = 1'000;
    Visits a(Count), b(Count), c(Count), d(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelObserver<0>>(&a);
    network.AddStation<ParallelObserver<1>>(&b);
    network.AddStation<ParallelObserver<2>>(&c);
    network.AddStation<ParallelObserver<3>>(&d);
    TickN(5);

    for (Visits* visits : {&a, &b, &c, &d})
    {
        EXPECT_EQ(visits->Calls.load(), Count * 5);
        ExpectEachVisited(*visits, 5);
    }
}

TEST_P(ParallelObserve, ResultIsTheSameOnEveryThreadCount)
{
    constexpr int Count = 5'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelObserver<>>(&visits);
    TickN(4);

    // 4 ticks of 0 + 1 + ... + (Count - 1)
    EXPECT_EQ(visits.Sum.load(), 4ll * Count * (Count - 1) / 2);
}

// ---- exceptions ----

TEST_P(ParallelObserve, ExceptionDeactivatesTheStation)
{
    std::atomic<int> ticks = 0;
    network.AddStation<PingSource>(1'000);
    network.AddStation<ThrowingObserver>(500, &ticks);

    EXPECT_NO_THROW(TickN(5));

    // it threw on the first tick and never ran again
    EXPECT_EQ(ticks.load(), 1);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(ParallelObserve, ExceptionsFromEveryChunkAreReportedOnce)
{
    std::atomic<int> ticks = 0;
    network.AddStation<PingSource>(10'000);
    network.AddStation<ThrowingObserver>(-1, &ticks);

    EXPECT_NO_THROW(TickN(3));

    EXPECT_EQ(ticks.load(), 1);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(ParallelObserve, OtherStationsKeepRunningAfterAnException)
{
    constexpr int Count = 1'000;
    std::atomic<int> ticks = 0;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ThrowingObserver>(0, &ticks);
    network.AddStation<ParallelObserver<>>(&visits);
    TickN(4);

    EXPECT_EQ(ticks.load(), 1);
    ExpectEachVisited(visits, 4);
}

// ---- emitting inside the loop ----

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(ParallelObserveDeathTest, EmittingInsideTheLoopExits)
{
    // the pool's threads are created inside the child process, so the fork is safe
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            Rail::Network network;
            network.AddStation<PingSource>(100);
            network.AddStation<EmitsWhileObserving>();
            network.Tick(0.0);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        ""
    );
}

#endif
