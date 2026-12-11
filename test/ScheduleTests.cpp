// Tests for the stage schedule, run on a single thread.
//
// - ScheduleLayout: BuildStages puts stations into the expected stages.
// - ScheduleRebuild: the stages are rebuilt when stations are added, and only then.
// - StageOrder: SetStageOrder really changes the order stations run in within a stage.
// - ScheduleProperty: for many random railings, VerifyStages holds and every StageOrder gives identical results.
//   Running a stage's stations backwards or shuffled is what threads will do, so if these pass, the stages are
//   safe to run in parallel.

#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace RailTest;

namespace
{
    using Stages = std::vector<std::vector<std::size_t>>;

    // ---- fixed layouts ----

    template <int N>
    struct Ev : public Rail::Event
    {
        int x = 0;
    };

    using Key = Ev<0>;
    using Move = Ev<1>;
    using Jump = Ev<2>;
    using Anim = Ev<3>;

    class Input : public Rail::Station
    {
        RAIL_WRITE(m_Key, Key);
    };

    class Physics : public Rail::Station
    {
        RAIL_WRITE(m_Move, Move);
    };

    class KeyLogger : public Rail::Station
    {
        RAIL_READ(m_Key, Key);
    };

    class KeyHandler : public Rail::Station
    {
        RAIL_MODIFY(m_Key, Key);
        RAIL_WRITE(m_Jump, Jump);
    };

    class MoveLogger : public Rail::Station
    {
        RAIL_READ(m_Move, Move);
    };

    class Animator : public Rail::Station
    {
        RAIL_READ(m_Move, Move);
        RAIL_READ(m_Jump, Jump);
        RAIL_WRITE(m_Anim, Anim);
    };

    class Renderer : public Rail::Station
    {
        RAIL_READ(m_Anim, Anim);
        RAIL_READ(m_Move, Move);
    };

    class Audio : public Rail::Station
    {
        RAIL_READ(m_Jump, Jump);
    };

    class Spawner : public Rail::Station
    {
        RAIL_WRITE(m_Move, Move);
    };

    template <int Id>
    class Independent : public Rail::Station
    {
    };

    template <int N>
    class WriterOf : public Rail::Station
    {
        RAIL_WRITE(m_Out, Ev<N>);
    };

    template <int N>
    class DeferredWriterOf : public Rail::Station
    {
        RAIL_WRITE_DEFER(m_Out, Ev<N>);
    };

    template <int N, int Id = 0>
    class ReaderOf : public Rail::Station
    {
        RAIL_READ(m_In, Ev<N>);
    };

    template <int N>
    class ModifierOf : public Rail::Station
    {
        RAIL_MODIFY(m_In, Ev<N>);
    };

    // reads and writes the same type, so it counts as a writer of it
    template <int N>
    class ReadWriteOf : public Rail::Station
    {
        RAIL_READ(m_In, Ev<N>);
        RAIL_WRITE(m_Out, Ev<N>);
    };

    // relays Ev<In> into Ev<Out>
    template <int In, int Out>
    class Relay : public Rail::Station
    {
        RAIL_READ(m_In, Ev<In>);
        RAIL_WRITE(m_Out, Ev<Out>);
    };

    // records the order it ran in
    template <int Id>
    class CallRecorder : public Rail::Station
    {
    public:
        explicit CallRecorder(std::vector<int>* calls) : m_Calls(calls)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            m_Calls->push_back(Id);
        }

