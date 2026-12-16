// Tests for the threaded schedule, through the public API only.
//
// - ThreadAffinity: RAIL_MAIN_THREADED() stations always run on the thread that calls Tick; others run on the pool,
//   which the ticking thread helps with.
// - Workers: SetNumberOfWorkers(n) is the total number of threads, counting the one that calls Tick. 1 runs
//   everything on the ticking thread, 0 falls back to 1, and more than the hardware threads is clamped.
// - ScheduleOrder: stations that conflict keep their insertion order, even when stations run on several threads.
// - ScheduleProperty: random railings run on the real, threaded scheduler, and every station must see exactly what
//   a plain single-threaded model of Rail's rules says it would. The model lives in this file and uses no Rail code,
//   so a scheduling bug can't hide by being wrong in the same way twice.

#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace RailTest;

namespace
{
    template <int N>
    struct Ev : public Rail::Event
    {
        int x = 0;
    };

    // ---- thread affinity ----

    // the threads a group of stations ran on; shared between stations, so it is locked
    struct ThreadLog
    {
        void Record(std::thread::id id)
        {
            std::lock_guard lock(Mutex);
            Ids.push_back(id);
        }

        std::mutex Mutex;
        std::vector<std::thread::id> Ids;
    };

    template <int Id>
    class MainThreadStation : public Rail::Station
    {
    public:
        RAIL_MAIN_THREADED();

        explicit MainThreadStation(ThreadLog* log) : m_Log(log)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            m_Log->Record(std::this_thread::get_id());
        }

