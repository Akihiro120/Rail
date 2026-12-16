// Tests for removing stations.
//
// A removed station runs OnDetach and stops ticking, and the network rebuilds its schedule around the stations left.
// Removing is only allowed between ticks (or from a listener), never while stations run.

#include "Rail.h"
#include "TestHelpers.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace RailTest;

namespace RemoveTest
{
    struct Seen
    {
        inline static Recorder<int> Pings;
        inline static Recorder<std::string> Calls;

        static void Reset()
        {
            Pings.clear();
            Calls.clear();
        }
    };

    // writes Ping{X} every tick and records its ticks and detach
    template <int X>
    class Writer : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Calls.push_back("tick " + std::to_string(X));
            m_Out.Emit(Ping{.x = X});
        }

        void OnDetach() override
        {
            Seen::Calls.push_back("detach " + std::to_string(X));
        }

    private:
        RAIL_WRITE(m_Out, Ping);
    };

    // share-writes Ping{X} after waiting DelayMs
    template <int X, int DelayMs = 0>
    class SharedWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            if constexpr (DelayMs > 0)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(DelayMs));
            }
            m_Out.Emit(Ping{.x = X});
        }

    private:
        RAIL_WRITE_SHARED(m_Out, Ping);
    };

    // writes Ping{X} for the next tick
    template <int X>
    class DeferredWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = X});
        }

    private:
        RAIL_WRITE_DEFER(m_Out, Ping);
    };

    class Reader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_In.Observe())
            {
                Seen::Pings.push_back(ping.x);
            }
        }

    private:
        RAIL_READ(m_In, Ping);
    };

    class ThrowsOnDetach : public Rail::Station
    {
    public:
        void OnDetach() override
        {
            throw std::runtime_error("detach failed");
        }
    };

    // tries to remove itself in the middle of a tick
    class RemovesItselfMidTick : public Rail::Station
    {
    public:
        explicit RemovesItselfMidTick(Rail::Network* network) : m_Network(network)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            m_Network->RemoveStation(this);
        }

    private:
        Rail::Network* m_Network;
    };

    // the station of type T in the network, found through a station that records its own address
    template <typename T>
    class Tracked : public T
    {
    public:
        explicit Tracked(Rail::Station** out)
        {
            *out = this;
        }
    };

    class RemoveStationTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Reset();
        }

        void TickTimes(int ticks)
        {
            for (int i = 0; i < ticks; ++i)
            {
                network.Tick(0.0);
            }
        }

        LogCapture logs;
        Rail::Network network;
    };
}

using namespace RemoveTest;

TEST_F(RemoveStationTest, RemovedStationDetachesAndStopsTicking)
{
    Rail::Station* writer = nullptr;
    network.AddStation<Tracked<Writer<1>>>(&writer);
    network.AddStation<Reader>();

    network.Tick(0.0);
    network.RemoveStation(writer);
    TickTimes(2);

    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"tick 1", "detach 1"}));
    EXPECT_EQ(Seen::Pings, (std::vector<int>{1}));
}

TEST_F(RemoveStationTest, RemovingByTypeRemovesEveryStationOfThatType)
{
    network.AddStation<Writer<1>>();
    network.AddStation<Writer<2>>();
    network.AddStation<Writer<1>>();
    network.AddStation<Reader>();

    network.RemoveStation<Writer<1>>();
    network.Tick(0.0);

    EXPECT_EQ(Seen::Pings, (std::vector<int>{2}));
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"detach 1", "detach 1", "tick 2"}));
}

TEST_F(RemoveStationTest, TheRestKeepTheirOrder)
{
    network.AddStation<Writer<1>>();
    network.AddStation<Writer<2>>();
    network.AddStation<Writer<3>>();
    network.AddStation<Reader>();

    network.Tick(0.0);
    network.RemoveStation<Writer<2>>();
    network.Tick(0.0);

    EXPECT_EQ(Seen::Pings, (std::vector<int>{1, 2, 3, 1, 3}));
}

TEST_F(RemoveStationTest, StationsAddedAfterARemovalShareWriteInAddOrder)
{
    // numbering stations by their position would give the new writer the same number as the slow one after the
    // removal; the new one finishes first on several threads, so its event would come before the slow one's
    Rail::Station* first = nullptr;
    network.AddStation<Tracked<SharedWriter<1>>>(&first);
    network.AddStation<SharedWriter<2>>();
    network.AddStation<SharedWriter<3, 20>>();

    network.RemoveStation(first);
    network.AddStation<SharedWriter<4>>();
    network.AddStation<Reader>();
    TickTimes(3);

    EXPECT_EQ(Seen::Pings, (std::vector<int>{2, 3, 4, 2, 3, 4, 2, 3, 4}));
}

TEST_F(RemoveStationTest, DeferredEventsFromARemovedStationStillArrive)
{
    Rail::Station* deferred = nullptr;
    network.AddStation<Tracked<DeferredWriter<7>>>(&deferred);
    network.AddStation<Reader>();

    network.Tick(0.0);
    network.RemoveStation(deferred);
    TickTimes(2);

    EXPECT_EQ(Seen::Pings, (std::vector<int>{7}));
}

TEST_F(RemoveStationTest, RemovingEveryStationLeavesAWorkingNetwork)
{
    network.AddStation<Writer<1>>();
    network.AddStation<Reader>();
    network.Tick(0.0);

    network.RemoveStation<Writer<1>>();
    network.RemoveStation<Reader>();
    TickTimes(2);

    network.AddStation<Writer<5>>();
    network.AddStation<Reader>();
    network.Tick(0.0);

    EXPECT_EQ(Seen::Pings, (std::vector<int>{1, 5}));
}

TEST_F(RemoveStationTest, RemovingAStationThatIsNotThereWarns)
{
    Rail::Station* writer = nullptr;
    network.AddStation<Tracked<Writer<1>>>(&writer);
    network.RemoveStation(writer);
    network.RemoveStation(writer);

    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 1);
}

TEST_F(RemoveStationTest, AThrowingOnDetachIsLoggedAndTheStationIsStillRemoved)
{
    network.AddStation<ThrowsOnDetach>();
    network.RemoveStation<ThrowsOnDetach>();
    network.Tick(0.0);

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
    EXPECT_EQ(network.DumpGraph(), "flowchart LR\n");
}

TEST_F(RemoveStationTest, TheGraphIsRebuilt)
{
    network.AddStation<Writer<1>>();
    network.AddStation<Reader>();
    network.Tick(0.0);
    EXPECT_NE(network.DumpGraph().find("s0 -->"), std::string::npos);

    network.RemoveStation<Writer<1>>();
    std::string graph = network.DumpGraph();
    EXPECT_EQ(graph.find("Writer"), std::string::npos);
    EXPECT_EQ(graph.find("-->"), std::string::npos);
}

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(RemoveStationDeathTest, RemovingDuringATickExits)
{
    EXPECT_EXIT(
        {
            // route log messages to stderr so the death test can match them
            Rail::Internal::SetLogCallback(
                [](Rail::LogType, const char* msg)
                {
                    std::fprintf(stderr, "%s\n", msg);
                }
            );

            Rail::Network network;
            network.AddStation<RemovesItselfMidTick>(&network);
            network.Tick(0.0);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "RemoveStation called during a tick"
    );
}

#endif
