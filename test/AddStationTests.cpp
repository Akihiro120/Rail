#include "Rail.h"
#include "TestHelpers.h"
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
        inline static std::vector<std::string> Calls;
        inline static std::vector<int> Values;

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
        Rail::Output<Ping> m_PingOut{this};

        explicit AttachUsesArgStation(int value) : m_Value(value)
        {
        }

        void OnAttach() override
        {
            Observed::Values.push_back(m_Value);
            m_PingOut.Produce(Rail::CreateTicket(Ping{.x = m_Value}));
        }

    private:
        int m_Value;
    };

    class PingReader : public Rail::Station
    {
    public:
        Rail::Input<Ping> m_PingIn{this};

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
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ValueStation>(42);
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{42}));
}

TEST_F(AddStationTest, MultipleArgumentsArePassedInOrder)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ConfiguredStation>(std::string("hello"), 3, true);
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"hello", "hello", "hello"}));
}

TEST_F(AddStationTest, ArgumentsCanComeFromOutsideTheRailingLambda)
{
    const std::string name = "captured";
    const int repeat = 2;

    network.CreateRailing(
        [&](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ConfiguredStation>(name, repeat, true);
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::Calls, (std::vector<std::string>{"captured", "captured"}));
}

TEST_F(AddStationTest, LvalueReferenceArgumentIsNotCopied)
{
    int external = 10;

    network.CreateRailing(
        [&](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ReferenceStation>(external);
        }
    );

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

    network.CreateRailing(
        [&](Rail::NetworkRailing& railing)
        {
            railing.AddStation<OwningStation>(std::move(resource));
        }
    );

    EXPECT_EQ(resource, nullptr);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{5}));
}

TEST_F(AddStationTest, RvalueArgumentIsForwardedWithoutCopying)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<CountingStation>(CountingEvent(1));
        }
    );

    EXPECT_EQ(CountingEvent::s_Copies, 0);
    EXPECT_GT(CountingEvent::s_Moves, 0);
}

TEST_F(AddStationTest, LvalueArgumentIsCopiedOnlyOnce)
{
    CountingEvent value(1);

    network.CreateRailing(
        [&](Rail::NetworkRailing& railing)
        {
            railing.AddStation<CountingStation>(value);
        }
    );

    // one copy into the by-value constructor parameter; AddStation itself adds none
    EXPECT_EQ(CountingEvent::s_Copies, 1);
}

TEST_F(AddStationTest, ArgumentsAreAvailableInOnAttach)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<AttachUsesArgStation>(9);
            railing.AddStation<PingReader>();
        }
    );

    // OnAttach ran with the constructor argument
    EXPECT_EQ(Observed::Values, (std::vector<int>{9}));

    // and the event it produced from that argument reaches later stations
    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{9, 9}));
}

TEST_F(AddStationTest, DuplicateStationWithDifferentArgumentsIsIgnored)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ValueStation>(1);
            railing.AddStation<ValueStation>(2);
        }
    );

    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 1);

    // only the first instance exists, with its own argument
    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{1}));
}

TEST_F(AddStationTest, RejectedDuplicateDoesNotConsumeMovedArgument)
{
    auto first = std::make_unique<int>(1);
    auto second = std::make_unique<int>(2);

    network.CreateRailing(
        [&](Rail::NetworkRailing& railing)
        {
            railing.AddStation<OwningStation>(std::move(first));
            railing.AddStation<OwningStation>(std::move(second));
        }
    );

    // the duplicate is never constructed, so its argument is left untouched
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(*second, 2);
}

TEST_F(AddStationTest, ConstructorRejectingArgumentIsNotAdded)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ValidatingStation>(-1);
            railing.AddStation<ValueStation>(3);
        }
    );

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);

    // the rejected station is not added, and later stations are unaffected
    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{3}));
}

TEST_F(AddStationTest, StationCanBeAddedAgainAfterConstructorRejectedArgument)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<ValidatingStation>(-1);
            railing.AddStation<ValidatingStation>(4);
        }
    );

    // the failed attempt did not mark the type as already added
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{4}));
}

TEST_F(AddStationTest, DefaultArgumentIsUsedWhenNoneIsGiven)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<DefaultArgStation>();
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{7}));
}

TEST_F(AddStationTest, ExplicitArgumentOverridesDefault)
{
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<DefaultArgStation>(8);
        }
    );

    network.Tick(0.0);
    EXPECT_EQ(Observed::Values, (std::vector<int>{8}));
}