    private:
        ThreadLog* m_Log;
    };

    template <int Id>
    class PoolStation : public Rail::Station
    {
    public:
        explicit PoolStation(ThreadLog* log) : m_Log(log)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            m_Log->Record(std::this_thread::get_id());
        }

    private:
        ThreadLog* m_Log;
    };

    // waits until every MeetingStation has started, so two of them can only finish if they run at the same time.
    // gives up after a second, so a sequential schedule fails instead of hanging
    template <int Id>
    class MeetingStation : public Rail::Station
    {
    public:
        MeetingStation(ThreadLog* log, std::atomic<int>* arrived) : m_Log(log), m_Arrived(arrived)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            m_Log->Record(std::this_thread::get_id());
            m_Arrived->fetch_add(1);

            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (m_Arrived->load() < 2 && std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::yield();
            }
        }

    private:
        ThreadLog* m_Log;
        std::atomic<int>* m_Arrived;
    };

    // a main-threaded station that takes part in the event flow
    class MainThreadRelay : public Rail::Station
    {
    public:
        RAIL_MAIN_THREADED();

        RAIL_READ(m_In, Ev<0>);
        RAIL_WRITE(m_Out, Ev<1>);

        void OnTick(Rail::TickContext) override
        {
            for (const Ev<0>& event : m_In.Observe())
            {
                m_Out.Emit(Ev<1>{.x = event.x + 1});
            }
        }
    };

    class Source : public Rail::Station
    {
    public:
        RAIL_WRITE(m_Out, Ev<0>);

        void OnTick(Rail::TickContext tick) override
        {
            m_Out.Emit(Ev<0>{.x = static_cast<int>(tick.Tick) * 10});
        }
    };

    template <int N>
    class Sink : public Rail::Station
    {
    public:
        explicit Sink(std::vector<int>* seen) : m_Seen(seen)
        {
        }

        RAIL_READ(m_In, Ev<N>);

        void OnTick(Rail::TickContext) override
        {
            for (const Ev<N>& event : m_In.Observe())
            {
                m_Seen->push_back(event.x);
            }
        }

    private:
        std::vector<int>* m_Seen;
    };

    // ---- ordering ----

    // appends its id to every event's value, so the final value spells out the order the stations ran in
    template <int Id>
    class AppendId : public Rail::Station
    {
    public:
        RAIL_MODIFY(m_Events, Ev<0>);

        void OnTick(Rail::TickContext) override
        {
            for (auto event : m_Events.Dispatch())
            {
                event.Mutable().x = event->x * 10 + Id;
            }
        }
    };

    class OneEvent : public Rail::Station
    {
    public:
        RAIL_WRITE(m_Out, Ev<0>);

        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ev<0>{.x = 0});
        }
    };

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

    using RandomRailing = std::vector<std::vector<PortSpec>>;
    using Logs = std::vector<std::vector<int>>;

    // what each kind of port does with its events. RandomStation and the model both use these, so they can't drift
    int LogValue(int type, int x)
    {
        return type * 10'000 + x;
    }

    int Modified(int x, int id)
    {
        return (x * 3 + id) % 1'000;
    }

    bool HandlesAfterModify(int x, int id)
    {
        return (x + id) % 3 == 0;
    }

    int Written(int id, int tick, int k)
    {
        return (id * 100 + tick * 10 + k) % 1'000;
    }

    int WrittenDeferred(int id, int tick)
    {
        return (id * 100 + tick * 10 + 5) % 1'000;
    }

    // a station whose ports are chosen at runtime. everything it sees goes into its own log
    class RandomStation : public Rail::Station
    {
    public:
        RandomStation(int id, const std::vector<PortSpec>& ports, std::vector<int>* log) : m_Id(id), m_Log(log)
        {
            for (const PortSpec& port : ports)
            {
                switch (port.Type)
                {
                case 0:
                    AddPort<0>(port.Access);
                    break;
                case 1:
                    AddPort<1>(port.Access);
                    break;
                case 2:
                    AddPort<2>(port.Access);
                    break;
                default:
                    AddPort<3>(port.Access);
                    break;
                }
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
        template <int N>
        void AddPort(RandomAccess access)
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
                            m_Log->push_back(LogValue(N, event.x));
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
                            m_Log->push_back(LogValue(N, event->x));
                            event.Mutable().x = Modified(event->x, m_Id);
                            if (HandlesAfterModify(event->x, m_Id))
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
                        port->Emit(Ev<N>{.x = Written(m_Id, tick, 0)});
                        port->Emit(Ev<N>{.x = Written(m_Id, tick, 1)});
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
                        port->Emit(Ev<N>{.x = WrittenDeferred(m_Id, tick)});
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
            m_OwnedPorts.push_back(std::move(port));
            return raw;
        }

        int m_Id;
        std::vector<int>* m_Log;
        std::vector<std::unique_ptr<Rail::PortBase>> m_OwnedPorts;
        std::vector<std::function<void(int)>> m_Actions;
    };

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

    // runs the railing on Rail's real, threaded scheduler
    Logs RunOnRail(const RandomRailing& railing, int ticks)
    {
        Logs logs(railing.size());

        Rail::Network network;
        for (std::size_t i = 0; i < railing.size(); ++i)
        {
            network.AddStation<RandomStation>(static_cast<int>(i), railing[i], &logs[i]);
        }

        for (int t = 0; t < ticks; ++t)
        {
            network.Tick(0.0);
        }
        return logs;
    }

    // Rail's rules, run one station at a time in insertion order:
    // - a station sees the committed, unhandled events of the current tick
    // - Modify changes events in place at once; Handle only takes effect when the station commits
    // - a station commits once it has run: staged events become current, deferred events wait for the next tick
    // - at the end of the tick current events are dropped and deferred events become current
    Logs RunOnModel(const RandomRailing& railing, int ticks)
    {
        struct Slot
        {
            int X = 0;
            bool Handled = false;
            bool PendingHandled = false;
        };

        struct Batch
        {
            std::vector<Slot> Current, Next, Staged, StagedNext;
        };

        std::array<Batch, RandomEventTypes> batches;
        Logs logs(railing.size());

        for (int tick = 0; tick < ticks; ++tick)
        {
            for (std::size_t i = 0; i < railing.size(); ++i)
            {
                int id = static_cast<int>(i);

                for (const PortSpec& port : railing[i])
                {
                    Batch& batch = batches[port.Type];
                    switch (port.Access)
                    {
                    case RandomAccess::Read:
                        for (const Slot& slot : batch.Current)
                        {
                            if (!slot.Handled)
                            {
                                logs[i].push_back(LogValue(port.Type, slot.X));
                            }
                        }
                        break;
                    case RandomAccess::Modify:
                        for (Slot& slot : batch.Current)
                        {
                            if (slot.Handled)
                            {
                                continue;
                            }
                            logs[i].push_back(LogValue(port.Type, slot.X));
                            slot.X = Modified(slot.X, id);
                            if (HandlesAfterModify(slot.X, id))
                            {
                                slot.PendingHandled = true;
                            }
                        }
                        break;
                    case RandomAccess::Write:
                        batch.Staged.push_back({.X = Written(id, tick, 0)});
                        batch.Staged.push_back({.X = Written(id, tick, 1)});
                        break;
                    case RandomAccess::WriteDefer:
                        batch.StagedNext.push_back({.X = WrittenDeferred(id, tick)});
                        break;
                    }
                }

                // commit; only this station has anything staged or pending, so committing every batch is the same
                for (Batch& batch : batches)
                {
                    for (Slot& slot : batch.Current)
                    {
                        slot.Handled |= slot.PendingHandled;
                        slot.PendingHandled = false;
                    }
                    batch.Current.insert(batch.Current.end(), batch.Staged.begin(), batch.Staged.end());
                    batch.Next.insert(batch.Next.end(), batch.StagedNext.begin(), batch.StagedNext.end());
                    batch.Staged.clear();
                    batch.StagedNext.clear();
                }
            }

            for (Batch& batch : batches)
            {
                batch.Current = std::move(batch.Next);
                batch.Next.clear();
            }
        }

        return logs;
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

// ---- thread affinity ----

TEST(ThreadAffinity, MainThreadedStationsRunOnTheTickingThread)
{
    ThreadLog log;
    Rail::Network network;
    network.AddStation<MainThreadStation<0>>(&log);
    network.AddStation<MainThreadStation<1>>(&log);

    for (int i = 0; i < 20; ++i)
    {
        network.Tick(0.0);
    }

    ASSERT_EQ(log.Ids.size(), 40u);
    for (std::thread::id id : log.Ids)
    {
        EXPECT_EQ(id, std::this_thread::get_id());
    }
}

TEST(ThreadAffinity, PoolStationsRunOnTheTickingThreadAndTheWorkers)
{
    // each station waits for the other, so with two threads they must be on different ones at the same time
    if (std::thread::hardware_concurrency() < 2)
    {
        GTEST_SKIP() << "needs at least 2 hardware threads";
    }

    ThreadLog log;
    std::atomic<int> arrived = 0;
    Rail::Network network;
    network.SetNumberOfWorkers(2);
    network.AddStation<MeetingStation<0>>(&log, &arrived);
    network.AddStation<MeetingStation<1>>(&log, &arrived);
    network.Tick(0.0);

    ASSERT_EQ(log.Ids.size(), 2u);
    EXPECT_NE(log.Ids[0], log.Ids[1]);
    EXPECT_EQ(arrived.load(), 2);
}

TEST(ThreadAffinity, MainAndPoolStationsShareAStageAndEachRunOnce)
{
    ThreadLog mainLog;
    ThreadLog poolLog;
    Rail::Network network;
    network.AddStation<MainThreadStation<0>>(&mainLog);
    network.AddStation<PoolStation<0>>(&poolLog);
    network.AddStation<MainThreadStation<1>>(&mainLog);
    network.AddStation<PoolStation<1>>(&poolLog);

    for (int i = 0; i < 10; ++i)
    {
        network.Tick(0.0);
    }

    // pool stations may run on the ticking thread too, so only the main-threaded ones have a fixed thread
    EXPECT_EQ(mainLog.Ids.size(), 20u);
    EXPECT_EQ(poolLog.Ids.size(), 20u);
    for (std::thread::id id : mainLog.Ids)
    {
        EXPECT_EQ(id, std::this_thread::get_id());
    }
}

TEST(ThreadAffinity, MainThreadedStationsTakePartInTheEventFlow)
{
    // pool -> main thread -> pool, across three stages
    std::vector<int> seen;
    Rail::Network network;
    network.AddStation<Source>();
    network.AddStation<MainThreadRelay>();
    network.AddStation<Sink<1>>(&seen);

    for (int i = 0; i < 3; ++i)
    {
        network.Tick(0.0);
    }

    EXPECT_EQ(seen, (std::vector<int>{1, 11, 21}));
}

TEST(ThreadAffinity, MainThreadIsDeclaredOnTheType)
{
    static_assert(Rail::IsMainThreaded<MainThreadStation<0>>);
    static_assert(!Rail::IsMainThreaded<PoolStation<0>>);
}

// ---- worker threads ----

namespace
{
    // runs four independent pool stations for a number of ticks and returns the threads they ran on,
    // which can include the ticking thread
    std::set<std::thread::id> PoolThreadsUsed(Rail::Network& network, int ticks)
    {
        ThreadLog log;
        network.AddStation<PoolStation<0>>(&log);
        network.AddStation<PoolStation<1>>(&log);
        network.AddStation<PoolStation<2>>(&log);
        network.AddStation<PoolStation<3>>(&log);

        for (int i = 0; i < ticks; ++i)
        {
            network.Tick(0.0);
        }

        EXPECT_EQ(log.Ids.size(), static_cast<std::size_t>(ticks) * 4);
        return std::set<std::thread::id>(log.Ids.begin(), log.Ids.end());
    }

    std::size_t HardwareThreads()
    {
        return std::max<std::size_t>(1, std::thread::hardware_concurrency());
    }
}

TEST(Workers, DefaultIsHalfTheHardwareThreadsAndAtLeastOne)
{
    LogCapture logs;
    Rail::Network network;
    std::size_t used = PoolThreadsUsed(network, 50).size();

    EXPECT_EQ(logs.Count(Rail::LogType::Fatal), 0);
    EXPECT_GE(used, 1u);
    EXPECT_LE(used, std::max<std::size_t>(1, HardwareThreads() / 2));
}

TEST(Workers, OneThreadRunsEverythingOnTheTickingThread)
{
    // one thread in total is the ticking thread, with no workers
    LogCapture logs;
    Rail::Network network;
    network.SetNumberOfWorkers(1);

    EXPECT_EQ(logs.Count(Rail::LogType::Fatal), 0);
    EXPECT_EQ(PoolThreadsUsed(network, 20), (std::set{std::this_thread::get_id()}));
}

TEST(Workers, SetNumberOfWorkersLimitsTheThreadsUsed)
{
    if (HardwareThreads() < 2)
    {
        GTEST_SKIP() << "needs at least 2 hardware threads";
    }

    LogCapture logs;
    Rail::Network network;
    network.SetNumberOfWorkers(2);

    std::size_t used = PoolThreadsUsed(network, 50).size();
    EXPECT_EQ(logs.Count(Rail::LogType::Fatal), 0);
    EXPECT_GE(used, 1u);
    EXPECT_LE(used, 2u);
}

TEST(Workers, ZeroFallsBackToTheTickingThread)
{
    LogCapture logs;
    Rail::Network network;
    network.SetNumberOfWorkers(0);

    EXPECT_EQ(logs.Count(Rail::LogType::Fatal), 1);
    EXPECT_EQ(PoolThreadsUsed(network, 20), (std::set{std::this_thread::get_id()}));
}

TEST(Workers, MoreThanTheHardwareThreadsIsClamped)
{
    LogCapture logs;
    Rail::Network network;
    network.SetNumberOfWorkers(HardwareThreads() + 1);

    EXPECT_EQ(logs.Count(Rail::LogType::Fatal), 1);
    EXPECT_LE(PoolThreadsUsed(network, 20).size(), HardwareThreads());
}

TEST(Workers, SettingTheWorkersOnceDoesNotWarn)
{
    LogCapture logs;
    Rail::Network network;
    network.SetNumberOfWorkers(1);
    PoolThreadsUsed(network, 5);

    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);
}

TEST(Workers, AddingStationsAfterTheFirstTickDoesNotWarn)
{
    // every added station rebuilds the graph, but the threads are only made once
    LogCapture logs;
    Rail::Network network;
    ThreadLog log;
    network.AddStation<PoolStation<0>>(&log);
    network.Tick(0.0);
    network.AddStation<PoolStation<1>>(&log);
    network.Tick(0.0);

    EXPECT_EQ(log.Ids.size(), 3u);
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);
}

