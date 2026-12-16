// Tests for RAIL_WRITE_SHARED.
//
// Stations that only share-write a type don't wait for each other, but everything else about the type behaves as if
// they had run one at a time in the order they were added: their events end up in add order whatever finishes first,
// and readers, modifiers and plain writers are still ordered around them.

#include "Rail.h"
#include "TestHelpers.h"
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace RailTest;

namespace
{
    struct Seen
    {
        inline static Recorder<int> First;
        inline static Recorder<int> Second;
        inline static std::atomic<int> Started{0};
        inline static std::atomic<bool> Met{false};

        static void Reset()
        {
            First.clear();
            Second.clear();
            Started = 0;
            Met = false;
        }
    };

    class WriteSharedTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Reset();
            network.SetNumberOfWorkers(std::min(4u, std::max(1u, std::thread::hardware_concurrency())));
        }

        LogCapture logs;
        Rail::Network network;
    };

    // share-writes Ping{First}..Ping{First + Count - 1} every tick, after waiting DelayMs
    template <int First, int Count = 2, int DelayMs = 0>
    class SharedWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            if constexpr (DelayMs > 0)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(DelayMs));
            }

            for (int i = 0; i < Count; ++i)
            {
                m_Out.Emit(Ping{.x = First + i});
            }
        }

    private:
        RAIL_WRITE_SHARED(m_Out, Ping);
    };

    // a plain writer of Ping{X}
    template <int X>
    class PlainWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = X});
        }

    private:
        RAIL_WRITE(m_Out, Ping);
    };

    // a deferred writer of Ping{X}, for the next tick
    template <int X>
    class DeferredWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = X});
        }

    private:
        RAIL_WRITE_DEFER(m_Out, Ping);
    };

    // share-writes one ping, then waits until another station has started too, or gives up after a second
    class MeetingWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Seen::Started.fetch_add(1);
            auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (Seen::Started.load() < 2 && std::chrono::steady_clock::now() < giveUp)
            {
                std::this_thread::yield();
            }
            if (Seen::Started.load() >= 2)
            {
                Seen::Met = true;
            }

            m_Out.Emit(Ping{.x = 1});
        }

    private:
        RAIL_WRITE_SHARED(m_Out, Ping);
    };

    // share-writes a ping, then throws
    class ThrowingSharedWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = 99});
            throw std::runtime_error("shared writer failed");
        }

    private:
        RAIL_WRITE_SHARED(m_Out, Ping);
    };

    // share-writes Ping{50} in OnAttach and Ping{60} every tick
    class AttachingSharedWriter : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            m_Out.Emit(Ping{.x = 50});
        }

        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit(Ping{.x = 60});
        }

    private:
        RAIL_WRITE_SHARED(m_Out, Ping);
    };

    // reads Ping and share-writes Ping{100}; records what it read
    class ReadingSharedWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_In.Observe())
            {
                Seen::First.push_back(ping.x);
            }
            m_Out.Emit(Ping{.x = 100});
        }

    private:
        RAIL_READ(m_In, Ping);
        RAIL_WRITE_SHARED(m_Out, Ping);
    };

    // handles every ping
    class Handler : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (auto ping : m_In.Dispatch())
            {
                ping.Handle();
            }
        }

    private:
        RAIL_MODIFY(m_In, Ping);
    };

    // records every ping it sees
    template <Recorder<int>& Out>
    class Reader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (const Ping& ping : m_In.Observe())
            {
                Out.push_back(ping.x);
            }
        }

    private:
        RAIL_READ(m_In, Ping);
    };

    using FirstReader = Reader<Seen::First>;
    using SecondReader = Reader<Seen::Second>;

    // the pings seen over `ticks` ticks, each tick's pings repeated
    std::vector<int> Repeat(const std::vector<int>& perTick, int ticks)
    {
        std::vector<int> all;
        for (int t = 0; t < ticks; ++t)
        {
            all.insert(all.end(), perTick.begin(), perTick.end());
        }
        return all;
    }
}

