#include "Rail.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <ranges>
#include <type_traits>
#include <vector>

using namespace RailTest;

namespace
{
    // shared state the test stations write to, reset before every test
    struct Observed
    {
        inline static Recorder<int> First;
        inline static Recorder<int> Second;
        inline static Recorder<int> Dispatched;
        inline static Recorder<const Ping*> Addresses;

        static void Reset()
        {
            First.clear();
            Second.clear();
            Dispatched.clear();
            Addresses.clear();
        }
    };

    class ObserveTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Observed::Reset();
        }

        LogCapture logs;
        Rail::Network network;
    };

    // produces Ping{1..3} every tick
    class Producer : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext) override
        {
            for (int i = 1; i <= 3; ++i)
            {
                m_PingOut.Emit(Ping{.x = i});
            }
        }
    };

    // produces Ping{10} for the next tick
    class DeferringProducer : public Rail::Station
    {
    public:
        Rail::WriteDefer<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext) override
        {
            m_PingOut.Emit(Ping{.x = 10});
        }
    };

    // observes pings into the given list
    template <Recorder<int>& Out> class Observer : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_PingIn.Observe())
            {
                Out.push_back(ping.x);
            }
        }
    };

    using FirstObserver = Observer<Observed::First>;
    using SecondObserver = Observer<Observed::Second>;

    // dispatches pings without handling them
    class Dispatcher : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (const auto& ping : m_PingIn.Dispatch())
            {
                Observed::Dispatched.push_back(ping->x);
            }
        }
    };

    // handles every even ping
    class EvenHandler : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                if (ping->x % 2 == 0)
                {
                    ping.Handle();
                }
            }
        }
    };

    // multiplies every ping by 10
    class Multiplier : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                ping.Mutable().x *= 10;
            }
        }
    };

    // produces a ping and observes in the same tick
    class ProduceThenObserve : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};
        Rail::Write<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext) override
        {
            m_PingOut.Emit(Ping{.x = 5});
            for (const Ping& ping : m_PingIn.Observe())
            {
                Observed::First.push_back(ping.x);
            }
        }
    };

    // handles pings, then observes in the same tick
    class HandleThenObserve : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};
        Rail::Read<Ping> m_PingView{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                ping.Handle();
            }
            for (const Ping& ping : m_PingView.Observe())
            {
                Observed::First.push_back(ping.x);
            }
        }
    };

    // records the addresses Observe yields, and checks Dispatch points at the same events
    class AddressRecorder : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};
        Rail::Read<Ping> m_PingView{this};

        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_PingView.Observe())
            {
                Observed::Addresses.push_back(&ping);
            }

            std::size_t i = 0;
            for (const auto& ping : m_PingIn.Dispatch())
            {
                EXPECT_EQ(&*ping, Observed::Addresses[i++]);
            }
        }
    };

    // produces a single Ping{7} every tick
    class SingleProducer : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext) override
        {
            m_PingOut.Emit(Ping{.x = 7});
        }
    };

    // handles every odd ping
    class OddHandler : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                if (ping->x % 2 != 0)
                {
                    ping.Handle();
                }
            }
        }
    };

    // records the latest ping, or -1 when there is none
    class LatestRecorder : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            const Ping* latest = m_PingIn.Latest();
            Observed::First.push_back(latest ? latest->x : -1);
        }
    };

    // records the single ping
    class SingleRecorder : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            Observed::First.push_back(m_PingIn.Single().x);
        }
    };

    // records every ping by index
    class IndexRecorder : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (std::size_t i = 0; i < m_PingIn.Count(); i++)
            {
                Observed::First.push_back(m_PingIn[i].x);
            }
        }
    };

    // compile-time checks on what Observe hands out; Observe is protected, so check from a station
    class TypeProbe : public Rail::Station
    {
    public:
        Rail::Read<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            using ObserveRange = decltype(m_PingIn.Observe());
            static_assert(std::ranges::view<ObserveRange>);
            static_assert(std::is_same_v<std::ranges::range_reference_t<ObserveRange>, const Ping&>);

            // Observe can be called from a const member function
            ObserveFromConst();
        }

    private:
        void ObserveFromConst() const
        {
            for (const Ping& ping : m_PingIn.Observe())
            {
                Observed::First.push_back(ping.x);
            }
        }
    };
}

TEST_F(ObserveTest, SeesEventsFromEarlierStationsInSameTick)
{
    network.AddStation<Producer>();
    network.AddStation<FirstObserver>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, DoesNotSeeEventsFromLaterStations)
{
    network.AddStation<FirstObserver>();
    network.AddStation<Producer>();

    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());

    // events are cleared at the end of each tick, so they are never seen
    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());
}

TEST_F(ObserveTest, IsEmptyWhenNoEventsExist)
{
    network.AddStation<FirstObserver>();

    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());
}