    private:
        std::vector<int>* m_Calls;
    };

    class ScheduleTest : public ::testing::Test
    {
    protected:
        LogCapture logs;
        Rail::Network network;
    };

    using ScheduleLayout = ScheduleTest;
    using ScheduleRebuild = ScheduleTest;
    using StageOrderTest = ScheduleTest;

    // ---- random railings ----

    constexpr int RandomEventTypes = 4;

    enum class RandomAccess
    {
        Read,
        Modify,
        Write,
        WriteDefer
    };

    struct PortSpec
    {
        int Type = 0;
        RandomAccess Access = RandomAccess::Read;
    };

    // a station whose ports are chosen at runtime. each port does something observable with its events, and
    // everything the station sees goes into its own log, so two runs can be compared exactly
    class RandomStation : public Rail::Station
    {
    public:
        RandomStation(int id, const std::vector<PortSpec>& ports, std::vector<int>* log) : m_Id(id), m_Log(log)
        {
            for (const PortSpec& port : ports)
            {
                AddPort(port);
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            for (auto& action : m_Actions)
            {
                action(static_cast<int>(tick.Tick));
            }
        }

    private:
        void AddPort(const PortSpec& port)
        {
            switch (port.Type)
            {
            case 0:
                AddTypedPort<0>(port.Access);
                break;
            case 1:
                AddTypedPort<1>(port.Access);
                break;
            case 2:
                AddTypedPort<2>(port.Access);
                break;
            default:
                AddTypedPort<3>(port.Access);
                break;
            }
        }

        template <int N>
        void AddTypedPort(RandomAccess access)
        {
            switch (access)
            {
            case RandomAccess::Read:
            {
                auto* port = Own(std::make_unique<Rail::Read<Ev<N>>>(this));
                m_Actions.push_back(
                    [this, port](int)
                    {
                        for (const Ev<N>& event : port->Observe())
                        {
                            m_Log->push_back(N * 10'000 + event.x);
                        }
                    }
                );
                break;
            }
            case RandomAccess::Modify:
            {
                auto* port = Own(std::make_unique<Rail::Modify<Ev<N>>>(this));
                m_Actions.push_back(
                    [this, port](int)
                    {
                        for (auto event : port->Dispatch())
                        {
                            m_Log->push_back(N * 10'000 + event->x);
                            event.Mutable().x = (event->x * 3 + m_Id) % 1'000;
                            if ((event->x + m_Id) % 3 == 0)
                            {
                                event.Handle();
                            }
                        }
                    }
                );
                break;
            }
            case RandomAccess::Write:
            {
                auto* port = Own(std::make_unique<Rail::Write<Ev<N>>>(this));
                m_Actions.push_back(
                    [this, port](int tick)
                    {
                        port->Emit(Ev<N>{.x = (m_Id * 100 + tick * 10) % 1'000});
                        port->Emit(Ev<N>{.x = (m_Id * 100 + tick * 10 + 1) % 1'000});
                    }
                );
                break;
            }
            case RandomAccess::WriteDefer:
            {
                auto* port = Own(std::make_unique<Rail::WriteDefer<Ev<N>>>(this));
                m_Actions.push_back(
                    [this, port](int tick)
                    {
                        port->Emit(Ev<N>{.x = (m_Id * 100 + tick * 10 + 5) % 1'000});
                    }
                );
                break;
            }
            }
        }

        template <typename P>
        P* Own(std::unique_ptr<P> port)
        {
            P* raw = port.get();
            m_Ports.push_back(std::move(port));
            return raw;
        }

        int m_Id;
        std::vector<int>* m_Log;
        std::vector<std::unique_ptr<Rail::PortBase>> m_Ports;
        std::vector<std::function<void(int)>> m_Actions;
    };

    using RandomRailing = std::vector<std::vector<PortSpec>>;

    RandomRailing MakeRandomRailing(std::uint32_t seed)
    {
        std::mt19937 rng(seed);
        auto pick = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };

        RandomRailing railing(pick(2, 12));
        for (auto& ports : railing)
        {
            ports.resize(pick(0, 3));
            for (PortSpec& port : ports)
            {
                port.Type = pick(0, RandomEventTypes - 1);
                port.Access = static_cast<RandomAccess>(pick(0, 3));
            }
        }
        return railing;
    }

    struct RunResult
    {
        std::vector<std::vector<int>> Logs;
        bool StagesValid = false;
        std::size_t StageCount = 0;
    };

    RunResult RunRailing(const RandomRailing& railing, Rail::StageOrder order, std::uint64_t seed, int ticks)
    {
        RunResult result;
        result.Logs.resize(railing.size());

        Rail::Network network;
        network.SetStageOrder(order, seed);
        for (std::size_t i = 0; i < railing.size(); ++i)
        {
            network.AddStation<RandomStation>(static_cast<int>(i), railing[i], &result.Logs[i]);
        }

        result.StagesValid = network.VerifyStages();
        result.StageCount = network.GetStages().size();

        for (int t = 0; t < ticks; ++t)
        {
            network.Tick(0.0);
        }
        return result;
    }

    std::string Describe(const RandomRailing& railing)
    {
        static constexpr const char* Names[] = {"Read", "Modify", "Write", "WriteDefer"};
        std::string text;
        for (std::size_t i = 0; i < railing.size(); ++i)
        {
            text += std::format("  #{}:", i);
            for (const PortSpec& port : railing[i])
            {
                text += std::format(" {}<Ev{}>", Names[static_cast<int>(port.Access)], port.Type);
            }
            text += "\n";
        }
        return text;
    }
}

// ---- layout ----

TEST_F(ScheduleLayout, EmptyNetworkHasNoStages)
{
    EXPECT_TRUE(network.GetStages().empty());
    EXPECT_TRUE(network.VerifyStages());
    network.Tick(0.0);
}

TEST_F(ScheduleLayout, IndependentStationsShareTheFirstStage)
{
    network.AddStation<Independent<0>>();
    network.AddStation<Independent<1>>();
    network.AddStation<WriterOf<0>>();
    network.AddStation<WriterOf<1>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0, 1, 2, 3}}));
}

TEST_F(ScheduleLayout, ReaderRunsAfterTheWriterBeforeIt)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<ReaderOf<0>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1}}));
}

