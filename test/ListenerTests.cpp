// Tests for network listeners.
//
// A listener gets every unhandled event of its type once all stations have run, on the thread that calls Tick. It is
// how stations reach the network: they emit an event, and the listener can add or remove stations or exit.

#include "Rail.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace RailTest;

namespace ListenTest
{
    // asks the network to remove a station
    struct RemoveRequest : public Rail::Event
    {
        Rail::Station* Station = nullptr;
    };

    // asks the network to add a station
    struct AddRequest : public Rail::Event
    {
    };

    struct Seen
    {
        inline static std::vector<std::string> Calls;

        static void Reset()
        {
            Calls.clear();
        }
    };

    // writes Ping{1}..Ping{Count} every tick
    template <int Count = 3>
    class Writer : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Calls.push_back("writer");
            for (int i = 1; i <= Count; ++i)
            {
                m_Out.Emit(Ping{.x = i});
            }
        }

    private:
        RAIL_WRITE(m_Out, Ping);
    };

    // writes Ping{9} for the next tick
    class DeferredWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = 9});
        }

    private:
        RAIL_WRITE_DEFER(m_Out, Ping);
    };

    class EvenHandler : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Calls.push_back("handler");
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

    // ticks twice, then asks to be removed
    class RemovesItself : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            Seen::Calls.push_back("remover tick " + std::to_string(tick.Number));
            if (tick.Number == 1)
            {
                m_Out.Emit(RemoveRequest{.Station = this});
            }
        }

        void OnDetach() override
        {
            Seen::Calls.push_back("remover detach");
        }

    private:
        RAIL_WRITE(m_Out, RemoveRequest);
    };

    class AsksToAdd : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Number == 0)
            {
                m_Out.Emit(AddRequest{});
            }
        }

    private:
        RAIL_WRITE(m_Out, AddRequest);
    };

    // writes Ping{50} from OnAttach
    class AttachWriter : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            m_Out.Emit(Ping{.x = 50});
        }

    private:
        RAIL_WRITE(m_Out, Ping);
    };

    class Reader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_In.Observe())
            {
                Seen::Calls.push_back("read " + std::to_string(ping.x));
            }
        }

    private:
        RAIL_READ(m_In, Ping);
    };

    class ListenerTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Reset();
        }

        LogCapture logs;
        Rail::Network network;
    };
}

using namespace ListenTest;

TEST_F(ListenerTest, GetsEveryEventAfterTheStationsRan)
{
    network.AddStation<Writer<>>();
    network.AddListener<Ping>(
        [](Rail::Network&, const Ping& ping) { Seen::Calls.push_back("listen " + std::to_string(ping.x)); }
    );

    network.Tick(0.0);
    network.Tick(0.0);

    EXPECT_EQ(
        Seen::Calls,
        (std::vector<std::string>{"writer", "listen 1", "listen 2", "listen 3", "writer", "listen 1", "listen 2", "listen 3"})
    );
}

TEST_F(ListenerTest, RunsOnTheThreadThatTicks)
{
    std::vector<std::thread::id> threads;
    network.AddStation<Writer<>>();
    network.AddListener<Ping>([&threads](Rail::Network&, const Ping&) { threads.push_back(std::this_thread::get_id()); });

    network.Tick(0.0);
    ASSERT_EQ(threads.size(), 3u);
    for (std::thread::id id : threads)
    {
        EXPECT_EQ(id, std::this_thread::get_id());
    }
}

TEST_F(ListenerTest, HandledEventsAreSkipped)
{
    network.AddStation<Writer<4>>();
    network.AddStation<EvenHandler>();
    network.AddListener<Ping>(
        [](Rail::Network&, const Ping& ping) { Seen::Calls.push_back("listen " + std::to_string(ping.x)); }
    );

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"writer", "handler", "listen 1", "listen 3"}));
}

TEST_F(ListenerTest, ListenersRunInTheOrderTheyWereAdded)
{
    network.AddStation<Writer<2>>();
    network.AddListener<Ping>([](Rail::Network&, const Ping& p) { Seen::Calls.push_back("a" + std::to_string(p.x)); });
    network.AddListener<Ping>([](Rail::Network&, const Ping& p) { Seen::Calls.push_back("b" + std::to_string(p.x)); });

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"writer", "a1", "b1", "a2", "b2"}));
}

