#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

using namespace RailTest;

namespace
{
    // shared state the test stations write to, reset before every test
    struct Observed
    {
        inline static Recorder<std::string> Calls;
        inline static Recorder<int> Seen;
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

    template <char Name> class NamedStation : public Rail::Station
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
        Rail::Write<Ping> m_PingOut{this};

        void OnAttach() override
        {
            m_PingOut.Emit(Ping{.x = 1});
        }
    };

    class DeferringProducer : public Rail::Station
    {
    public:
        Rail::WriteDefer<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext tick) override
        {
            // tag each event with the tick it was produced on
            m_PingOut.Emit(Ping{.x = Observed::Tick});
        }
    };

    class Reader : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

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
        Rail::Modify<Ping> m_PingIn{this};
        Rail::Write<Ping> m_PingOut{this};
        Rail::WriteDefer<Ping> m_PingNext{this};

        void OnAttach() override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                ping.Handle();
            }
            m_PingOut.Emit(Ping{.x = 99});
            m_PingNext.Emit(Ping{.x = 100});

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

TEST_F(NetworkTest, EnableDefaultCallbacksPrintsLogsToTheConsole)
{
    // the fixture's ~Network still logs on teardown, so put the callback back to none first
    struct ClearCallbackOnExit
    {
        ~ClearCallbackOnExit()
        {
            Rail::Internal::SetLogCallback(nullptr);
        }
    } clearCallback;

    network.EnableDefaultCallbacks();
    EXPECT_EQ(Rail::Internal::s_LogMessageCallback.load(), &Rail::ColoredConsoleLogCallback);

    ::testing::internal::CaptureStdout();
    RAIL_INFO("hello {}", 1);
    std::string out = ::testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("INFO"), std::string::npos);
    EXPECT_NE(out.find("hello 1"), std::string::npos);
}

TEST_F(NetworkTest, LoggingWithoutCallbackIsNoop)
{
    Rail::Internal::SetLogCallback(nullptr);
    RAIL_LOG("nobody is listening {}", 1);
    SUCCEED();
}

TEST_F(NetworkTest, OnAttachRunsWhenStationIsAdded)
{
    network.AddStation<StationA>();
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A"}));
    network.AddStation<StationB>();

    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A", "attach B"}));
}

TEST_F(NetworkTest, IndependentStationsEachTickOncePerTick)
{
    // these share no event types, so they may run at the same time and in any order; the order of stations that do
    // conflict is covered by ScheduleOrder.ConflictingStationsRunInInsertionOrder
    network.AddStation<StationC>();
    network.AddStation<StationA>();
    network.AddStation<StationB>();
    Observed::Calls.clear();

    for (int tick = 0; tick < 2; ++tick)
    {
        Tick();

        ASSERT_EQ(Observed::Calls.size(), 3u);
        std::vector<std::string> calls(Observed::Calls.begin(), Observed::Calls.end());
        std::ranges::sort(calls);
        EXPECT_EQ(calls, (std::vector<std::string>{"tick A", "tick B", "tick C"})) << "tick " << tick;
        Observed::Calls.clear();
    }
}

TEST_F(NetworkTest, DuplicateStationTypesAreAllowed)
{
    network.AddStation<StationA>();
    network.AddStation<StationA>();

    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A", "attach A"}));
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);

    Observed::Calls.clear();
    Tick();
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"tick A", "tick A"}));
}

TEST_F(NetworkTest, EventsAreClearedAtEndOfTick)
{
    network.AddStation<Producer>();
    network.AddStation<Reader>();

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));
}

TEST_F(NetworkTest, DeferredEventsArriveOnNextTick)
{
    network.AddStation<DeferringProducer>();
    network.AddStation<Reader>();

    Tick();
    EXPECT_TRUE(Observed::Seen.empty());

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{0}));

    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{0, 1}));
}

TEST_F(NetworkTest, DeferredEventsAreVisibleToEarlierStationsNextTick)
{
    network.AddStation<Reader>();
    network.AddStation<DeferringProducer>();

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

    network.AddStation<Toggler>();
    network.AddStation<StationA>();
    Observed::Calls.clear();

    Tick();
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"tick A"}));
}

TEST_F(NetworkTest, FailedAttachIsNotAddedAndLogsError)
{
    network.AddStation<ThrowingAttach>();

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);

    Tick();
    EXPECT_TRUE(Observed::Calls.empty());
}

TEST_F(NetworkTest, FailedAttachDiscardsStagedEventsAndHandles)
{
    network.AddStation<Producer>();
    network.AddStation<ThrowingAttach>();
    network.AddStation<Reader>();

    // the handle on Ping{1} and the produced Ping{99} are rolled back
    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));

    // the deferred Ping{100} is rolled back too
    Tick();
    EXPECT_EQ(Observed::Seen, (std::vector<int>{1}));
}

TEST_F(NetworkTest, ThrowingConstructorIsNotAdded)
{
    network.AddStation<ThrowingConstructor>();
    network.AddStation<StationA>();

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"attach A"}));
}

namespace
{
    // produces an Exit event on the given tick
    template <std::uint64_t ExitTick> class ExitRequester : public Rail::Station
    {
    public:
        Rail::Write<Rail::NetworkEvents::Exit> m_ExitOut{this};

        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Tick == ExitTick)
            {
                m_ExitOut.Emit(Rail::NetworkEvents::Exit{});
            }
        }
    };

    // handles every Exit event it sees
    class ExitHandler : public Rail::Station
    {
    public:
        Rail::Modify<Rail::NetworkEvents::Exit> m_ExitIn{this};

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
    network.AddStation<ExitRequester<1>>();

    Tick();
    EXPECT_TRUE(network.IsRunning());

    Tick();
    EXPECT_FALSE(network.IsRunning());
}

TEST_F(NetworkTest, HandledExitEventDoesNotStopNetwork)
{
    // the network only acts on exit events no station has handled
    network.AddStation<ExitRequester<0>>();
    network.AddStation<ExitHandler>();

    Tick();
    EXPECT_TRUE(network.IsRunning());
}

TEST_F(NetworkTest, NetworkKeepsRunningWithoutExitEvent)
{
    network.AddStation<StationA>();

    for (int i = 0; i < 3; ++i)
    {
        Tick();
    }
    EXPECT_TRUE(network.IsRunning());
}

TEST(NetworkLifetime, OnlyOneNetworkCanExistAtATime)
{
    Rail::Network network;

    // a second network while the first still exists stops the program
    EXPECT_EXIT({ Rail::Network second; }, ::testing::ExitedWithCode(EXIT_FAILURE), "");
}

TEST(NetworkLifetime, ANewNetworkCanBeCreatedAfterTheLastIsDestroyed)
{
    {
        Rail::Network first;
    }
    Rail::Network second;
    EXPECT_TRUE(second.IsRunning());
}
