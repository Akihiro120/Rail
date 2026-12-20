// Tests for ParallelForEach on modify ports.
//
// ParallelForEach(tick, chunkSize, fn) on a modify port calls fn(Rail::EventRef<T>) once for every unhandled event, splitting the
// events into chunks of chunkSize that may run on several threads. It must:
// - visit every unhandled event exactly once, and skip events handled by earlier stations, for any chunk size
// - let fn change its event through Mutable(), and later stations see the change, in the original order
// - let fn handle its event, hiding it from later stations but not from the rest of the same loop
// - spread the work over the pool when there is one, and stay on the calling thread when there isn't
// - rethrow an exception from fn on the station's thread, deactivating the station and discarding its handles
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

    class PongSource : public Rail::Station
    {
    public:
        explicit PongSource(int count) : m_Count(count)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            for (int i = 0; i < m_Count; ++i)
            {
                m_Out.Emit(Pong{.y = i});
            }
        }

    private:
        RAIL_WRITE(m_Out, Pong);
        int m_Count;
    };

    // handles every Ping whose x is even, with a plain Dispatch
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

    // what a dispatcher saw; shared between threads, so every field is safe to write concurrently
    struct Visits
    {
        explicit Visits(int count) : PerEvent(count)
        {
        }

        void Record(int x)
        {
            ++PerEvent[x];
            ++Calls;

            std::lock_guard lock(Mutex);
            Threads.insert(std::this_thread::get_id());
        }

        std::vector<std::atomic<int>> PerEvent;
        std::atomic<int> Calls = 0;

        std::mutex Mutex;
        std::set<std::thread::id> Threads;
    };

    // what ParallelDispatcher does to each event it is given
    enum class Action
    {
        Nothing,
        Double,    // Mutable().x *= 2
        HandleOdd, // Handle() every event whose x is odd
        HandleAll,
    };

    template <int Id = 0>
    class ParallelDispatcher : public Rail::Station
    {
    public:
        ParallelDispatcher(
            Visits* visits,
            Action action = Action::Nothing,
            std::size_t chunkSize = DefaultChunkSize,
            std::chrono::microseconds workPerEvent = {}
        )
            : m_Visits(visits), m_Action(action), m_ChunkSize(chunkSize), m_Work(workPerEvent)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_In.ParallelForEach(
                tick,
                m_ChunkSize,
                [this](Rail::EventRef<Ping> ping)
                {
                    m_Visits->Record(ping->x);
                    Spin(m_Work);

                    switch (m_Action)
                    {
                    case Action::Nothing:
                        break;
                    case Action::Double:
                        ping.Mutable().x *= 2;
                        break;
                    case Action::HandleOdd:
                        if (ping->x % 2 == 1)
                        {
                            ping.Handle();
                        }
                        break;
                    case Action::HandleAll:
                        ping.Handle();
                        break;
                    }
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

        RAIL_MODIFY(m_In, Ping);
        Visits* m_Visits;
        Action m_Action;
        std::size_t m_ChunkSize;
        std::chrono::microseconds m_Work;
    };

    // dispatches Pong, so it shares a stage with a Ping dispatcher
    class PongDispatcher : public Rail::Station
    {
    public:
        explicit PongDispatcher(Visits* visits) : m_Visits(visits)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_In.ParallelForEach(
                tick,
                DefaultChunkSize,
                [this](Rail::EventRef<Pong> pong)
                {
                    m_Visits->Record(pong->y);
                }
            );
        }

    private:
        RAIL_MODIFY(m_In, Pong);
        Visits* m_Visits;
    };

    class MainThreadDispatcher : public Rail::Station
    {
    public:
        RAIL_MAIN_THREADED();

        explicit MainThreadDispatcher(Visits* visits) : m_Visits(visits)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_In.ParallelForEach(
                tick,
                DefaultChunkSize,
                [this](Rail::EventRef<Ping> ping)
                {
                    m_Visits->Record(ping->x);
                }
            );
        }

    private:
        RAIL_MODIFY(m_In, Ping);
        Visits* m_Visits;
    };

    // records what a later station sees, in order
    class PingReader : public Rail::Station
    {
    public:
        explicit PingReader(std::vector<int>* seen) : m_Seen(seen)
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

    // handles every event, then throws from inside the loop when it sees x == throwOn, or on every event if
    // throwOn < 0
    class ThrowingDispatcher : public Rail::Station
    {
    public:
        ThrowingDispatcher(int throwOn, std::atomic<int>* ticks) : m_ThrowOn(throwOn), m_Ticks(ticks)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            ++*m_Ticks;
            m_In.ParallelForEach(
                tick,
                DefaultChunkSize,
                [this](Rail::EventRef<Ping> ping)
                {
                    ping.Handle();
                    if (m_ThrowOn < 0 || ping->x == m_ThrowOn)
                    {
                        throw std::runtime_error(std::format("dispatcher failed on {}", ping->x));
                    }
                }
            );
        }

    private:
        RAIL_MODIFY(m_In, Ping);
        int m_ThrowOn;
        std::atomic<int>* m_Ticks;
    };

    class EmitsWhileDispatching : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            m_In.ParallelForEach(
                tick,
                DefaultChunkSize,
                [this](Rail::EventRef<Ping> ping)
                {
                    m_Out.Emit(Pong{.y = ping->x});
                }
            );
        }

    private:
        RAIL_MODIFY(m_In, Ping);
        RAIL_WRITE(m_Out, Pong);
    };

    std::size_t HardwareThreads()
    {
        return std::max<std::size_t>(1, std::thread::hardware_concurrency());
    }

    std::vector<int> Range(int count, int step = 1, int multiplier = 1)
    {
        std::vector<int> values;
        for (int x = 0; x < count; x += step)
        {
            values.push_back(x * multiplier);
        }
        return values;
    }

    // the parameter is the thread count passed to SetThreadCount; 0 keeps the default
    class ParallelDispatch : public ::testing::TestWithParam<std::size_t>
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

    void ExpectEachVisited(const Visits& visits, int times)
    {
        for (std::size_t x = 0; x < visits.PerEvent.size(); ++x)
        {
            ASSERT_EQ(visits.PerEvent[x].load(), times) << "event " << x;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Threads, ParallelDispatch, ::testing::Values(1, 2, 0),
                         [](const auto& info)
                         { return info.param == 0 ? std::string("DefaultThreads") : std::format("{}Threads", info.param); });

// ---- every event exactly once ----

TEST_P(ParallelDispatch, VisitsEveryEventExactlyOnce)
{
    m_Fixture.reset();

    for (int count : {1, 2, 63, 64, 65, 127, 1000, 10'007})
    {
        Visits visits(count);
        Rail::Network local;
        UseThreads(local);
        local.AddStation<PingSource>(count);
        local.AddStation<ParallelDispatcher<>>(&visits);
        local.Tick(0.0);

        SCOPED_TRACE(std::format("{} events", count));
        EXPECT_EQ(visits.Calls.load(), count);
        ExpectEachVisited(visits, 1);
    }
}

TEST_P(ParallelDispatch, AnyChunkSizeVisitsEveryEventExactlyOnce)
{
    m_Fixture.reset();

    constexpr int Count = 1'000;
    for (std::size_t chunkSize : {std::size_t{1}, std::size_t{7}, std::size_t{64}, std::size_t{999}, std::size_t{5'000}})
    {
        Visits visits(Count);
        Rail::Network local;
        UseThreads(local);
        local.AddStation<PingSource>(Count);
        local.AddStation<ParallelDispatcher<>>(&visits, Action::Nothing, chunkSize);
        local.Tick(0.0);

        SCOPED_TRACE(std::format("chunk size {}", chunkSize));
        EXPECT_EQ(visits.Calls.load(), Count);
        ExpectEachVisited(visits, 1);
    }
}

TEST_P(ParallelDispatch, ManyChunksVisitEveryEventExactlyOnce)
{
    constexpr int Count = 20'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits, Action::Nothing, 16);
    network.Tick(0.0);

    EXPECT_EQ(visits.Calls.load(), Count);
    ExpectEachVisited(visits, 1);
}

TEST_P(ParallelDispatch, NoEventsMeansNoCalls)
{
    Visits visits(0);
    network.AddStation<PingSource>(0);
    network.AddStation<ParallelDispatcher<>>(&visits);
    TickN(3);

    EXPECT_EQ(visits.Calls.load(), 0);
}

TEST_P(ParallelDispatch, SkipsEventsHandledByEarlierStations)
{
    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<HandleEven>();
    network.AddStation<ParallelDispatcher<>>(&visits);
    network.Tick(0.0);

    EXPECT_EQ(visits.Calls.load(), Count / 2);
    for (int x = 0; x < Count; ++x)
    {
        ASSERT_EQ(visits.PerEvent[x].load(), x % 2 == 0 ? 0 : 1) << "event " << x;
    }
}

// ---- Mutable ----

TEST_P(ParallelDispatch, MutationsAreSeenByLaterStationsInOrder)
{
    constexpr int Count = 2'000;
    Visits visits(Count);
    std::vector<int> seen;
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits, Action::Double);
    network.AddStation<PingReader>(&seen);
    network.Tick(0.0);

    // every event doubled exactly once, and still in the order it was emitted
    EXPECT_EQ(seen, Range(Count, 1, 2));
}

TEST_P(ParallelDispatch, MutationsDoNotLeakIntoTheNextTick)
{
    // events last one tick, so each tick starts from freshly emitted values
    constexpr int Count = 500;
    Visits visits(Count);
    std::vector<int> seen;
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits, Action::Double);
    network.AddStation<PingReader>(&seen);
    TickN(3);

    std::vector<int> expected;
    for (int tick = 0; tick < 3; ++tick)
    {
        for (int x : Range(Count, 1, 2))
        {
            expected.push_back(x);
        }
    }
    EXPECT_EQ(seen, expected);
}

// ---- Handle ----

TEST_P(ParallelDispatch, HandledEventsAreHiddenFromLaterStations)
{
    constexpr int Count = 1'000;
    Visits visits(Count);
    std::vector<int> seen;
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits, Action::HandleOdd);
    network.AddStation<PingReader>(&seen);
    network.Tick(0.0);

    // the dispatcher saw everything; the reader only the even ones, in order
    ExpectEachVisited(visits, 1);
    EXPECT_EQ(seen, Range(Count, 2));
}

TEST_P(ParallelDispatch, HandlingDoesNotHideEventsFromTheRestOfTheSameLoop)
{
    // handles only take effect when the station commits, so handling every event must not make the loop skip any
    constexpr int Count = 5'000;
    Visits visits(Count);
    std::vector<int> seen;
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits, Action::HandleAll);
    network.AddStation<PingReader>(&seen);
    network.Tick(0.0);

    EXPECT_EQ(visits.Calls.load(), Count);
    ExpectEachVisited(visits, 1);
    EXPECT_TRUE(seen.empty());
}

TEST_P(ParallelDispatch, LaterDispatcherSeesOnlyUnhandledEvents)
{
    constexpr int Count = 1'000;
    Visits first(Count);
    Visits second(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<0>>(&first, Action::HandleOdd);
    network.AddStation<ParallelDispatcher<1>>(&second);
    network.Tick(0.0);

    ExpectEachVisited(first, 1);
    for (int x = 0; x < Count; ++x)
    {
        ASSERT_EQ(second.PerEvent[x].load(), x % 2 == 0 ? 1 : 0) << "event " << x;
    }
}

// ---- which threads it runs on ----

TEST_P(ParallelDispatch, UsesSeveralThreadsWhenThereAreWorkers)
{
    if (GetParam() == 1)
    {
        GTEST_SKIP() << "one thread has no workers to spread over";
    }

    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits, Action::Nothing, DefaultChunkSize, std::chrono::microseconds(20));
    network.Tick(0.0);

    ExpectEachVisited(visits, 1);
    EXPECT_GE(visits.Threads.size(), 2u);
}

TEST_P(ParallelDispatch, OneThreadRunsOnTheTickingThread)
{
    if (GetParam() != 1)
    {
        GTEST_SKIP() << "only meaningful with one thread";
    }

    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits);
    network.Tick(0.0);

    ExpectEachVisited(visits, 1);
    EXPECT_EQ(visits.Threads, (std::set{std::this_thread::get_id()}));
}

TEST_P(ParallelDispatch, MainThreadedStationRunsOnTheTickingThread)
{
    constexpr int Count = 1'000;
    Visits visits(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<MainThreadDispatcher>(&visits);
    TickN(3);

    ExpectEachVisited(visits, 3);
    EXPECT_EQ(visits.Threads, (std::set{std::this_thread::get_id()}));
}

// ---- several at once ----

TEST_P(ParallelDispatch, DispatchersOfDifferentTypesShareAStage)
{
    // a Ping and a Pong dispatcher don't conflict, so their loops can run at the same time
    constexpr int Count = 2'000;
    Visits pings(Count);
    Visits pongs(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<PongSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&pings);
    network.AddStation<PongDispatcher>(&pongs);
    TickN(3);

    ExpectEachVisited(pings, 3);
    ExpectEachVisited(pongs, 3);
}

TEST_P(ParallelDispatch, ResultIsTheSameOnEveryThreadCount)
{
    constexpr int Count = 5'000;
    Visits visits(Count);
    std::vector<int> seen;
    network.AddStation<PingSource>(Count);
    network.AddStation<ParallelDispatcher<>>(&visits, Action::Double);
    network.AddStation<PingReader>(&seen);
    TickN(4);

    std::int64_t sum = 0;
    for (int x : seen)
    {
        sum += x;
    }
    // 4 ticks of 2 * (0 + 1 + ... + (Count - 1))
    EXPECT_EQ(sum, 4ll * Count * (Count - 1));
}

// ---- exceptions ----

TEST_P(ParallelDispatch, ExceptionDeactivatesTheStation)
{
    std::atomic<int> ticks = 0;
    network.AddStation<PingSource>(1'000);
    network.AddStation<ThrowingDispatcher>(500, &ticks);

    EXPECT_NO_THROW(TickN(5));

    EXPECT_EQ(ticks.load(), 1);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(ParallelDispatch, ExceptionsFromEveryChunkAreReportedOnce)
{
    std::atomic<int> ticks = 0;
    network.AddStation<PingSource>(10'000);
    network.AddStation<ThrowingDispatcher>(-1, &ticks);

    EXPECT_NO_THROW(TickN(3));

    EXPECT_EQ(ticks.load(), 1);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(ParallelDispatch, HandlesFromAThrowingLoopAreDiscarded)
{
    // the dispatcher handles every event before throwing, but a station that throws is rolled back,
    // so a later reader still sees every event
    constexpr int Count = 1'000;
    std::atomic<int> ticks = 0;
    std::vector<int> seen;
    network.AddStation<PingSource>(Count);
    network.AddStation<ThrowingDispatcher>(Count / 2, &ticks);
    network.AddStation<PingReader>(&seen);
    network.Tick(0.0);

    EXPECT_EQ(seen, Range(Count));
}

TEST_P(ParallelDispatch, OtherStationsKeepRunningAfterAnException)
{
    constexpr int Count = 1'000;
    std::atomic<int> ticks = 0;
    Visits pongs(Count);
    network.AddStation<PingSource>(Count);
    network.AddStation<PongSource>(Count);
    network.AddStation<ThrowingDispatcher>(0, &ticks);
    network.AddStation<PongDispatcher>(&pongs);
    TickN(4);

    EXPECT_EQ(ticks.load(), 1);
    ExpectEachVisited(pongs, 4);
}

// ---- emitting inside the loop ----

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(ParallelDispatchDeathTest, EmittingInsideTheLoopExits)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            Rail::Network network;
            network.AddStation<PingSource>(100);
            network.AddStation<EmitsWhileDispatching>();
            network.Tick(0.0);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        ""
    );
}

#endif