TEST_F(WriteSharedTest, SharedWritersRunAtTheSameTime)
{
    if (std::thread::hardware_concurrency() < 2)
    {
        GTEST_SKIP() << "needs two threads";
    }

    network.AddStation<MeetingWriter>();
    network.AddStation<MeetingWriter>();
    network.AddStation<FirstReader>();

    network.Tick(0.0);
    EXPECT_TRUE(Seen::Met);
    EXPECT_EQ(Seen::First, (std::vector<int>{1, 1}));
}

TEST_F(WriteSharedTest, EventsAreInAddOrderWhateverFinishesFirst)
{
    // the first writer is the slowest, so with several threads it finishes last
    network.AddStation<SharedWriter<1, 2, 20>>();
    network.AddStation<SharedWriter<3, 2, 5>>();
    network.AddStation<SharedWriter<5, 2>>();
    network.AddStation<FirstReader>();

    for (int i = 0; i < 5; ++i)
    {
        network.Tick(0.0);
    }
    EXPECT_EQ(Seen::First, Repeat({1, 2, 3, 4, 5, 6}, 5));
}

TEST_F(WriteSharedTest, ReaderBetweenSharedWritersSeesOnlyTheEarlierOnes)
{
    network.AddStation<SharedWriter<1>>();
    network.AddStation<FirstReader>();
    network.AddStation<SharedWriter<3>>();
    network.AddStation<SecondReader>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::First, (std::vector<int>{1, 2}));
    EXPECT_EQ(Seen::Second, (std::vector<int>{1, 2, 3, 4}));
}

TEST_F(WriteSharedTest, ModifierBetweenSharedWritersOnlySeesTheEarlierOnes)
{
    network.AddStation<SharedWriter<1, 2, 10>>();
    network.AddStation<Handler>();
    network.AddStation<SharedWriter<3>>();
    network.AddStation<FirstReader>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::First, (std::vector<int>{3, 4}));
}

TEST_F(WriteSharedTest, PlainWriterBetweenSharedWritersKeepsItsPlace)
{
    network.AddStation<SharedWriter<1, 2, 10>>();
    network.AddStation<PlainWriter<10>>();
    network.AddStation<SharedWriter<3, 2, 10>>();
    network.AddStation<SharedWriter<5>>();
    network.AddStation<FirstReader>();

    network.Tick(0.0);
    network.Tick(0.0);
    EXPECT_EQ(Seen::First, Repeat({1, 2, 10, 3, 4, 5, 6}, 2));
}

TEST_F(WriteSharedTest, DeferredEventsComeBeforeSharedOnes)
{
    // deferred events become current before the tick starts, so they come before anything written in it
    network.AddStation<SharedWriter<1, 2, 10>>();
    network.AddStation<DeferredWriter<20>>();
    network.AddStation<FirstReader>();

    network.Tick(0.0);
    network.Tick(0.0);
    EXPECT_EQ(Seen::First, (std::vector<int>{1, 2, 20, 1, 2}));
}

TEST_F(WriteSharedTest, EventsFromOnAttachComeBeforeTheTicksEvents)
{
    network.AddStation<SharedWriter<1, 2, 10>>();
    network.AddStation<FirstReader>();
    network.Tick(0.0);

    // added later, so its OnAttach events are committed before the next tick, and the reader runs before it
    network.AddStation<AttachingSharedWriter>();
    network.Tick(0.0);
    network.Tick(0.0);

    EXPECT_EQ(Seen::First, (std::vector<int>{1, 2, 50, 1, 2, 1, 2}));
}

TEST_F(WriteSharedTest, ThrowingSharedWriterIsRolledBack)
{
    network.AddStation<SharedWriter<1>>();
    network.AddStation<ThrowingSharedWriter>();
    network.AddStation<SharedWriter<3>>();
    network.AddStation<FirstReader>();

    network.Tick(0.0);
    network.Tick(0.0);

    // its event is discarded and it is deactivated; the others are unaffected
    EXPECT_EQ(Seen::First, Repeat({1, 2, 3, 4}, 2));
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
}