TEST(Workers, SettingTheWorkersAgainWarnsAndIsIgnored)
{
    LogCapture logs;
    Rail::Network network;
    network.SetNumberOfWorkers(1);
    network.SetNumberOfWorkers(2);

    // still one thread: the second call changed nothing
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 1);
    EXPECT_EQ(PoolThreadsUsed(network, 20), (std::set{std::this_thread::get_id()}));
}

TEST(Workers, SettingTheWorkersAfterTheFirstTickWarnsAndIsIgnored)
{
    LogCapture logs;
    Rail::Network network;
    network.SetNumberOfWorkers(1);

    ThreadLog log;
    network.AddStation<PoolStation<0>>(&log);
    network.AddStation<PoolStation<1>>(&log);
    network.Tick(0.0);
    network.SetNumberOfWorkers(2);
    for (int i = 0; i < 20; ++i)
    {
        network.Tick(0.0);
    }

    // still one thread: the second call changed nothing
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 1);
    EXPECT_EQ(std::set<std::thread::id>(log.Ids.begin(), log.Ids.end()), (std::set{std::this_thread::get_id()}));
}

TEST(Workers, MainThreadedStationsDoNotNeedTheWorkers)
{
    // main-threaded stations run on the ticking thread whatever the thread count
    Rail::Network network;
    network.SetNumberOfWorkers(1);

    ThreadLog log;
    network.AddStation<MainThreadStation<0>>(&log);
    network.AddStation<MainThreadStation<1>>(&log);
    for (int i = 0; i < 10; ++i)
    {
        network.Tick(0.0);
    }

    ASSERT_EQ(log.Ids.size(), 20u);
    for (std::thread::id id : log.Ids)
    {
        EXPECT_EQ(id, std::this_thread::get_id());
    }
}

