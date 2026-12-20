#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

using namespace RailTest;

namespace
{
    struct Recorded
    {
        char Station;
        Rail::TickContext Context;
    };

    // shared state the test stations write to, reset before every test
    struct Observed
    {
        inline static Recorder<Recorded> Contexts;

        static void Reset()
        {
            Contexts.clear();
        }
    };

    class TickContextTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Observed::Reset();
        }

        LogCapture logs;
        Rail::Network network;
    };

    template <char Label> class RecordingStation : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            Observed::Contexts.push_back(Recorded{.Station = Label, .Context = tick});
        }
    };

    using StationA = RecordingStation<'A'>;
    using StationB = RecordingStation<'B'>;
    using StationC = RecordingStation<'C'>;

    // deactivates itself on attach so it never ticks
    class InactiveStation : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            Self.Deactivate();
        }

        void OnTick(Rail::TickContext tick) override
        {
            Observed::Contexts.push_back(Recorded{.Station = 'I', .Context = tick});
        }
    };
}

TEST_F(TickContextTest, FirstTickIsZero)
{
    network.AddStation<StationA>();

    network.Tick(0.0);

    ASSERT_EQ(Observed::Contexts.size(), 1u);
    EXPECT_EQ(Observed::Contexts[0].Context.Number, 0u);
}

TEST_F(TickContextTest, TickIncrementsOncePerNetworkTick)
{
    network.AddStation<StationA>();

    for (int i = 0; i < 5; ++i)
    {
        network.Tick(0.0);
    }

    ASSERT_EQ(Observed::Contexts.size(), 5u);
    for (std::uint64_t i = 0; i < 5; ++i)
    {
        EXPECT_EQ(Observed::Contexts[i].Context.Number, i);
    }
}

TEST_F(TickContextTest, AllStationsShareTheSameTickWithinANetworkTick)
{
    network.AddStation<StationA>();
    network.AddStation<StationB>();
    network.AddStation<StationC>();

    network.Tick(0.0);
    network.Tick(0.0);

    ASSERT_EQ(Observed::Contexts.size(), 6u);
    for (std::size_t i = 0; i < 3; ++i)
    {
        EXPECT_EQ(Observed::Contexts[i].Context.Number, 0u) << "station " << Observed::Contexts[i].Station;
    }
    for (std::size_t i = 3; i < 6; ++i)
    {
        EXPECT_EQ(Observed::Contexts[i].Context.Number, 1u) << "station " << Observed::Contexts[i].Station;
    }
}

TEST_F(TickContextTest, InactiveStationsDoNotAffectTickCount)
{
    network.AddStation<InactiveStation>();
    network.AddStation<StationA>();
    network.AddStation<InactiveStation>();

    network.Tick(0.0);
    network.Tick(0.0);

    ASSERT_EQ(Observed::Contexts.size(), 2u);
    EXPECT_EQ(Observed::Contexts[0].Station, 'A');
    EXPECT_EQ(Observed::Contexts[0].Context.Number, 0u);
    EXPECT_EQ(Observed::Contexts[1].Context.Number, 1u);
}

TEST_F(TickContextTest, TickKeepsCountingWhileStationIsInactive)
{
    class Pausing : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            Observed::Contexts.push_back(Recorded{.Station = 'P', .Context = tick});
            Self.Deactivate();
        }
    };

    network.AddStation<Pausing>();
    network.AddStation<StationA>();

    // tick 0: Pausing ticks and deactivates, ticks 1-2: only A ticks.
    // the two share nothing and may run in either order, so look at each station's ticks separately
    network.Tick(0.0);
    network.Tick(0.0);
    network.Tick(0.0);

    std::vector<std::uint64_t> pausing, a;
    for (const Recorded& recorded : Observed::Contexts)
    {
        (recorded.Station == 'P' ? pausing : a).push_back(recorded.Context.Number);
    }
    std::ranges::sort(a);

    EXPECT_EQ(pausing, (std::vector<std::uint64_t>{0}));
    EXPECT_EQ(a, (std::vector<std::uint64_t>{0, 1, 2}));
}

TEST_F(TickContextTest, DeltaTimeIsPassedThrough)
{
    network.AddStation<StationA>();

    network.Tick(0.016);

    ASSERT_EQ(Observed::Contexts.size(), 1u);
    EXPECT_DOUBLE_EQ(Observed::Contexts[0].Context.DeltaTime, 0.016);
}

TEST_F(TickContextTest, DeltaTimeReflectsEachTicksValue)
{
    network.AddStation<StationA>();

    const std::vector<double> deltas = {0.0, 0.5, 1.0 / 60.0, 2.25};
    for (double dt : deltas)
    {
        network.Tick(dt);
    }

    ASSERT_EQ(Observed::Contexts.size(), deltas.size());
    for (std::size_t i = 0; i < deltas.size(); ++i)
    {
        EXPECT_DOUBLE_EQ(Observed::Contexts[i].Context.DeltaTime, deltas[i]);
    }
}

TEST_F(TickContextTest, AllStationsReceiveTheSameDeltaTime)
{
    network.AddStation<StationA>();
    network.AddStation<StationB>();
    network.AddStation<StationC>();

    network.Tick(0.25);

    ASSERT_EQ(Observed::Contexts.size(), 3u);
    for (const auto& recorded : Observed::Contexts)
    {
        EXPECT_DOUBLE_EQ(recorded.Context.DeltaTime, 0.25) << "station " << recorded.Station;
    }
}