TEST_F(ListenerTest, DeferredEventsReachListenersOnTheNextTick)
{
    network.AddStation<DeferredWriter>();
    network.AddListener<Ping>(
        [](Rail::Network&, const Ping& ping) { Seen::Calls.push_back("listen " + std::to_string(ping.x)); }
    );

    network.Tick(0.0);
    EXPECT_TRUE(Seen::Calls.empty());
    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"listen 9"}));
}

TEST_F(ListenerTest, AStationCanAskToBeRemoved)
{
    network.AddStation<RemovesItself>();
    network.AddListener<RemoveRequest>([](Rail::Network& net, const RemoveRequest& request)
                                       { net.RemoveStation(request.Station); });

    for (int i = 0; i < 4; ++i)
    {
        network.Tick(0.0);
    }

    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"remover tick 0", "remover tick 1", "remover detach"}));
}

TEST_F(ListenerTest, AListenerCanAddStationsAndTheirAttachEventsArriveNextTick)
{
    network.AddStation<AsksToAdd>();
    network.AddStation<Reader>();
    network.AddListener<AddRequest>([](Rail::Network& net, const AddRequest&) { net.AddStation<AttachWriter>(); });

    network.Tick(0.0);
    EXPECT_TRUE(Seen::Calls.empty());

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"read 50"}));
}

TEST_F(ListenerTest, AListenerCanExit)
{
    network.AddStation<Writer<1>>();
    network.AddListener<Ping>([](Rail::Network& net, const Ping&) { net.Exit(); });

    EXPECT_TRUE(network.IsRunning());
    network.Tick(0.0);
    EXPECT_FALSE(network.IsRunning());
}

TEST_F(ListenerTest, AListenedTypeCountsAsRead)
{
    network.AddStation<Writer<1>>();
    network.AddListener<Ping>([](Rail::Network&, const Ping&) {});
    network.Tick(0.0);

    for (const LogEntry& entry : logs.Entries())
    {
        EXPECT_EQ(entry.Message.find("no other station reads it"), std::string::npos) << entry.Message;
    }
}

TEST_F(ListenerTest, AThrowingListenerIsLoggedAndTheOthersStillRun)
{
    network.AddStation<Writer<2>>();
    network.AddListener<Ping>([](Rail::Network&, const Ping&) { throw std::runtime_error("listener failed"); });
    network.AddListener<Ping>([](Rail::Network&, const Ping& p) { Seen::Calls.push_back("b" + std::to_string(p.x)); });

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"writer", "b1", "b2"}));
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 2);
}

TEST_F(ListenerTest, AListenerAddedByAListenerStartsNextTick)
{
    network.AddStation<Writer<1>>();
    bool added = false;
    network.AddListener<Ping>(
        [&added](Rail::Network& net, const Ping&)
        {
            if (!added)
            {
                added = true;
                net.AddListener<Ping>([](Rail::Network&, const Ping&) { Seen::Calls.push_back("late"); });
            }
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"writer"}));

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"writer", "writer", "late"}));
}

TEST_F(ListenerTest, StationsStillSeeTheEventsThisTick)
{
    // listening takes the events only after every station has run
    network.AddStation<Writer<2>>();
    network.AddStation<Reader>();
    network.AddListener<Ping>(
        [](Rail::Network&, const Ping& ping) { Seen::Calls.push_back("listen " + std::to_string(ping.x)); }
    );

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"writer", "read 1", "read 2", "listen 1", "listen 2"}));
}

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(ListenerDeathTest, TickingFromAListenerExits)
{
    EXPECT_EXIT(
        {
            // route log messages to stderr so the death test can match them
            Rail::Detail::SetLogCallback(
                [](Rail::LogType, const char* msg)
                {
                    std::fprintf(stderr, "%s\n", msg);
                }
            );

            Rail::Network network;
            network.AddStation<Writer<1>>();
            network.AddListener<Ping>([](Rail::Network& net, const Ping&) { net.Tick(0.0); });
            network.Tick(0.0);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "Tick called from a listener"
    );
}

#endif