TEST_F(ScheduleLayout, WriterAddedAfterAReaderRunsAfterIt)
{
    // insertion order is kept: the reader only sees deferred events
    network.AddStation<ReaderOf<0>>();
    network.AddStation<WriterOf<0>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1}}));
}

TEST_F(ScheduleLayout, ReadersOfTheSameTypeShareAStage)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<ReaderOf<0, 0>>();
    network.AddStation<ReaderOf<0, 1>>();
    network.AddStation<ReaderOf<0, 2>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1, 2, 3}}));
}

TEST_F(ScheduleLayout, ModifierWaitsForEarlierReaders)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<ReaderOf<0>>();
    network.AddStation<ModifierOf<0>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1}, {2}}));
}

TEST_F(ScheduleLayout, WritersOfTheSameTypeRunInOrder)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<ReadWriteOf<0>>();
    network.AddStation<DeferredWriterOf<0>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1}, {2}}));
}

TEST_F(ScheduleLayout, ReadingAndWritingTheSameTypeCountsAsWriting)
{
    // ReadWriteOf<0> must not share a stage with the reader, even though both read Ev<0>
    network.AddStation<ReaderOf<0>>();
    network.AddStation<ReadWriteOf<0>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1}}));
}

TEST_F(ScheduleLayout, ChainTakesOneStagePerLink)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<Relay<0, 1>>();
    network.AddStation<Relay<1, 2>>();
    network.AddStation<Relay<2, 3>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1}, {2}, {3}}));
}

TEST_F(ScheduleLayout, StationWaitsForItsLatestDependency)
{
    // the worked example: every station lands one stage after the latest station it conflicts with
    network.AddStation<Input>();      // #0
    network.AddStation<Physics>();    // #1
    network.AddStation<KeyLogger>();  // #2
    network.AddStation<KeyHandler>(); // #3
    network.AddStation<MoveLogger>(); // #4
    network.AddStation<Animator>();   // #5
    network.AddStation<Renderer>();   // #6
    network.AddStation<Audio>();      // #7
    network.AddStation<Spawner>();    // #8

    EXPECT_EQ(network.GetStages(), (Stages{{0, 1}, {2, 4}, {3}, {5, 7}, {6}, {8}}));
    EXPECT_TRUE(network.VerifyStages());
}

TEST_F(ScheduleLayout, StagesListStationsInInsertionOrder)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<Independent<0>>();
    network.AddStation<ReaderOf<0>>();
    network.AddStation<Independent<1>>();

    for (const auto& stage : network.GetStages())
    {
        EXPECT_TRUE(std::ranges::is_sorted(stage));
    }
}

TEST_F(ScheduleLayout, StationNamesMatchTheirIndex)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<ReaderOf<0>>();

    ASSERT_EQ(network.GetStationCount(), 2u);
    EXPECT_NE(network.GetStationName(0).find("WriterOf"), std::string_view::npos);
    EXPECT_NE(network.GetStationName(1).find("ReaderOf"), std::string_view::npos);
}

