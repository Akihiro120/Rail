#include "Rail.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>
#include <type_traits>
#include <utility>
#include <vector>

using namespace RailTest;

namespace MoveTest
{
    struct Seen
    {
        inline static std::vector<const Rail::Station*> Addresses;
        inline static std::vector<int> Pings;

        static void Reset()
        {
            Addresses.clear();
            Pings.clear();
        }
    };

    class Sink : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};
    };

    // records its address on attach and on every tick
    class AddressRecorder : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            Seen::Addresses.push_back(this);
        }

        void OnTick(Rail::TickContext) override
        {
            Seen::Addresses.push_back(this);
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = 1}));
        }

        Rail::Output<Ping> m_PingOut{this};
    };

    // filler stations, so the railing's station list has to grow
    template <int N>
    class Filler : public Rail::Station
    {
    };

    class PingReader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (const Ping* ping : m_PingIn.Observe())
            {
                Seen::Pings.push_back(ping->x);
            }
        }

        Rail::Input<Ping> m_PingIn{this};
    };
}

namespace
{
    template <typename T>
    concept CanAddByMoving = requires(Rail::NetworkRailing& railing, T&& station) {
        railing.AddStation<T>(std::move(station));
    };

    template <int... Ns>
    void AddFillers(Rail::NetworkRailing& railing, std::integer_sequence<int, Ns...>)
    {
        (railing.AddStation<MoveTest::Filler<Ns>>(), ...);
    }
}

// ---- stations and ports are pinned in place ----

TEST(StationOwnership, StationsCannotBeCopiedOrMoved)
{
    static_assert(!std::is_copy_constructible_v<Rail::Station>);
    static_assert(!std::is_copy_assignable_v<Rail::Station>);
    static_assert(!std::is_move_constructible_v<Rail::Station>);
    static_assert(!std::is_move_assignable_v<Rail::Station>);
}

TEST(StationOwnership, DerivedStationsCannotBeCopiedOrMoved)
{
    static_assert(!std::is_copy_constructible_v<MoveTest::Sink>);
    static_assert(!std::is_copy_assignable_v<MoveTest::Sink>);
    static_assert(!std::is_move_constructible_v<MoveTest::Sink>);
    static_assert(!std::is_move_assignable_v<MoveTest::Sink>);
}

TEST(StationOwnership, PortsCannotBeCopiedOrMoved)
{
    static_assert(!std::is_copy_constructible_v<Rail::Input<Ping>>);
    static_assert(!std::is_copy_assignable_v<Rail::Input<Ping>>);
    static_assert(!std::is_move_constructible_v<Rail::Input<Ping>>);
    static_assert(!std::is_move_assignable_v<Rail::Input<Ping>>);

    static_assert(!std::is_copy_constructible_v<Rail::Output<Ping>>);
    static_assert(!std::is_copy_assignable_v<Rail::Output<Ping>>);
    static_assert(!std::is_move_constructible_v<Rail::Output<Ping>>);
    static_assert(!std::is_move_assignable_v<Rail::Output<Ping>>);
}

TEST(StationOwnership, ExistingStationCannotBeMovedIntoARailing)
{
    // AddStation always constructs the station itself, in place
    static_assert(!CanAddByMoving<MoveTest::Sink>);
}

// ---- the address stays the same once added ----

TEST(StationOwnership, StationKeepsItsAddressWhileTheRailingGrows)
{
    MoveTest::Seen::Reset();
    LogCapture logs;
    Rail::Network network;

    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<MoveTest::AddressRecorder>();

            // enough stations to force the railing's station list to reallocate
            AddFillers(railing, std::make_integer_sequence<int, 64>{});

            railing.AddStation<MoveTest::PingReader>();
        }
    );

    network.Tick(0.0);
    network.Tick(0.0);

    // attach + two ticks, all at the same address
    ASSERT_EQ(MoveTest::Seen::Addresses.size(), 3u);
    EXPECT_EQ(MoveTest::Seen::Addresses[1], MoveTest::Seen::Addresses[0]);
    EXPECT_EQ(MoveTest::Seen::Addresses[2], MoveTest::Seen::Addresses[0]);

    // and its output port still works after the list has grown
    EXPECT_EQ(MoveTest::Seen::Pings, (std::vector<int>{1, 1}));
}
