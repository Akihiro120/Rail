// Tests for the profiler hooks and the dependency graph dump.

#include "Rail.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace RailTest;

namespace ProfileTest
{
    // one call to a hook or to OnTick, and the thread it happened on
    struct Call
    {
        std::string What;
        std::string Station;
        std::thread::id Thread;
    };

    struct Seen
    {
        inline static std::mutex Mutex;
        inline static std::vector<Call> Calls;

        static void Record(std::string what, std::string_view station)
        {
            std::lock_guard lock(Mutex);
            Calls.push_back(Call{std::move(what), std::string(station), std::this_thread::get_id()});
        }

        static int Count(const std::string& what)
        {
            int count = 0;
            for (const Call& call : Calls)
            {
                count += call.What == what;
            }
            return count;
        }
    };

    class Writer : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Record("tick", Self.Name());
            m_Out.Emit(Ping{.x = 1});
        }

    private:
        RAIL_WRITE(m_Out, Ping);
    };

    class Reader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Record("tick", Self.Name());
        }

    private:
        RAIL_READ(m_In, Ping);
    };

    class OtherReader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Record("tick", Self.Name());
        }

    private:
        RAIL_READ(m_In, Ping);
    };

    class Thrower : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Record("tick", Self.Name());
            throw std::runtime_error("failed");
        }
    };

    class MainThreadedReader : public Rail::Station
    {
    public:
        RAIL_MAIN_THREADED();

    private:
        RAIL_READ(m_In, Ping);
    };

    class PingPongWriter : public Rail::Station
    {
        RAIL_WRITE(m_Ping, Ping);
        RAIL_WRITE(m_Pong, Pong);
    };

    class PingPongReader : public Rail::Station
    {
        RAIL_READ(m_Ping, Ping);
        RAIL_READ(m_Pong, Pong);
        RAIL_READ(m_PingAgain, Ping);
    };

    class SharedWriter : public Rail::Station
    {
        RAIL_WRITE_SHARED(m_Out, Ping);
    };

    template <typename T>
    class Holder : public Rail::Station
    {
        RAIL_READ(m_In, Ping);
    };

    class ProfilerTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Calls.clear();
            network.SetProfilerHooks(
                [](std::string_view station) { Seen::Record("begin", station); },
                [](std::string_view station) { Seen::Record("end", station); }
            );
        }

        LogCapture logs;
        Rail::Network network;
    };

    class GraphTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Calls.clear();
        }

        bool Contains(const std::string& graph, const std::string& text)
        {
            return graph.find(text) != std::string::npos;
        }

        LogCapture logs;
        Rail::Network network;
    };
}

using namespace ProfileTest;

// ---- profiler hooks ----

TEST_F(ProfilerTest, HooksRunAroundEveryStationEachTick)
{
    network.AddStation<Writer>();
    network.AddStation<Reader>();
    network.AddStation<OtherReader>();

    for (int i = 0; i < 4; ++i)
    {
        network.Tick(0.0);
    }

    EXPECT_EQ(Seen::Count("begin"), 12);
    EXPECT_EQ(Seen::Count("end"), 12);
    EXPECT_EQ(Seen::Count("tick"), 12);
}

TEST_F(ProfilerTest, BeginTickAndEndHappenInOrderOnTheSameThread)
{
    network.AddStation<Writer>();
    network.AddStation<Reader>();
    network.AddStation<OtherReader>();
    network.Tick(0.0);

    // each station's calls are begin, tick, end, all on the thread that ran it
    for (const std::string station : {"Writer", "Reader", "OtherReader"})
    {
        std::vector<Call> calls;
        for (const Call& call : Seen::Calls)
        {
            if (call.Station == "ProfileTest::" + station)
            {
                calls.push_back(call);
            }
        }

        ASSERT_EQ(calls.size(), 3u) << station;
        EXPECT_EQ(calls[0].What, "begin");
        EXPECT_EQ(calls[1].What, "tick");
        EXPECT_EQ(calls[2].What, "end");
        EXPECT_EQ(calls[0].Thread, calls[1].Thread);
        EXPECT_EQ(calls[1].Thread, calls[2].Thread);
    }
}

