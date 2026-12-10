#include "Rail.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>

using namespace RailTest;

namespace
{
    // shared state the test stations write to, reset before every test
    struct Observed
    {
        inline static std::vector<int> Seen;
        inline static std::vector<int> SeenLater;
        inline static int SameTickSeen = 0;

        static void Reset()
        {
            Seen.clear();
            SeenLater.clear();
            SameTickSeen = 0;
        }
    };

    class StationTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Observed::Reset();
            CountingEvent::Reset();
        }

        Rail::Network network;
    };

    class AttachProducer : public Rail::Station
    {
    public:
        Rail::Output<Ping> m_PingOut{this};

        void OnAttach() override
        {
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 1}));
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 2}));
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 3}));
        }
    };

    class TickProducer : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};
        Rail::Output<Ping> m_PingOut{this};

        void OnTick(Rail::TickContext tick) override
        {
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 10}));

            // events produced this turn are staged, so this station doesnt see them yet
            for (const auto& ping : m_PingIn.Dispatch())
            {
                (void)ping;
                ++Observed::SameTickSeen;
            }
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

    class LaterReader : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext tick) override
        {
            for (const auto& ping : m_PingIn.Dispatch())
            {
                Observed::SeenLater.push_back(ping->x);
            }
        }
    };

    class Doubler : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext tick) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                ping.Mutable().x *= 2;
            }
        }
    };

    class EvenHandler : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext tick) override
        {
            for (auto ping : m_PingIn.Dispatch())
            {
                if (ping->x % 2 == 0)
                {
                    ping.Handle();
                }
            }

            // handles are staged until this station finishes, so it still sees them
            for (const auto& ping : m_PingIn.Dispatch())
            {
                Observed::Seen.push_back(ping->x);
            }
        }
    };

    class CopyingProducer : public Rail::Station
    {
    public:
        Rail::Output<CountingEvent> m_CountingEventOut{this};

        void OnAttach() override
        {
            CountingEvent event(5);
            m_CountingEventOut.Produce(Rail::CreateTicket(event));
        }
    };

    class MovingProducer : public Rail::Station
    {
    public:
        Rail::Output<CountingEvent> m_CountingEventOut{this};

        void OnAttach() override
        {
            CountingEvent event(5);
            m_CountingEventOut.Produce(Rail::CreateTicket(std::move(event)));
            m_CountingEventOut.Produce(Rail::CreateTicket(CountingEvent(6)));
        }
    };

    class CountingReader : public Rail::Station
    {
    public:
        Rail::Input<CountingEvent> m_CountingEventIn{this};

        void OnTick(Rail::TickContext tick) override
        {
            for (const auto& event : m_CountingEventIn.Dispatch())
            {
                const CountingEvent& ref = event;
                Observed::Seen.push_back(ref.value);
            }
        }
    };
}

TEST(Ticket, CreateTicketWrapsEvent)
{
    Rail::Ticket<Ping> ticket = Rail::CreateTicket(Ping{.x = 42});
    EXPECT_EQ(ticket.Data.x, 42);
}

TEST_F(StationTest, StationsAreActiveByDefault)
{
    Reader station;
    EXPECT_TRUE(station.IsActive());
}

TEST_F(StationTest, ActivationControls)
{
    Reader station;

    station.Deactivate();
    EXPECT_FALSE(station.IsActive());

    station.Activate();
    EXPECT_TRUE(station.IsActive());

    station.Toggle();
    EXPECT_FALSE(station.IsActive());

    station.Toggle();
    EXPECT_TRUE(station.IsActive());
}

TEST_F(StationTest, EventsProducedOnAttachAreDispatchedOnFirstTick)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<AttachProducer>();
            railing.AddStation<Reader>();
        }
    );
    network.Tick(0.0);

    EXPECT_EQ(Observed::Seen, (std::vector<int>{1, 2, 3}));
}

TEST_F(StationTest, DispatchWithNoEventsIsEmpty)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Reader>();
        }
    );
    network.Tick(0.0);

    EXPECT_TRUE(Observed::Seen.empty());
}

TEST_F(StationTest, ProducedEventsAreVisibleToLaterStationsOnly)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Reader>();
            railing.AddStation<TickProducer>();
            railing.AddStation<LaterReader>();
        }
    );
    network.Tick(0.0);

    EXPECT_TRUE(Observed::Seen.empty());
    EXPECT_EQ(Observed::SameTickSeen, 0);
    EXPECT_EQ(Observed::SeenLater, (std::vector<int>{10}));
}

TEST_F(StationTest, MutableChangesAreVisibleToLaterStations)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<AttachProducer>();
            railing.AddStation<Doubler>();
            railing.AddStation<Reader>();
        }
    );
    network.Tick(0.0);

    EXPECT_EQ(Observed::Seen, (std::vector<int>{2, 4, 6}));
}

TEST_F(StationTest, HandledEventsAreHiddenFromLaterStations)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<AttachProducer>();
            railing.AddStation<EvenHandler>();
            railing.AddStation<LaterReader>();
        }
    );
    network.Tick(0.0);

    EXPECT_EQ(Observed::Seen, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(Observed::SeenLater, (std::vector<int>{1, 3}));
}

TEST_F(StationTest, CreateTicketFromLvalueCopiesOnce)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<CopyingProducer>();
            railing.AddStation<CountingReader>();
        }
    );
    network.Tick(0.0);

    EXPECT_EQ(Observed::Seen, (std::vector<int>{5}));
    EXPECT_EQ(CountingEvent::s_Copies, 1);
}

TEST_F(StationTest, MovedEventsAreNeverCopied)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<MovingProducer>();
            railing.AddStation<CountingReader>();
        }
    );
    network.Tick(0.0);

    EXPECT_EQ(Observed::Seen, (std::vector<int>{5, 6}));
    EXPECT_EQ(CountingEvent::s_Copies, 0);
}
