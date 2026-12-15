// Tests for running stations in parallel.
//
// Stations that share no event types (one does not write what the other reads or writes) may run at the
// same time, while dependent stations must keep their insertion order. The tests here pin that contract
// down through the public API only, so they hold whatever the scheduler looks like internally:
//
// - ParallelCorrectness: results must match the sequential order exactly. These pass with a sequential
//   Tick, and must keep passing once stations run in parallel.
// - ParallelSafety: dependent stations must never overlap in time.
// - ParallelSchedule: independent stations must actually overlap, now that Tick runs them on the thread pool.
//
// Every station writes only to state it owns (passed in through its constructor), so the tests
// themselves are race free and can be run under -fsanitize=thread (RAIL_ENABLE_TSAN).

#include "Rail.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <gtest/gtest.h>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace
{
    template <int N>
    struct Value : public Rail::Event
    {
        int X = 0;
    };

    // the value a Source produces for a given tick and index
    int SourceValue(std::uint64_t tick, int index)
    {
        return static_cast<int>(tick) * 100 + index;
    }

    // what a Relay turns a value into
    int RelayValue(int x)
    {
        return x * 2 + 1;
    }

    // writes `count` Value<N> every tick
    template <int N, int Id = 0>
    class Source : public Rail::Station
    {
    public:
        explicit Source(int count) : m_Count(count)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            for (int i = 0; i < m_Count; ++i)
            {
                m_Out.Emit(Value<N>{.X = SourceValue(tick.Tick, i)});
            }
        }

    private:
        RAIL_WRITE(m_Out, Value<N>);
        int m_Count;
    };

    // reads Value<In>, handles it, and writes a transformed Value<Out>
    template <int In, int Out>
    class Relay : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (auto value : m_In.Dispatch())
            {
                m_Out.Emit(Value<Out>{.X = RelayValue(value->X)});
                value.Handle();
            }
        }

    private:
        RAIL_MODIFY(m_In, Value<In>);
        RAIL_WRITE(m_Out, Value<Out>);
    };

    // observes every unhandled Value<N> and records it
    template <int N, int Id = 0>
    class Sink : public Rail::Station
    {
    public:
        explicit Sink(std::vector<int>* seen) : m_Seen(seen)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            for (const Value<N>& value : m_In.Observe())
            {
                m_Seen->push_back(value.X);
            }
        }

    private:
        RAIL_READ(m_In, Value<N>);
        std::vector<int>* m_Seen;
    };

    // handles every Value<N> it dispatches
    template <int N>
    class Consumer : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (auto value : m_In.Dispatch())
            {
                value.Handle();
            }
        }

    private:
        RAIL_MODIFY(m_In, Value<N>);
    };

    // doubles every Value<N> in place
    template <int N>
    class Doubler : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (auto value : m_In.Dispatch())
            {
                value.Mutable().X *= 2;
            }
        }

    private:
        RAIL_MODIFY(m_In, Value<N>);
    };

    // requests an exit on a given tick
    class ExitOnTick : public Rail::Station
    {
    public:
        explicit ExitOnTick(std::uint64_t tick) : m_Tick(tick)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Tick == m_Tick)
            {
                m_Exit.Emit(Rail::NetworkEvents::Exit{});
            }
        }

    private:
        RAIL_WRITE(m_Exit, Rail::NetworkEvents::Exit);
        std::uint64_t m_Tick;
    };

    // detects any two stations sharing a tracker running at the same time
    struct OverlapTracker
    {
        std::atomic<int> InFlight = 0;
        std::atomic<bool> Overlapped = false;

        void Run()
        {
            if (InFlight.fetch_add(1) != 0)
            {
                Overlapped = true;
            }

            // widen the window so an overlap is very likely to be caught
            std::this_thread::sleep_for(std::chrono::milliseconds(2));

            if (InFlight.fetch_sub(1) != 1)
            {
                Overlapped = true;
            }
        }
    };

    // a Source that also reports to an OverlapTracker
    template <int N, int Id = 0>
    class TrackedSource : public Rail::Station
    {
    public:
        explicit TrackedSource(OverlapTracker* tracker) : m_Tracker(tracker)
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Tracker->Run();
            m_Out.Emit(Value<N>{.X = Id});
        }

    private:
        RAIL_WRITE(m_Out, Value<N>);
        OverlapTracker* m_Tracker;
    };

    // a Sink that also reports to an OverlapTracker
    template <int N>
    class TrackedSink : public Rail::Station
    {
    public:
        explicit TrackedSink(OverlapTracker* tracker) : m_Tracker(tracker)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            m_Tracker->Run();
            for (auto value : m_In.Dispatch())
            {
                value.Handle();
            }
        }

    private:
        RAIL_MODIFY(m_In, Value<N>);
        OverlapTracker* m_Tracker;
    };

    // every station waits here until all of them have arrived, or the timeout passes
    struct Rendezvous
    {
        explicit Rendezvous(int expected) : Expected(expected)
        {
        }

        // returns true if every station arrived before the timeout
        bool Arrive(std::chrono::milliseconds timeout)
        {
            std::unique_lock lock(Mutex);
            ++Arrived;
            Condition.notify_all();
            return Condition.wait_for(lock, timeout, [this] { return Arrived >= Expected; });
        }

        std::mutex Mutex;
        std::condition_variable Condition;
        int Arrived = 0;
        int Expected;
    };

    // declares no reads or writes, so it is independent of every other station
    template <int Id>
    class RendezvousStation : public Rail::Station
    {
    public:
        RendezvousStation(Rendezvous* rendezvous, bool* met) : m_Rendezvous(rendezvous), m_Met(met)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            *m_Met = m_Rendezvous->Arrive(std::chrono::milliseconds(250));
        }

    private:
        Rendezvous* m_Rendezvous;
        bool* m_Met;
    };

    std::vector<int> ExpectedSourceValues(std::uint64_t ticks, int count)
    {
        std::vector<int> values;
        for (std::uint64_t tick = 0; tick < ticks; ++tick)
        {
            for (int i = 0; i < count; ++i)
            {
                values.push_back(SourceValue(tick, i));
            }
        }
        return values;
    }

    class ParallelTest : public ::testing::Test
    {
    protected:
        void TickN(int ticks)
        {
            for (int i = 0; i < ticks; ++i)
            {
                network.Tick(0.0);
            }
        }

        // the default thread count is half the hardware threads, which is a single thread on small machines.
        // the count includes the thread that calls Tick
        bool UseWorkers(std::size_t workers)
        {
            if (std::thread::hardware_concurrency() < workers)
            {
                return false;
            }

            network.SetNumberOfWorkers(workers);
            return true;
        }

        // only one network can exist at a time, so tests that build their own call m_Fixture.reset() first
        std::optional<Rail::Network> m_Fixture{std::in_place};
        Rail::Network& network = *m_Fixture;
    };

    using ParallelCorrectness = ParallelTest;
    using ParallelSafety = ParallelTest;
    using ParallelSchedule = ParallelTest;
}

