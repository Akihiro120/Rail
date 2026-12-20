// Tests for the shorter ways of writing things: events that don't inherit Rail::Event, ports used directly in a
// range-for, listeners whose event type comes from the lambda, and AddStation returning the station.

#include "Rail.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

using namespace RailTest;

namespace SyntaxCheck
{
    // events with no base class
    struct Plain
    {
        int x = 0;
    };

    struct MoveOnlyPlain
    {
        std::unique_ptr<int> Value;
    };

    // a read-only event: it can be written and read, never modified
    struct Frame
    {
        RAIL_READ_ONLY();
        int Number = 0;
    };

    struct Seen
    {
        inline static std::vector<std::string> Calls;
    };

    class FrameWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            m_Out.Emit({.Number = static_cast<int>(tick.Number)});
        }

    private:
        RAIL_WRITE(m_Out, Frame);
    };

    class FrameSharedWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit({.Number = 100});
        }

    private:
        RAIL_WRITE_SHARED(m_Out, Frame);
    };

    class FrameReader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (const Frame& frame : m_In)
            {
                Seen::Calls.push_back("frame " + std::to_string(frame.Number));
            }
        }

    private:
        RAIL_READ(m_In, Frame);
    };

    // writes Plain{1}..Plain{4}, a deferred Plain{10}, and a shared Plain{20}
    class PlainWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (int i = 1; i <= 4; ++i)
            {
                m_Out.Emit({.x = i});
            }
            m_Next.Emit({.x = 10});
        }

    private:
        RAIL_WRITE(m_Out, Plain);
        RAIL_WRITE_DEFER(m_Next, Plain);
    };

    class PlainSharedWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit({.x = 20});
        }

    private:
        RAIL_WRITE_SHARED(m_Out, Plain);
    };

    // loops over its modify port directly: doubles every event and handles the 4
    class RangeModifier : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (auto event : m_In)
            {
                event.Mutable().x *= 2;
                if (event->x == 8)
                {
                    event.Handle();
                }
            }
        }

    private:
        RAIL_MODIFY(m_In, Plain);
    };

    // loops over its read port directly, and checks it matches Observe
    class RangeReader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            std::vector<int> direct;
            for (const Plain& event : m_In)
            {
                direct.push_back(event.x);
            }

            std::vector<int> observed;
            for (const Plain& event : m_In.Observe())
            {
                observed.push_back(event.x);
            }

            EXPECT_EQ(direct, observed);
            for (int x : direct)
            {
                Seen::Calls.push_back("read " + std::to_string(x));
            }
        }

    private:
        RAIL_READ(m_In, Plain);
    };

    // works with the standard ranges library too
    class RangesReader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            auto big = m_In | std::views::filter([](const Plain& event) { return event.x > 4; });
            for (const Plain& event : big)
            {
                Seen::Calls.push_back("big " + std::to_string(event.x));
            }
        }

    private:
        RAIL_READ(m_In, Plain);
    };

    class MoveOnlyWriter : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Out.Emit({.Value = std::make_unique<int>(5)});
        }

    private:
        RAIL_WRITE(m_Out, MoveOnlyPlain);
    };

    class MoveOnlyReader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (const MoveOnlyPlain& event : m_In)
            {
                Seen::Calls.push_back("value " + std::to_string(*event.Value));
            }
        }

    private:
        RAIL_READ(m_In, MoveOnlyPlain);
    };

    class Counter : public Rail::Station
    {
    public:
        explicit Counter(int start) : Count(start)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            Count++;
        }

        int Count;
    };

    class ThrowsInAttach : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            throw std::runtime_error("attach failed");
        }
    };

    class ThrowsInConstructor : public Rail::Station
    {
    public:
        ThrowsInConstructor()
        {
            throw std::runtime_error("constructor failed");
        }
    };

    void RecordPlain(Rail::Network&, const Plain& event)
    {
        Seen::Calls.push_back("function " + std::to_string(event.x));
    }

    template <typename T>
    concept CanListen = requires(Rail::Network& network, T fn) { network.AddListener(fn); };

    class SyntaxTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Calls.clear();
        }

        LogCapture logs;
        Rail::Network network;
    };
}

using namespace SyntaxCheck;

// ---- events without a base class ----

