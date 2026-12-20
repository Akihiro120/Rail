// Tests for exceptions thrown from OnTick.
//
// A station that throws is logged and deactivated, and the network keeps running. That must hold wherever the
// station runs: on a worker, on the ticking thread when it is alone in its stage, or because it is main-threaded.
// Whatever the station emitted or handled before it threw is discarded, the same as a failed OnAttach.

#include "Rail.h"
#include "TestHelpers.h"
#include <atomic>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace RailTest;

namespace
{
    // counts its ticks and throws on one of them
    template <int Id>
    class Thrower : public Rail::Station
    {
    public:
        Thrower(std::uint64_t throwOn, std::atomic<int>* ticks, Rail::Station** self = nullptr)
            : m_ThrowOn(throwOn), m_Ticks(ticks)
        {
            if (self)
            {
                *self = this;
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            ++*m_Ticks;
            if (tick.Number == m_ThrowOn)
            {
                throw std::runtime_error(std::format("thrower {} failed", Id));
            }
        }

    private:
        std::uint64_t m_ThrowOn;
        std::atomic<int>* m_Ticks;
    };

    class MainThreadThrower : public Rail::Station
    {
    public:
        RAIL_MAIN_THREADED();

        explicit MainThreadThrower(std::atomic<int>* ticks) : m_Ticks(ticks)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            ++*m_Ticks;
            throw std::runtime_error("main thread thrower failed");
        }

    private:
        std::atomic<int>* m_Ticks;
    };

    // declares no ports, so it shares a stage with any other station without ports
    template <int Id>
    class Counter : public Rail::Station
    {
    public:
        explicit Counter(std::atomic<int>* ticks) : m_Ticks(ticks)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            ++*m_Ticks;
        }

    private:
        std::atomic<int>* m_Ticks;
    };

    template <int Value>
    class PingWriter : public Rail::Station
    {
    public:
        RAIL_WRITE(m_Out, Ping);

        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = Value});
        }
    };

    // declares a Ping port, so later Ping stations run after it, but throws before emitting anything
    class ThrowBeforeEmitting : public Rail::Station
    {
    public:
        RAIL_WRITE(m_Out, Ping);

        void OnTick(Rail::TickContext) override
        {
            throw std::runtime_error("failed before emitting");
        }
    };

    class EmitThenThrow : public Rail::Station
    {
    public:
        RAIL_WRITE(m_Out, Ping);

        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = 99});
            throw std::runtime_error("failed after emitting");
        }
    };

    class DeferThenThrow : public Rail::Station
    {
    public:
        RAIL_WRITE_DEFER(m_Out, Ping);

        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = 99});
            throw std::runtime_error("failed after emitting deferred");
        }
    };

    class HandleThenThrow : public Rail::Station
    {
    public:
        RAIL_MODIFY(m_In, Ping);

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_In.Dispatch())
            {
                ping.Handle();
            }
            throw std::runtime_error("failed after handling");
        }
    };

    class PingReader : public Rail::Station
    {
    public:
        explicit PingReader(std::vector<int>* seen) : m_Seen(seen)
        {
        }

        RAIL_READ(m_In, Ping);

        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_In.Observe())
            {
                m_Seen->push_back(ping.x);
            }
        }

    private:
        std::vector<int>* m_Seen;
    };

    int CountContaining(const LogCapture& logs, Rail::LogType type, const std::string& text)
    {
        int count = 0;
        for (const LogEntry& entry : logs.Entries())
        {
            count += entry.Type == type && entry.Message.find(text) != std::string::npos;
        }
        return count;
    }

    void TickN(Rail::Network& network, int ticks)
    {
        for (int i = 0; i < ticks; ++i)
        {
            network.Tick(0.0);
        }
    }

    // runs every test on the ticking thread alone, and with a worker
    class StationError : public ::testing::TestWithParam<std::size_t>
    {
    protected:
        void SetUp() override
        {
            if (std::thread::hardware_concurrency() < GetParam())
            {
                GTEST_SKIP() << "needs " << GetParam() << " hardware threads";
            }
            network.SetThreadCount(GetParam());
        }

        LogCapture logs;
        Rail::Network network;
    };
}

INSTANTIATE_TEST_SUITE_P(Threads, StationError, ::testing::Values(1, 2),
                         [](const auto& info) { return std::format("{}Threads", info.param); });

// ---- where the station runs ----

TEST_P(StationError, ThrowingStationInASharedStageIsDeactivated)
{
    // the thrower shares its stage with a counter, so it is handed to the pool
    std::atomic<int> thrower = 0;
    std::atomic<int> counter = 0;
    network.AddStation<Thrower<0>>(0, &thrower);
    network.AddStation<Counter<0>>(&counter);

    EXPECT_NO_THROW(TickN(network, 5));

    EXPECT_EQ(thrower.load(), 1);
    EXPECT_EQ(counter.load(), 5);
    EXPECT_EQ(CountContaining(logs, Rail::LogType::Error, "thrower 0 failed"), 1);
}