// ---- correctness: results must match the sequential order ----

TEST_F(ParallelCorrectness, IndependentPipelinesProduceExactResults)
{
    constexpr int Ticks = 50;
    constexpr int Count = 20;
    std::vector<int> seen0, seen1, seen2, seen3;

    // four pipelines that share no event types, so they may all run at once
    network.AddStation<Source<0>>(Count);
    network.AddStation<Source<10>>(Count);
    network.AddStation<Source<20>>(Count);
    network.AddStation<Source<30>>(Count);

    network.AddStation<Relay<0, 1>>();
    network.AddStation<Relay<10, 11>>();
    network.AddStation<Relay<20, 21>>();
    network.AddStation<Relay<30, 31>>();

    network.AddStation<Sink<1>>(&seen0);
    network.AddStation<Sink<11>>(&seen1);
    network.AddStation<Sink<21>>(&seen2);
    network.AddStation<Sink<31>>(&seen3);
    TickN(Ticks);

    std::vector<int> expected;
    for (int value : ExpectedSourceValues(Ticks, Count))
    {
        expected.push_back(RelayValue(value));
    }

    EXPECT_EQ(seen0, expected);
    EXPECT_EQ(seen1, expected);
    EXPECT_EQ(seen2, expected);
    EXPECT_EQ(seen3, expected);
}

TEST_F(ParallelCorrectness, ChainSeesEveryStageInOrder)
{
    constexpr int Ticks = 20;
    constexpr int Count = 5;
    std::vector<int> seen;

    network.AddStation<Source<0>>(Count);
    network.AddStation<Relay<0, 1>>();
    network.AddStation<Relay<1, 2>>();
    network.AddStation<Relay<2, 3>>();
    network.AddStation<Sink<3>>(&seen);
    TickN(Ticks);

    std::vector<int> expected;
    for (int value : ExpectedSourceValues(Ticks, Count))
    {
        expected.push_back(RelayValue(RelayValue(RelayValue(value))));
    }

    EXPECT_EQ(seen, expected);
}

TEST_F(ParallelCorrectness, FanOutObserversAllSeeEveryEvent)
{
    constexpr int Ticks = 20;
    constexpr int Count = 10;
    std::vector<int> seen0, seen1, seen2, seen3;

    // observers only read, so they may all run at the same time
    network.AddStation<Source<0>>(Count);
    network.AddStation<Sink<0, 0>>(&seen0);
    network.AddStation<Sink<0, 1>>(&seen1);
    network.AddStation<Sink<0, 2>>(&seen2);
    network.AddStation<Sink<0, 3>>(&seen3);
    TickN(Ticks);

    std::vector<int> expected = ExpectedSourceValues(Ticks, Count);
    EXPECT_EQ(seen0, expected);
    EXPECT_EQ(seen1, expected);
    EXPECT_EQ(seen2, expected);
    EXPECT_EQ(seen3, expected);
}

