#include "Rail.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

using namespace RailTest;

namespace
{
    // shared state the test stations write to, reset before every test
    struct Observed
    {
        inline static std::vector<std::string> Calls;
        inline static std::vector<int> Seen;
        inline static int Tick = 0;

        static void Reset()
        {
            Calls.clear();
            Seen.clear();
            Tick = 0;
        }
    };

    class NetworkTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Observed::Reset();
        }

        void Tick()
        {
            network.Tick(0.0);
            ++Observed::Tick;
        }

        LogCapture logs;
        Rail::Network network;
    };

    template <char Name>
    class NamedStation : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            Observed::Calls.push_back(std::string("attach ") + Name);
        }

        void OnTick(Rail::TickContext tick) override
        {
            Observed::Calls.push_back(std::string("tick ") + Name);
        }
    };

    using StationA = NamedStation<'A'>;
    using StationB = NamedStation<'B'>;
    using StationC = NamedStation<'C'>;

    class Producer : public Rail::Station
    {
    public:
        Rail::Output<Ping> m_PingOut{this};

        void OnAttach() override
        {
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 1}));
        }
    };

    class DeferringProducer : public Rail::Station
    {
    public:
        Rail::Output<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext tick) override
        {
            // tag each event with the tick it was produced on
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = Observed::Tick}), Rail::EventOrder::Defer);
        }
    };

    class Reader : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext tick) override
        {
            for (const auto& ping : m_PingIn.Dispatch())
            {
                Observed::Seen.push_back(ping->x);
            }
        }
    };

    // handles every ping, produces a new one, then fails to attach
    class ThrowingAttach : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};
        Rail::Output<Ping> m_PingOut{this};

        void OnAttach() override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                ping.Handle();
            }
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 99}));
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 100}), Rail::EventOrder::Defer);

            throw std::runtime_error("attach failed");
        }

        void OnTick(Rail::TickContext tick) override
        {
            Observed::Calls.push_back("tick ThrowingAttach");
        }
    };

    class ThrowingConstructor : public Rail::Station
    {
    public:
        ThrowingConstructor()
        {
            throw std::runtime_error("constructor failed");
        }
    };
}

TEST_F(NetworkTest, SetLogCallbackReceivesMessages)
{
    std::vector<std::string> messages;
    static std::vector<std::string>* s_Messages = nullptr;
    s_Messages = &messages;

    // the callback captures this test's locals, so it must be removed before they are destroyed
    // (the fixture's ~Network still logs on teardown); runs even if an ASSERT returns early
    struct ClearCallbackOnExit
    {
        ~ClearCallbackOnExit()
        {
            Rail::Internal::SetLogCallback(nullptr);
        }
    } clearCallback;

    Rail::SetLogCallback(
        [](Rail::LogType, const char* msg)
        {
            s_Messages->push_back(msg);
        }
    );

    ASSERT_FALSE(messages.empty());
    EXPECT_EQ(messages.back(), "Enabled log callback");
}

TEST_F(NetworkTest, LoggingWithoutCallbackIsNoop)
{
    Rail::Internal::SetLogCallback(nullptr);
    RAIL_LOG("nobody is listening {}", 1);
    SUCCEED();
}

TEST_F(NetworkTest, OnAttachRunsWhenStationIsAdded)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<StationA>();
            EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A"}));
            railing.AddStation<StationB>();
        }
    );

    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A", "attach B"}));
}

TEST_F(NetworkTest, StationsTickInInsertionOrder)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<StationC>();
            railing.AddStation<StationA>();
            railing.AddStation<StationB>();
        }
    );
    Observed::Calls.clear();

    Tick();
    Tick();

    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"tick C", "tick A", "tick B", "tick C", "tick A", "tick B"}));
}

TEST_F(NetworkTest, DuplicateStationIsIgnoredWithWarning)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<StationA>();
            railing.AddStation<StationA>();
        }
    );

    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A"}));
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 1);

    Observed::Calls.clear();
    Tick();
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"tick A"}));
}

TEST_F(NetworkTest, EventsAreClearedAtEndOfTick)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<Reader>();
        }
    );

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));
}

TEST_F(NetworkTest, DeferredEventsArriveOnNextTick)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<DeferringProducer>();
            railing.AddStation<Reader>();
        }
    );

    Tick();
    EXPECT_TRUE(Observed::Seen.empty());

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{0}));

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{0, 1}));
}

TEST_F(NetworkTest, DeferredEventsAreVisibleToEarlierStationsNextTick)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Reader>();
            railing.AddStation<DeferringProducer>();
        }
    );

    Tick();
    EXPECT_TRUE(Observed::Seen.empty());

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{0}));
}

TEST_F(NetworkTest, InactiveStationsDoNotTick)
{
    class Toggler : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            Deactivate();
        }

        void OnTick(Rail::TickContext tick) override
        {
            Observed::Calls.push_back("tick Toggler");
        }
    };

    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Toggler>();
            railing.AddStation<StationA>();
        }
    );
    Observed::Calls.clear();

    Tick();
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"tick A"}));
}

TEST_F(NetworkTest, FailedAttachIsNotAddedAndLogsError)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ThrowingAttach>();
        }
    );

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);

    Tick();
    EXPECT_TRUE(Observed::Calls.empty());
}

TEST_F(NetworkTest, FailedAttachDiscardsStagedEventsAndHandles)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<ThrowingAttach>();
            railing.AddStation<Reader>();
        }
    );

    // the handle on Ping{1} and the produced Ping{99} are rolled back
    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));

    // the deferred Ping{100} is rolled back too
    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));
}

TEST_F(NetworkTest, ThrowingConstructorIsNotAdded)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ThrowingConstructor>();
            railing.AddStation<StationA>();
        }
    );

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A"}));
}

namespace
{
    // produces an Exit event on the given tick
    template <std::uint64_t ExitTick>
    class ExitRequester : public Rail::Station
    {
    public:
        Rail::Output<Rail::NetworkEvents::Exit> m_ExitOut{this};

        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Tick == ExitTick)
            {
                m_ExitOut.Produce(Rail::CreateTicket(Rail::NetworkEvents::Exit{}));
            }
        }
    };

    // handles every Exit event it sees
    class ExitHandler : public Rail::Station
    {
    public:
        Rail::Input<Rail::NetworkEvents::Exit> m_ExitIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto exit : m_ExitIn.Dispatch())
            {
                exit.Handle();
            }
        }
    };
}

TEST_F(NetworkTest, ExitEventStopsNetwork)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ExitRequester<1>>();
        }
    );

    Tick();
    EXPECT_TRUE(network.IsRunning());

    Tick();
    EXPECT_FALSE(network.IsRunning());
}

TEST_F(NetworkTest, HandledExitEventStillStopsNetwork)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ExitRequester<0>>();
            railing.AddStation<ExitHandler>();
        }
    );

    Tick();
    EXPECT_FALSE(network.IsRunning());
}

TEST_F(NetworkTest, NetworkKeepsRunningWithoutExitEvent)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<StationA>();
        }
    );

    for (int i = 0; i < 3; ++i)
    {
        Tick();
    }
    EXPECT_TRUE(network.IsRunning());
}