TEST_P(StationError, ThrowingStationAloneInItsStageIsDeactivated)
{
    // a single-station stage runs on the ticking thread, outside the pool
    std::atomic<int> thrower = 0;
    network.AddStation<Thrower<0>>(0, &thrower);

    EXPECT_NO_THROW(TickN(network, 5));

    EXPECT_EQ(thrower.load(), 1);
    EXPECT_EQ(CountContaining(logs, Rail::LogType::Error, "thrower 0 failed"), 1);
}

TEST_P(StationError, ThrowingMainThreadedStationIsDeactivated)
{
    std::atomic<int> thrower = 0;
    std::atomic<int> counter = 0;
    network.AddStation<MainThreadThrower>(&thrower);
    network.AddStation<Counter<0>>(&counter);

    EXPECT_NO_THROW(TickN(network, 5));

    EXPECT_EQ(thrower.load(), 1);
    EXPECT_EQ(counter.load(), 5);
    EXPECT_EQ(CountContaining(logs, Rail::LogType::Error, "main thread thrower failed"), 1);
}

// ---- what happens to the network ----

TEST_P(StationError, StationRunsNormallyUntilItThrows)
{
    std::atomic<int> thrower = 0;
    std::atomic<int> counter = 0;
    network.AddStation<Thrower<0>>(3, &thrower);
    network.AddStation<Counter<0>>(&counter);

    TickN(network, 10);

    // ticks 0, 1 and 2 succeed, tick 3 throws, and it never runs again
    EXPECT_EQ(thrower.load(), 4);
    EXPECT_EQ(counter.load(), 10);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(StationError, SeveralThrowingStationsAreEachDeactivated)
{
    std::atomic<int> first = 0;
    std::atomic<int> second = 0;
    std::atomic<int> counter = 0;
    network.AddStation<Thrower<0>>(0, &first);
    network.AddStation<Thrower<1>>(2, &second);
    network.AddStation<Counter<0>>(&counter);

    TickN(network, 6);

    EXPECT_EQ(first.load(), 1);
    EXPECT_EQ(second.load(), 3);
    EXPECT_EQ(counter.load(), 6);
    EXPECT_EQ(CountContaining(logs, Rail::LogType::Error, "thrower 0 failed"), 1);
    EXPECT_EQ(CountContaining(logs, Rail::LogType::Error, "thrower 1 failed"), 1);
}

TEST_P(StationError, ThrowingStationIsInactiveAndCanBeReactivated)
{
    std::atomic<int> thrower = 0;
    Rail::Station* station = nullptr;
    network.AddStation<Thrower<0>>(0, &thrower, &station);
    ASSERT_NE(station, nullptr);

    TickN(network, 1);
    EXPECT_FALSE(station->Self.IsActive());

    // it only threw on tick 0, so once reactivated it runs again
    station->Self.Activate();
    TickN(network, 2);

    EXPECT_TRUE(station->Self.IsActive());
    EXPECT_EQ(thrower.load(), 3);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_P(StationError, LaterStationsStillRun)
{
    // the reader depends on the thrower's event type, so it runs in a later stage
    std::vector<int> seen;
    network.AddStation<ThrowBeforeEmitting>();
    network.AddStation<PingWriter<1>>();
    network.AddStation<PingReader>(&seen);

    TickN(network, 3);

    EXPECT_EQ(seen, (std::vector<int>{1, 1, 1}));
}

// ---- events from a station that threw ----

TEST_P(StationError, EventsEmittedBeforeThrowingAreDiscarded)
{
    std::vector<int> seen;
    network.AddStation<EmitThenThrow>();
    network.AddStation<PingReader>(&seen);

    TickN(network, 2);

    EXPECT_TRUE(seen.empty());
}

TEST_P(StationError, EventsEmittedBeforeThrowingAreNotCommittedByTheNextWriter)
{
    // the next writer of the same type commits the batch; the thrower's event must not go with it
    std::vector<int> seen;
    network.AddStation<EmitThenThrow>();
    network.AddStation<PingWriter<1>>();
    network.AddStation<PingReader>(&seen);

    TickN(network, 1);

    EXPECT_EQ(seen, (std::vector<int>{1}));
}

TEST_P(StationError, DeferredEventsEmittedBeforeThrowingAreDiscarded)
{
    std::vector<int> seen;
    network.AddStation<DeferThenThrow>();
    network.AddStation<PingWriter<1>>();
    network.AddStation<PingReader>(&seen);

    TickN(network, 2);

    EXPECT_EQ(seen, (std::vector<int>{1, 1}));
}

TEST_P(StationError, HandlesMadeBeforeThrowingAreDiscarded)
{
    // the thrower handles the first writer's event, then throws, so the reader must still see it
    std::vector<int> seen;
    network.AddStation<PingWriter<1>>();
    network.AddStation<HandleThenThrow>();
    network.AddStation<PingWriter<2>>();
    network.AddStation<PingReader>(&seen);

    TickN(network, 1);

    EXPECT_EQ(seen, (std::vector<int>{1, 2}));
}