TEST_F(ObserveTest, DoesNotSeeOwnUncommittedEvents)
{
    network.AddStation<ProduceThenObserve>();
    network.AddStation<SecondObserver>();

    network.Tick(0.0);

    // the producer cannot see its own event, but the next station can
    EXPECT_TRUE(Observed::First.empty());
    EXPECT_EQ(Observed::Second, (std::vector<int>{5}));
}

TEST_F(ObserveTest, SkipsHandledEvents)
{
    network.AddStation<Producer>();
    network.AddStation<EvenHandler>();
    network.AddStation<FirstObserver>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 3}));
}

TEST_F(ObserveTest, StillSeesEventsHandledEarlierInSameStation)
{
    network.AddStation<Producer>();
    network.AddStation<HandleThenObserve>();
    network.AddStation<SecondObserver>();

    network.Tick(0.0);

    // a handle only takes effect when the station's tick is committed
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
    EXPECT_TRUE(Observed::Second.empty());
}

TEST_F(ObserveTest, DoesNotHandleEvents)
{
    network.AddStation<Producer>();
    network.AddStation<FirstObserver>();
    network.AddStation<Dispatcher>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(Observed::Dispatched, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, MultipleObserversSeeTheSameEvents)
{
    network.AddStation<Producer>();
    network.AddStation<FirstObserver>();
    network.AddStation<SecondObserver>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(Observed::Second, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, SeesMutationsFromEarlierStations)
{
    network.AddStation<Producer>();
    network.AddStation<Multiplier>();
    network.AddStation<FirstObserver>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{10, 20, 30}));
}

TEST_F(ObserveTest, PointsAtStoredEvents)
{
    network.AddStation<Producer>();
    network.AddStation<AddressRecorder>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::Addresses.size(), 3u);
}

TEST_F(ObserveTest, SeesDeferredEventsOnNextTick)
{
    network.AddStation<DeferringProducer>();
    network.AddStation<FirstObserver>();

    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{10}));
}

TEST_F(ObserveTest, YieldsConstReferencesAndWorksFromConstMembers)
{
    network.AddStation<Producer>();
    network.AddStation<TypeProbe>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, TickingDoesNotCreateBatches)
{
    // ports create their batches when the station is added, so observing must not create one. the first tick builds
    // the stages and the network's own batches, so measure a later tick
    network.AddStation<FirstObserver>();
    network.Tick(0.0);

    int before = logs.Count(Rail::LogType::Info);
    network.Tick(0.0);

    EXPECT_TRUE(Observed::First.empty());
    EXPECT_EQ(logs.Count(Rail::LogType::Info), before);
}

// ---- Latest and Single ----

TEST_F(ObserveTest, LatestIsTheMostRecentEvent)
{
    network.AddStation<Producer>();
    network.AddStation<LatestRecorder>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{3}));
}

TEST_F(ObserveTest, LatestSkipsHandledEvents)
{
    network.AddStation<Producer>();
    network.AddStation<OddHandler>();
    network.AddStation<LatestRecorder>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{2}));
}

TEST_F(ObserveTest, LatestIsNullWhenNoEventsExist)
{
    network.AddStation<LatestRecorder>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{-1}));
}

TEST_F(ObserveTest, LatestSeesDeferredEventsOnNextTick)
{
    network.AddStation<DeferringProducer>();
    network.AddStation<LatestRecorder>();

    network.Tick(0.0);
    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{-1, 10}));
}

TEST_F(ObserveTest, SingleIsTheOnlyEvent)
{
    network.AddStation<SingleProducer>();
    network.AddStation<SingleRecorder>();

    network.Tick(0.0);
    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{7, 7}));
}

TEST_F(ObserveTest, IndexMatchesObserve)
{
    network.AddStation<Producer>();
    network.AddStation<EvenHandler>();
    network.AddStation<IndexRecorder>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 3}));
}

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

namespace
{
    // ticks a network where the reader expects one ping; used inside death tests
    template <typename... Producers> void TickSingleRecorder()
    {
        // route log messages to stderr so the death test can match them
        Rail::Internal::SetLogCallback(
            [](Rail::LogType, const char* msg)
            {
                std::fprintf(stderr, "%s\n", msg);
            }
        );

        Rail::Network network;
        (network.AddStation<Producers>(), ...);
        network.AddStation<SingleRecorder>();
        network.Tick(0.0);
    }
}

TEST(ObserveDeathTest, SingleWithSeveralEventsExits)
{
    EXPECT_EXIT(TickSingleRecorder<Producer>(), ::testing::ExitedWithCode(EXIT_FAILURE), "Only one of");
}

TEST(ObserveDeathTest, SingleWithNoEventsExits)
{
    EXPECT_EXIT(TickSingleRecorder<>(), ::testing::ExitedWithCode(EXIT_FAILURE), "but there are 0");
}

#endif