TEST(Events, AnyMovableClassIsAnEvent)
{
    static_assert(Rail::Concept::IsEvent<Plain>);
    static_assert(Rail::Concept::IsEvent<MoveOnlyPlain>);
    static_assert(Rail::Concept::IsEvent<Ping>); // inheriting Rail::Event still works

    static_assert(!Rail::Concept::IsEvent<int>);
    static_assert(!Rail::Concept::IsEvent<Plain*>);
    static_assert(!Rail::Concept::IsEvent<const Plain>);
    static_assert(!Rail::Concept::IsEvent<Plain&>);
}

TEST_F(SyntaxTest, PlainEventsWorkWithEveryPort)
{
    network.AddStation<PlainWriter>();
    network.AddStation<PlainSharedWriter>();
    network.AddStation<RangeModifier>();
    network.AddStation<RangeReader>();

    network.Tick(0.0);
    network.Tick(0.0);

    // second tick: the deferred 10 arrives first, then 1..4 and the shared 20, all doubled, and the 8 handled
    EXPECT_EQ(
        Seen::Calls,
        (std::vector<std::string>{"read 2", "read 4", "read 6", "read 40", "read 20", "read 2", "read 4", "read 6",
                                  "read 40"})
    );
}

TEST_F(SyntaxTest, MoveOnlyPlainEventsWork)
{
    network.AddStation<MoveOnlyWriter>();
    network.AddStation<MoveOnlyReader>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"value 5"}));
}

TEST_F(SyntaxTest, ReadOnlyEventsAreWrittenAndRead)
{
    network.AddStation<FrameWriter>();
    network.AddStation<FrameSharedWriter>();
    network.AddStation<FrameReader>();
    network.AddListener([](Rail::Network&, const Frame& frame) { Seen::Calls.push_back("listen " + std::to_string(frame.Number)); });

    network.Tick(0.0);
    network.Tick(0.0);
    EXPECT_EQ(
        Seen::Calls,
        (std::vector<std::string>{"frame 0", "frame 100", "listen 0", "listen 100", "frame 1", "frame 100", "listen 1",
                                  "listen 100"})
    );
}

// ---- ports in a range-for ----

TEST(Ranges, PortsAreRanges)
{
    static_assert(std::ranges::forward_range<const Rail::Read<Plain>&>);
    static_assert(std::ranges::forward_range<Rail::Modify<Plain>&>);
    static_assert(std::is_same_v<std::ranges::range_reference_t<const Rail::Read<Plain>&>, const Plain&>);
    static_assert(std::is_same_v<std::ranges::range_reference_t<Rail::Modify<Plain>&>, Rail::EventRef<Plain>>);
}

TEST_F(SyntaxTest, ReadPortsWorkWithTheRangesLibrary)
{
    network.AddStation<PlainWriter>();
    network.AddStation<RangesReader>();

    network.Tick(0.0);
    EXPECT_TRUE(Seen::Calls.empty());

    // only the deferred 10 is over 4
    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"big 10"}));
}

// ---- listeners without the event type ----

TEST_F(SyntaxTest, ListenerTypeComesFromTheLambda)
{
    network.AddStation<PlainSharedWriter>();
    network.AddListener([](Rail::Network&, const Plain& event) { Seen::Calls.push_back("lambda " + std::to_string(event.x)); });

    int count = 0;
    network.AddListener([count](Rail::Network&, const Plain&) mutable { Seen::Calls.push_back("mutable " + std::to_string(++count)); });
    network.AddListener(RecordPlain);
    network.AddListener(&RecordPlain);

    network.Tick(0.0);
    EXPECT_EQ(
        Seen::Calls, (std::vector<std::string>{"lambda 20", "mutable 1", "function 20", "function 20"})
    );
}

TEST(Listeners, GenericLambdasNeedTheTypeWritten)
{
    auto generic = [](Rail::Network&, const auto&) {};
    auto typed = [](Rail::Network&, const Plain&) {};

    static_assert(!CanListen<decltype(generic)>);
    static_assert(CanListen<decltype(typed)>);
}

// ---- AddStation returns the station ----

TEST_F(SyntaxTest, AddStationReturnsTheStation)
{
    Counter* counter = network.AddStation<Counter>(5);
    ASSERT_NE(counter, nullptr);

    network.Tick(0.0);
    network.Tick(0.0);
    EXPECT_EQ(counter->Count, 7);

    network.RemoveStation(counter);
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);
}

TEST_F(SyntaxTest, AddStationReturnsNullWhenTheStationFails)
{
    EXPECT_EQ(network.AddStation<ThrowsInAttach>(), nullptr);
    EXPECT_EQ(network.AddStation<ThrowsInConstructor>(), nullptr);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 2);
}
