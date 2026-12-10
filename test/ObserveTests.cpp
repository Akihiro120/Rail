#include "Rail.h"
#include "TestHelpers.h"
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
        inline static std::vector<int> First;
        inline static std::vector<int> Second;
        inline static std::vector<int> Dispatched;
        inline static std::vector<const Ping*> Addresses;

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
        Rail::Output<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext) override
        {
            for (int i = 1; i <= 3; ++i)
            {
                m_PingOut.Produce(Rail::CreateTicket(Ping{.x = i}));
            }
        }
    };

    // produces Ping{10} for the next tick
    class DeferringProducer : public Rail::Station
    {
    public:
        Rail::Output<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext) override
        {
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 10}), Rail::EventOrder::Defer);
        }
    };

    // observes pings into the given list
    template <std::vector<int>& Out>
    class Observer : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (const Ping* ping : m_PingIn.Observe())
            {
                Out.push_back(ping->x);
            }
        }
    };

    using FirstObserver = Observer<Observed::First>;
    using SecondObserver = Observer<Observed::Second>;

    // dispatches pings without handling them
    class Dispatcher : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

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
        Rail::Input<Ping> m_PingIn{this};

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
        Rail::Input<Ping> m_PingIn{this};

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
        Rail::Input<Ping> m_PingIn{this};
        Rail::Output<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext) override
        {
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 5}));
            for (const Ping* ping : m_PingIn.Observe())
            {
                Observed::First.push_back(ping->x);
            }
        }
    };

    // handles pings, then observes in the same tick
    class HandleThenObserve : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                ping.Handle();
            }
            for (const Ping* ping : m_PingIn.Observe())
            {
                Observed::First.push_back(ping->x);
            }
        }
    };

    // records the addresses Observe yields, and checks Dispatch points at the same events
    class AddressRecorder : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (const Ping* ping : m_PingIn.Observe())
            {
                Observed::Addresses.push_back(ping);
            }

            std::size_t i = 0;
            for (const auto& ping : m_PingIn.Dispatch())
            {
                EXPECT_EQ(&*ping, Observed::Addresses[i++]);
            }
        }
    };

    // compile-time checks on what Observe hands out; Observe is protected, so check from a station
    class TypeProbe : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            using ObserveRange = decltype(m_PingIn.Observe());
            static_assert(std::ranges::view<ObserveRange>);
            static_assert(std::is_same_v<std::ranges::range_value_t<ObserveRange>, const Ping*>);

            // Observe can be called from a const member function
            ObserveFromConst();
        }

    private:
        void ObserveFromConst() const
        {
            for (const Ping* ping : m_PingIn.Observe())
            {
                Observed::First.push_back(ping->x);
            }
        }
    };
}

TEST_F(ObserveTest, SeesEventsFromEarlierStationsInSameTick)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<FirstObserver>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, DoesNotSeeEventsFromLaterStations)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<FirstObserver>();
            railing.AddStation<Producer>();
        }
    );

    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());

    // events are cleared at the end of each tick, so they are never seen
    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());
}

TEST_F(ObserveTest, IsEmptyWhenNoEventsExist)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<FirstObserver>();
        }
    );

    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());
}

TEST_F(ObserveTest, DoesNotSeeOwnUncommittedEvents)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ProduceThenObserve>();
            railing.AddStation<SecondObserver>();
        }
    );

    network.Tick(0.0);

    // the producer cannot see its own event, but the next station can
    EXPECT_TRUE(Observed::First.empty());
    EXPECT_EQ(Observed::Second, (std::vector<int>{5}));
}

TEST_F(ObserveTest, SkipsHandledEvents)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<EvenHandler>();
            railing.AddStation<FirstObserver>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 3}));
}

TEST_F(ObserveTest, StillSeesEventsHandledEarlierInSameStation)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<HandleThenObserve>();
            railing.AddStation<SecondObserver>();
        }
    );

    network.Tick(0.0);

    // a handle only takes effect when the station's tick is committed
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
    EXPECT_TRUE(Observed::Second.empty());
}

TEST_F(ObserveTest, DoesNotHandleEvents)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<FirstObserver>();
            railing.AddStation<Dispatcher>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(Observed::Dispatched, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, MultipleObserversSeeTheSameEvents)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<FirstObserver>();
            railing.AddStation<SecondObserver>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(Observed::Second, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, SeesMutationsFromEarlierStations)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<Multiplier>();
            railing.AddStation<FirstObserver>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{10, 20, 30}));
}

TEST_F(ObserveTest, PointsAtStoredEvents)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<AddressRecorder>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::Addresses.size(), 3u);
}

TEST_F(ObserveTest, SeesDeferredEventsOnNextTick)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<DeferringProducer>();
            railing.AddStation<FirstObserver>();
        }
    );

    network.Tick(0.0);
    EXPECT_TRUE(Observed::First.empty());

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{10}));
}

TEST_F(ObserveTest, YieldsConstPointersAndWorksFromConstMembers)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<TypeProbe>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::First, (std::vector<int>{1, 2, 3}));
}

TEST_F(ObserveTest, ObservingUnknownTypeDoesNotCreateBatch)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<FirstObserver>();
        }
    );

    int before = logs.Count(Rail::LogType::Info);
    network.Tick(0.0);

    EXPECT_TRUE(Observed::First.empty());
    EXPECT_EQ(logs.Count(Rail::LogType::Info), before);
}