// ---- rebuilding ----

TEST_F(ScheduleRebuild, AddingAStationRebuildsTheStages)
{
    network.AddStation<WriterOf<0>>();
    EXPECT_EQ(network.GetStages(), (Stages{{0}}));

    network.Tick(0.0);
    network.AddStation<ReaderOf<0>>();

    EXPECT_EQ(network.GetStages(), (Stages{{0}, {1}}));
    EXPECT_TRUE(network.VerifyStages());
}

TEST_F(ScheduleRebuild, StationAddedBetweenTicksRunsFromTheNextTick)
{
    std::vector<int> calls;
    network.AddStation<CallRecorder<0>>(&calls);
    network.Tick(0.0);

    network.AddStation<CallRecorder<1>>(&calls);
    network.Tick(0.0);

    EXPECT_EQ(calls, (std::vector<int>{0, 0, 1}));
}

TEST_F(ScheduleRebuild, StagesAreOnlyBuiltOncePerChange)
{
    network.AddStation<WriterOf<0>>();
    network.AddStation<ReaderOf<0>>();

    network.Tick(0.0);
    int builds = 0;
    for (const LogEntry& entry : logs.Entries())
    {
        builds += entry.Message == "Stage graph built";
    }

    network.Tick(0.0);
    network.GetStages();
    int buildsAfter = 0;
    for (const LogEntry& entry : logs.Entries())
    {
        buildsAfter += entry.Message == "Stage graph built";
    }

    EXPECT_EQ(builds, 1);
    EXPECT_EQ(buildsAfter, 1);
}

TEST_F(ScheduleRebuild, InactiveStationsKeepTheirStage)
{
    // deactivates itself on its first tick
    struct Quitter : Rail::Station
    {
        explicit Quitter(std::vector<int>* calls) : m_Calls(calls) {}
        RAIL_READ(m_In, Ev<0>);
        void OnTick(Rail::TickContext) override
        {
            m_Calls->push_back(1);
            Deactivate();
        }
        std::vector<int>* m_Calls;
    };

    std::vector<int> calls;
    network.AddStation<WriterOf<0>>();
    network.AddStation<Quitter>(&calls);
    Stages before = network.GetStages();

    network.Tick(0.0);
    network.Tick(0.0);

    // deactivating does not rebuild; the station keeps its stage and is skipped at runtime
    EXPECT_EQ(network.GetStages(), before);
    EXPECT_EQ(calls, (std::vector<int>{1}));
}

// ---- stage order ----

TEST_F(StageOrderTest, InsertionOrderRunsStationsAsAdded)
{
    std::vector<int> calls;
    network.AddStation<CallRecorder<0>>(&calls);
    network.AddStation<CallRecorder<1>>(&calls);
    network.AddStation<CallRecorder<2>>(&calls);

    network.Tick(0.0);
    EXPECT_EQ(calls, (std::vector<int>{0, 1, 2}));
}

TEST_F(StageOrderTest, ReversedOrderRunsEachStageBackwards)
{
    std::vector<int> calls;
    network.SetStageOrder(Rail::StageOrder::Reversed);
    network.AddStation<CallRecorder<0>>(&calls);
    network.AddStation<CallRecorder<1>>(&calls);
    network.AddStation<CallRecorder<2>>(&calls);

    network.Tick(0.0);
    EXPECT_EQ(calls, (std::vector<int>{2, 1, 0}));
}