TEST_F(ProfilerTest, InactiveStationsAreNotReported)
{
    network.AddStation<Thrower>();
    network.AddStation<Writer>();

    // the thrower is deactivated on the first tick, so the second only reports the writer
    network.Tick(0.0);
    Seen::Calls.clear();
    network.Tick(0.0);

    EXPECT_EQ(Seen::Count("begin"), 1);
    EXPECT_EQ(Seen::Count("end"), 1);
}

TEST_F(ProfilerTest, EndIsReportedWhenAStationThrows)
{
    network.AddStation<Thrower>();
    network.Tick(0.0);

    EXPECT_EQ(Seen::Count("begin"), 1);
    EXPECT_EQ(Seen::Count("end"), 1);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST(Profiler, TickingWithoutHooksWorks)
{
    LogCapture logs;
    Rail::Network network;
    network.AddStation<Writer>();
    network.Tick(0.0);

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 0);
}

// ---- graph dump ----

TEST_F(GraphTest, ListsEveryStation)
{
    network.AddStation<Writer>();
    network.AddStation<MainThreadedReader>();

    std::string graph = network.DumpGraph();
    EXPECT_TRUE(graph.starts_with("flowchart LR\n"));
    EXPECT_TRUE(Contains(graph, "s0[\"ProfileTest::Writer (#0)\"]"));
    EXPECT_TRUE(Contains(graph, "s1[\"ProfileTest::MainThreadedReader (#1, main thread)\"]"));
}

TEST_F(GraphTest, EdgesNameTheEventTypes)
{
    network.AddStation<Writer>();
    network.AddStation<Reader>();

    EXPECT_TRUE(Contains(network.DumpGraph(), "s0 -->|\"RailTest::Ping\"| s1"));
}

TEST_F(GraphTest, ReadersDoNotDependOnEachOther)
{
    network.AddStation<Writer>();
    network.AddStation<Reader>();
    network.AddStation<OtherReader>();

    std::string graph = network.DumpGraph();
    EXPECT_TRUE(Contains(graph, "s0 -->|\"RailTest::Ping\"| s1"));
    EXPECT_TRUE(Contains(graph, "s0 -->|\"RailTest::Ping\"| s2"));
    EXPECT_FALSE(Contains(graph, "s1 -->"));
}

TEST_F(GraphTest, EachTypeIsListedOnce)
{
    network.AddStation<PingPongWriter>();
    network.AddStation<PingPongReader>();

    EXPECT_TRUE(Contains(network.DumpGraph(), "s0 -->|\"RailTest::Ping, RailTest::Pong\"| s1"));
}

TEST_F(GraphTest, SharedWritersHaveNoEdgeBetweenThem)
{
    network.AddStation<SharedWriter>();
    network.AddStation<SharedWriter>();
    network.AddStation<Reader>();

    std::string graph = network.DumpGraph();
    EXPECT_FALSE(Contains(graph, "s0 -->|\"RailTest::Ping\"| s1"));
    EXPECT_TRUE(Contains(graph, "s0 -->|\"RailTest::Ping\"| s2"));
    EXPECT_TRUE(Contains(graph, "s1 -->|\"RailTest::Ping\"| s2"));
}

TEST_F(GraphTest, AngleBracketsAndQuotesAreEscaped)
{
    network.AddStation<Holder<int>>();

    std::string graph = network.DumpGraph();
    EXPECT_TRUE(Contains(graph, "Holder#60;int#62;"));
    EXPECT_FALSE(Contains(graph, "<"));
}

TEST_F(GraphTest, DumpingBeforeTheFirstTickLeavesTheNetworkWorking)
{
    network.AddStation<Writer>();
    network.AddStation<Reader>();
    std::string before = network.DumpGraph();

    network.Tick(0.0);
    network.AddStation<OtherReader>();
    network.Tick(0.0);

    EXPECT_EQ(Seen::Count("tick"), 5);
    EXPECT_TRUE(Contains(network.DumpGraph(), "s0 -->|\"RailTest::Ping\"| s2"));
    EXPECT_FALSE(Contains(before, "s2"));
}