TEST_F(WriteSharedTest, StationThatReadsWhatItShareWritesWaitsForTheOthers)
{
    // it reads Ping, so it must see the earlier shared writer's events every time, never only some of them
    network.AddStation<SharedWriter<1, 2, 10>>();
    network.AddStation<ReadingSharedWriter>();
    network.AddStation<SecondReader>();

    for (int i = 0; i < 5; ++i)
    {
        network.Tick(0.0);
    }
    EXPECT_EQ(Seen::First, Repeat({1, 2}, 5));
    EXPECT_EQ(Seen::Second, Repeat({1, 2, 100}, 5));
}

TEST(WriteShared, ResultsAreTheSameOnEveryThreadCount)
{
    LogCapture logs;
    std::vector<int> expected;
    for (std::size_t threads : {1u, 2u, 4u})
    {
        if (threads > std::thread::hardware_concurrency())
        {
            continue;
        }

        Seen::Reset();
        {
            Rail::Network local;
            local.SetNumberOfWorkers(threads);
            local.AddStation<SharedWriter<1, 3, 3>>();
            local.AddStation<SharedWriter<4, 3>>();
            local.AddStation<PlainWriter<10>>();
            local.AddStation<SharedWriter<11, 3, 2>>();
            local.AddStation<SharedWriter<14, 3>>();
            local.AddStation<FirstReader>();
            for (int i = 0; i < 3; ++i)
            {
                local.Tick(0.0);
            }
        }

        if (expected.empty())
        {
            expected = Seen::First;
        }
        EXPECT_EQ(Seen::First, expected) << threads << " threads";
    }
    EXPECT_EQ(expected, Repeat({1, 2, 3, 4, 5, 6, 10, 11, 12, 13, 14, 15, 16}, 3));
}

// ---- validation ----

TEST_F(WriteSharedTest, SharedWritersAreNotReportedAsRunningOneAfterTheOther)
{
    network.AddStation<SharedWriter<1>>();
    network.AddStation<SharedWriter<3>>();
    network.AddStation<FirstReader>();
    network.Tick(0.0);

    EXPECT_EQ(logs.Count(Rail::LogType::Validation), 0);
    for (const LogEntry& entry : logs.Entries())
    {
        EXPECT_EQ(entry.Message.find("both write"), std::string::npos) << entry.Message;
        EXPECT_EQ(entry.Message.find("writes it later"), std::string::npos) << entry.Message;
    }
}

TEST_F(WriteSharedTest, SharedAndPlainWritersAreReported)
{
    network.AddStation<SharedWriter<1>>();
    network.AddStation<PlainWriter<10>>();
    network.AddStation<FirstReader>();
    network.Tick(0.0);

    int reported = 0;
    for (const LogEntry& entry : logs.Entries())
    {
        reported += entry.Type == Rail::LogType::Info && entry.Message.find("both write") != std::string::npos;
    }
    EXPECT_EQ(reported, 1);
}

TEST_F(WriteSharedTest, SharedWriteSatisfiesAReader)
{
    network.AddStation<SharedWriter<1>>();
    network.AddStation<FirstReader>();
    network.Tick(0.0);

    EXPECT_EQ(logs.Count(Rail::LogType::Validation), 0);
}

TEST_F(WriteSharedTest, ReaderBeforeASharedWriterWarns)
{
    network.AddStation<FirstReader>();
    network.AddStation<SharedWriter<1>>();
    network.Tick(0.0);

    int warned = 0;
    for (const LogEntry& entry : logs.Entries())
    {
        warned += entry.Type == Rail::LogType::Warn && entry.Message.find("writes it later") != std::string::npos;
    }
    EXPECT_EQ(warned, 1);
}