TEST_F(ParallelCorrectness, WritersOfTheSameTypeKeepInsertionOrder)
{
    std::vector<int> seen;

    // both write Value<0>, so they must run in order and their events must stay in that order
    network.AddStation<Source<0, 0>>(3);
    network.AddStation<Source<0, 1>>(2);
    network.AddStation<Sink<0>>(&seen);
    TickN(1);

    EXPECT_EQ(seen, (std::vector<int>{0, 1, 2, 0, 1}));
}

TEST_F(ParallelCorrectness, HandledEventsAreHiddenFromLaterReaders)
{
    std::vector<int> before, after;

    // the consumer and both sinks only read Value<0>, but Handle() changes what later readers see,
    // so the consumer must finish before the second sink runs
    network.AddStation<Source<0>>(4);
    network.AddStation<Sink<0, 0>>(&before);
    network.AddStation<Consumer<0>>();
    network.AddStation<Sink<0, 1>>(&after);
    TickN(10);

    EXPECT_EQ(before, ExpectedSourceValues(10, 4));
    EXPECT_TRUE(after.empty());
}

TEST_F(ParallelCorrectness, MutationsAreVisibleToLaterReadersOnly)
{
    std::vector<int> before, after;

    // Mutable() changes the event in place, so readers on either side must see a consistent value
    network.AddStation<Source<0>>(4);
    network.AddStation<Sink<0, 0>>(&before);
    network.AddStation<Doubler<0>>();
    network.AddStation<Sink<0, 1>>(&after);
    TickN(10);

    std::vector<int> expected = ExpectedSourceValues(10, 4);
    EXPECT_EQ(before, expected);

    for (int& value : expected)
    {
        value *= 2;
    }
    EXPECT_EQ(after, expected);
}

TEST_F(ParallelCorrectness, ExitFromIndependentStationStopsNetwork)
{
    std::vector<int> seen;

    network.AddStation<Source<0>>(1);
    network.AddStation<ExitOnTick>(3);
    network.AddStation<Sink<0>>(&seen);

    int ticks = 0;
    while (network.IsRunning() && ticks < 100)
    {
        network.Tick(0.0);
        ++ticks;
    }

    EXPECT_EQ(ticks, 4);
    EXPECT_EQ(seen, ExpectedSourceValues(4, 1));
}

TEST_F(ParallelCorrectness, RepeatedRunsAreDeterministic)
{
    m_Fixture.reset();

    // a parallel scheduler must not let thread timing change the results
    auto run = []
    {
        std::vector<int> seen0, seen1;
        Rail::Network network;
        network.AddStation<Source<0, 0>>(8);
        network.AddStation<Source<0, 1>>(8);
        network.AddStation<Source<10>>(8);
        network.AddStation<Relay<0, 1>>();
        network.AddStation<Relay<10, 11>>();
        network.AddStation<Sink<1>>(&seen0);
        network.AddStation<Sink<11>>(&seen1);
        for (int i = 0; i < 30; ++i)
        {
            network.Tick(0.0);
        }
        seen0.insert(seen0.end(), seen1.begin(), seen1.end());
        return seen0;
    };

    std::vector<int> first = run();
    for (int i = 0; i < 20; ++i)
    {
        ASSERT_EQ(run(), first) << "run " << i << " differs from the first run";
    }
}

// ---- safety: dependent stations must never overlap ----

TEST_F(ParallelSafety, WriterAndReaderNeverOverlap)
{
    OverlapTracker tracker;

    network.AddStation<TrackedSource<0>>(&tracker);
    network.AddStation<TrackedSink<0>>(&tracker);
    TickN(20);

    EXPECT_FALSE(tracker.Overlapped);
}

TEST_F(ParallelSafety, WritersOfTheSameTypeNeverOverlap)
{
    OverlapTracker tracker;

    network.AddStation<TrackedSource<0, 0>>(&tracker);
    network.AddStation<TrackedSource<0, 1>>(&tracker);
    network.AddStation<TrackedSource<0, 2>>(&tracker);
    TickN(20);

    EXPECT_FALSE(tracker.Overlapped);
}

// ---- schedule: independent stations must actually run in parallel ----

TEST_F(ParallelSchedule, IndependentStationsRunConcurrently)
{
    // each station waits for the other; run one after another, the first one times out
    if (!UseWorkers(2))
    {
        GTEST_SKIP() << "needs at least 2 hardware threads";
    }

    Rendezvous rendezvous(2);
    bool met0 = false, met1 = false;

    network.AddStation<RendezvousStation<0>>(&rendezvous, &met0);
    network.AddStation<RendezvousStation<1>>(&rendezvous, &met1);
    TickN(1);

    EXPECT_TRUE(met0);
    EXPECT_TRUE(met1);
}

TEST_F(ParallelSchedule, IndependentWritersRunConcurrently)
{
    // writers of different types share nothing, so their trackers must see them overlap
    if (!UseWorkers(2))
    {
        GTEST_SKIP() << "needs at least 2 hardware threads";
    }

    OverlapTracker tracker;

    network.AddStation<TrackedSource<0>>(&tracker);
    network.AddStation<TrackedSource<10>>(&tracker);
    TickN(20);

    EXPECT_TRUE(tracker.Overlapped);
}