TEST_F(StageOrderTest, ShuffledOrderStillRunsEveryStationOnce)
{
    std::vector<int> calls;
    network.SetStageOrder(Rail::StageOrder::Shuffled, 1234);
    network.AddStation<CallRecorder<0>>(&calls);
    network.AddStation<CallRecorder<1>>(&calls);
    network.AddStation<CallRecorder<2>>(&calls);
    network.AddStation<CallRecorder<3>>(&calls);

    for (int i = 0; i < 20; ++i)
    {
        network.Tick(0.0);
    }

    // each tick runs all four, and over 20 ticks the order changes at least once
    ASSERT_EQ(calls.size(), 80u);
    bool orderChanged = false;
    for (std::size_t tick = 1; tick < 20; ++tick)
    {
        std::vector<int> previous(calls.begin() + (tick - 1) * 4, calls.begin() + tick * 4);
        std::vector<int> current(calls.begin() + tick * 4, calls.begin() + (tick + 1) * 4);
        std::ranges::sort(current);
        EXPECT_EQ(current, (std::vector<int>{0, 1, 2, 3}));
        orderChanged |= !std::ranges::equal(previous, std::vector<int>(calls.begin() + tick * 4, calls.begin() + (tick + 1) * 4));
    }
    EXPECT_TRUE(orderChanged);
}

TEST_F(StageOrderTest, OrderNeverCrossesStages)
{
    // a writer and its reader are in different stages, so even reversed the writer runs first
    std::vector<int> seen;
    network.SetStageOrder(Rail::StageOrder::Reversed);

    struct Writer : Rail::Station
    {
        RAIL_WRITE(m_Out, Ev<0>);
        void OnTick(Rail::TickContext) override { m_Out.Emit(Ev<0>{.x = 7}); }
    };
    struct Reader : Rail::Station
    {
        explicit Reader(std::vector<int>* seen) : m_Seen(seen) {}
        RAIL_READ(m_In, Ev<0>);
        void OnTick(Rail::TickContext) override
        {
            for (const Ev<0>& event : m_In.Observe())
            {
                m_Seen->push_back(event.x);
            }
        }
        std::vector<int>* m_Seen;
    };

    network.AddStation<Writer>();
    network.AddStation<Reader>(&seen);
    network.Tick(0.0);

    EXPECT_EQ(seen, (std::vector<int>{7}));
}

// ---- property: random railings ----

TEST(ScheduleProperty, RandomRailingsHaveValidStages)
{
    for (std::uint32_t seed = 0; seed < 300; ++seed)
    {
        RandomRailing railing = MakeRandomRailing(seed);
        RunResult result = RunRailing(railing, Rail::StageOrder::Insertion, 0, 1);

        ASSERT_TRUE(result.StagesValid) << "seed " << seed << "\n" << Describe(railing);
        ASSERT_LE(result.StageCount, railing.size()) << "seed " << seed;
    }
}

TEST(ScheduleProperty, StageOrderNeverChangesResults)
{
    // running the stations of a stage backwards or shuffled must give exactly the same events to every station.
    // this is what threads will do, so a failure here is a race waiting to happen
    constexpr int Ticks = 6;

    for (std::uint32_t seed = 0; seed < 300; ++seed)
    {
        RandomRailing railing = MakeRandomRailing(seed);
        RunResult expected = RunRailing(railing, Rail::StageOrder::Insertion, 0, Ticks);

        RunResult reversed = RunRailing(railing, Rail::StageOrder::Reversed, 0, Ticks);
        ASSERT_EQ(reversed.Logs, expected.Logs) << "Reversed differs, seed " << seed << "\n" << Describe(railing);

        for (std::uint64_t shuffle = 0; shuffle < 5; ++shuffle)
        {
            RunResult shuffled = RunRailing(railing, Rail::StageOrder::Shuffled, shuffle, Ticks);
            ASSERT_EQ(shuffled.Logs, expected.Logs)
                << "Shuffled(" << shuffle << ") differs, seed " << seed << "\n" << Describe(railing);
        }
    }
}

TEST(ScheduleProperty, RandomRailingsActuallyExerciseTheSchedule)
{
    // guards the property tests above: they only mean something if the railings share stages and see events
    int sharedStages = 0;
    int stationsThatSawEvents = 0;

    for (std::uint32_t seed = 0; seed < 300; ++seed)
    {
        RandomRailing railing = MakeRandomRailing(seed);
        RunResult result = RunRailing(railing, Rail::StageOrder::Insertion, 0, 3);

        sharedStages += result.StageCount < railing.size();
        for (const auto& log : result.Logs)
        {
            stationsThatSawEvents += !log.empty();
        }
    }

    EXPECT_GT(sharedStages, 100);
    EXPECT_GT(stationsThatSawEvents, 300);
}