// ---- ordering ----

TEST(ScheduleOrder, ConflictingStationsRunInInsertionOrder)
{
    // every AppendId modifies Ev<0>, so they conflict and must run one after another in the order they were added
    for (int run = 0; run < 50; ++run)
    {
        std::vector<int> seen;
        Rail::Network network;
        network.AddStation<OneEvent>();
        network.AddStation<AppendId<1>>();
        network.AddStation<AppendId<2>>();
        network.AddStation<AppendId<3>>();
        network.AddStation<AppendId<4>>();
        network.AddStation<Sink<0>>(&seen);
        network.Tick(0.0);

        ASSERT_EQ(seen, (std::vector<int>{1234})) << "run " << run;
    }
}

TEST(ScheduleOrder, IndependentStationsEachRunOncePerTick)
{
    // stations that share nothing may run in any order, but each runs exactly once per tick
    ThreadLog log;
    Rail::Network network;
    network.AddStation<PoolStation<0>>(&log);
    network.AddStation<PoolStation<1>>(&log);
    network.AddStation<PoolStation<2>>(&log);
    network.AddStation<PoolStation<3>>(&log);

    for (int i = 0; i < 25; ++i)
    {
        network.Tick(0.0);
    }

    EXPECT_EQ(log.Ids.size(), 100u);
}

