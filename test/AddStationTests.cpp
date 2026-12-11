#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace RailTest;

namespace
{
    // shared state the test stations write to, reset before every test
    struct Observed
    {
        inline static Recorder<std::string> Calls;
        inline static Recorder<int> Values;

        static void Reset()
        {
            Calls.clear();
            Values.clear();
        }
    };

    class AddStationTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Observed::Reset();
            CountingEvent::Reset();
        }

        LogCapture logs;
        Rail::Network network;
    };

    // takes a single value and reports it every tick
    class ValueStation : public Rail::Station
    {
    public:
        explicit ValueStation(int value) : m_Value(value)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            Observed::Values.push_back(m_Value);
        }

    private:
        int m_Value;
    };

    // takes several arguments of different types
    class ConfiguredStation : public Rail::Station
    {
    public:
        ConfiguredStation(std::string name, int repeat, bool enabled)
            : m_Name(std::move(name)), m_Repeat(repeat), m_Enabled(enabled)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            if (!m_Enabled)
            {
                return;
            }

            for (int i = 0; i < m_Repeat; ++i)
            {
                Observed::Calls.push_back(m_Name);
            }
        }

    private:
        std::string m_Name;
        int m_Repeat;
        bool m_Enabled;
    };

    // holds a reference to data owned outside of Rail
    class ReferenceStation : public Rail::Station
    {
    public:
        explicit ReferenceStation(int& external) : m_External(external)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            Observed::Values.push_back(m_External);
            m_External += 1;
        }

    private:
        int& m_External;
    };

    // takes ownership of a move-only resource
    class OwningStation : public Rail::Station
    {
    public:
        explicit OwningStation(std::unique_ptr<int> resource) : m_Resource(std::move(resource))
        {
        }

        void OnTick(Rail::TickContext) override
        {
            Observed::Values.push_back(*m_Resource);
        }

    private:
        std::unique_ptr<int> m_Resource;
    };

    // stores a copy-counting value, to check how arguments are passed through
    class CountingStation : public Rail::Station
    {
    public:
        explicit CountingStation(CountingEvent value) : m_Value(std::move(value))
        {
        }

    private:
        CountingEvent m_Value;
    };

    // uses its constructor argument during OnAttach
    class AttachUsesArgStation : public Rail::Station
    {
    public:
        Rail::Write<Ping> m_PingOut{this};

        explicit AttachUsesArgStation(int value) : m_Value(value)
        {
        }

        void OnAttach() override
        {
            Observed::Values.push_back(m_Value);
            m_PingOut.Emit(Ping{.x = m_Value});
        }

    private:
        int m_Value;
    };

    class PingReader : public Rail::Station
    {
    public:
        Rail::Modify<Ping> m_PingIn{this};

        void OnTick(Rail::TickContext) override
        {
            for (const auto& ping : m_PingIn.Dispatch())
            {
                Observed::Values.push_back(ping->x);
            }
        }
    };

    // the constructor rejects invalid arguments
    class ValidatingStation : public Rail::Station
    {
    public:
        explicit ValidatingStation(int value) : m_Value(value)
        {
            if (value < 0)
            {
                throw std::invalid_argument("value must not be negative");
            }
        }

        void OnTick(Rail::TickContext) override
        {
            Observed::Values.push_back(m_Value);
        }

    private:
        int m_Value;
    };

    // has a default argument, so it can be added with or without one
    class DefaultArgStation : public Rail::Station
    {
    public:
        explicit DefaultArgStation(int value = 7) : m_Value(value)
        {
        }

        void OnTick(Rail::TickContext) override
        {
            Observed::Values.push_back(m_Value);
        }

    private:
        int m_Value;
    };
}

TEST_F(AddStationTest, SingleArgumentIsPassedToConstructor)
{
    network.AddStation<ValueStation>(42);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{42}));
}

TEST_F(AddStationTest, MultipleArgumentsArePassedInOrder)
{
    network.AddStation<ConfiguredStation>(std::string("hello"), 3, true);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"hello", "hello", "hello"}));
}

TEST_F(AddStationTest, ArgumentsCanComeFromOutsideTheRailingLambda)
{
    const std::string name = "captured";
    const int repeat = 2;

    network.AddStation<ConfiguredStation>(name, repeat, true);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"captured", "captured"}));
}

TEST_F(AddStationTest, LvalueReferenceArgumentIsNotCopied)
{
    int external = 10;

    network.AddStation<ReferenceStation>(external);

    // the station sees changes made outside of Rail...
    external = 20;
    network.Tick(0.0);

    // ...and its changes are visible outside of Rail
    EXPECT_EQ(Observed::Values, (std::vector<int>{20}));
    EXPECT_EQ(external, 21);
}

TEST_F(AddStationTest, MoveOnlyArgumentIsMovedIn)
{
    auto resource = std::make_unique<int>(5);

    network.AddStation<OwningStation>(std::move(resource));

    EXPECT_EQ(resource, nullptr);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{5}));
}

TEST_F(AddStationTest, RvalueArgumentIsForwardedWithoutCopying)
{
    network.AddStation<CountingStation>(CountingEvent(1));

    EXPECT_EQ(CountingEvent::s_Copies, 0);
    EXPECT_GT(CountingEvent::s_Moves, 0);
}

TEST_F(AddStationTest, LvalueArgumentIsCopiedOnlyOnce)
{
    CountingEvent value(1);

    network.AddStation<CountingStation>(value);

    // one copy into the by-value constructor parameter; AddStation itself adds none
    EXPECT_EQ(CountingEvent::s_Copies, 1);
}

TEST_F(AddStationTest, ArgumentsAreAvailableInOnAttach)
{
    network.AddStation<AttachUsesArgStation>(9);
    network.AddStation<PingReader>();

    // OnAttach ran with the constructor argument
    EXPECT_EQ(Observed::Values, (std::vector<int>{9}));

    // and the event it produced from that argument reaches later stations
    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{9, 9}));
}

TEST_F(AddStationTest, DuplicateStationsKeepTheirOwnArguments)
{
    network.AddStation<ValueStation>(1);
    network.AddStation<ValueStation>(2);

    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);

    // both instances exist, each with its own argument; they share nothing, so they may run in either order
    network.Tick(0.0);
    std::vector<int> values(Observed::Values.begin(), Observed::Values.end());
    std::ranges::sort(values);
    EXPECT_EQ(values, (std::vector<int>{1, 2}));
}

TEST_F(AddStationTest, ConstructorRejectingArgumentIsNotAdded)
{
    network.AddStation<ValidatingStation>(-1);
    network.AddStation<ValueStation>(3);

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);

    // the rejected station is not added, and later stations are unaffected
    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{3}));
}

TEST_F(AddStationTest, StationCanBeAddedAgainAfterConstructorRejectedArgument)
{
    network.AddStation<ValidatingStation>(-1);
    network.AddStation<ValidatingStation>(4);

    // the failed attempt did not mark the type as already added
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{4}));
}

TEST_F(AddStationTest, DefaultArgumentIsUsedWhenNoneIsGiven)
{
    network.AddStation<DefaultArgStation>();

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{7}));
}

TEST_F(AddStationTest, ExplicitArgumentOverridesDefault)
{
    network.AddStation<DefaultArgStation>(8);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{8}));
}