// ---- property: random railings against the model ----

TEST(ScheduleProperty, ModelMatchesHandWrittenExpectations)
{
    // guards the model itself: writer -> modifier -> reader, one tick
    RandomRailing railing = {
        {{.Type = 0, .Access = RandomAccess::Write}},
        {{.Type = 0, .Access = RandomAccess::Modify}},
        {{.Type = 0, .Access = RandomAccess::Read}},
    };
    Logs logs = RunOnModel(railing, 1);

    // the writer (id 0) emits 0 and 1 on tick 0
    EXPECT_TRUE(logs[0].empty());
    EXPECT_EQ(logs[1], (std::vector<int>{0, 1}));

    // the modifier (id 1) turns 0 -> 1 and 1 -> 4; (1 + 1) % 3 != 0 and (4 + 1) % 3 != 0, so neither is handled
    EXPECT_EQ(logs[2], (std::vector<int>{1, 4}));
}

TEST(ScheduleProperty, ThreadedRailMatchesTheModel)
{
    constexpr int Ticks = 6;

    for (std::uint32_t seed = 0; seed < 300; ++seed)
    {
        RandomRailing railing = MakeRandomRailing(seed);
        Logs expected = RunOnModel(railing, Ticks);

        // several runs, since a race may only show up some of the time
        for (int run = 0; run < 3; ++run)
        {
            ASSERT_EQ(RunOnRail(railing, Ticks), expected)
                << "seed " << seed << ", run " << run << ", railing:\n"
                << Describe(railing);
        }
    }
}

TEST(ScheduleProperty, RandomRailingsActuallyExerciseTheSchedule)
{
    // guards the test above: it only means something if stations see events and there is work to run in parallel
    int stationsThatSawEvents = 0;
    int railingsWithIndependentStations = 0;

    for (std::uint32_t seed = 0; seed < 300; ++seed)
    {
        RandomRailing railing = MakeRandomRailing(seed);
        Logs logs = RunOnModel(railing, 3);
        for (const auto& log : logs)
        {
            stationsThatSawEvents += !log.empty();
        }

        // two stations whose event types don't overlap can share a stage
        bool independent = false;
        for (std::size_t i = 0; i < railing.size() && !independent; ++i)
        {
            for (std::size_t j = 0; j < i && !independent; ++j)
            {
                std::set<int> a, b;
                for (const PortSpec& p : railing[i])
                {
                    a.insert(p.Type);
                }
                for (const PortSpec& p : railing[j])
                {
                    b.insert(p.Type);
                }
                independent = std::ranges::none_of(a, [&](int t) { return b.contains(t); });
            }
        }
        railingsWithIndependentStations += independent;
    }

    EXPECT_GT(stationsThatSawEvents, 300);
    EXPECT_GT(railingsWithIndependentStations, 200);
}
