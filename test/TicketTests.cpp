#include "Rail.h"
#include "Rail/Details/TypeName.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

using namespace RailTest;

// stations in a named namespace, so their type names are predictable across compilers
namespace TicketTestStations
{
    struct Names
    {
        inline static std::vector<std::string> OnAttach;
    };

    class Alpha : public Rail::Station
    {
    };

    class Beta : public Rail::Station
    {
    };

    class NameInAttach : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            Names::OnAttach.emplace_back(GetName());
        }
    };

    class Parameterized : public Rail::Station
    {
    public:
        explicit Parameterized(int)
        {
        }
    };

    template <int N>
    class Numbered : public Rail::Station
    {
    };
}

namespace
{
    template <typename T>
    concept CanCreateTicket = requires(T value) { Rail::CreateTicket(value); };
}

// ---- Ticket / CreateTicket ----

TEST(Ticket, DefaultMetadata)
{
    Rail::Ticket<Ping> ticket{.Data = Ping{.x = 1}};

    EXPECT_TRUE(ticket.Sender.empty());
    EXPECT_EQ(ticket.Tick, 0u);
    EXPECT_EQ(ticket.Priority, Rail::TicketPriority::Standard);
}

TEST(Ticket, CreateTicketDefaultsToStandardPriority)
{
    auto ticket = Rail::CreateTicket(Ping{.x = 1});

    EXPECT_EQ(ticket.Priority, Rail::TicketPriority::Standard);
    EXPECT_TRUE(ticket.Sender.empty());
    EXPECT_EQ(ticket.Tick, 0u);
}

TEST(Ticket, CreateTicketSetsPriority)
{
    EXPECT_EQ(Rail::CreateTicket(Ping{}, Rail::TicketPriority::Low).Priority, Rail::TicketPriority::Low);
    EXPECT_EQ(Rail::CreateTicket(Ping{}, Rail::TicketPriority::Standard).Priority, Rail::TicketPriority::Standard);
    EXPECT_EQ(Rail::CreateTicket(Ping{}, Rail::TicketPriority::Express).Priority, Rail::TicketPriority::Express);
}

TEST(Ticket, PriorityDoesNotAffectData)
{
    auto ticket = Rail::CreateTicket(Ping{.x = 9}, Rail::TicketPriority::Express);
    EXPECT_EQ(ticket.Data.x, 9);
}

TEST(Ticket, CreateTicketSupportsMoveOnlyEvents)
{
    auto ticket = Rail::CreateTicket(MoveOnlyEvent{.value = std::make_unique<int>(3)});

    ASSERT_NE(ticket.Data.value, nullptr);
    EXPECT_EQ(*ticket.Data.value, 3);
}

TEST(Ticket, CreateTicketDoesNotCopyRvalueEvents)
{
    CountingEvent::Reset();

    auto ticket = Rail::CreateTicket(CountingEvent(1), Rail::TicketPriority::Express);

    EXPECT_EQ(CountingEvent::s_Copies, 0);
    EXPECT_EQ(ticket.Data.value, 1);
}

TEST(Ticket, CreateTicketRequiresAnEvent)
{
    static_assert(CanCreateTicket<Ping>);
    static_assert(!CanCreateTicket<int>);
    static_assert(!CanCreateTicket<std::string>);
}

TEST(Ticket, PriorityLevelsAreOrdered)
{
    static_assert(Rail::TicketPriority::Low < Rail::TicketPriority::Standard);
    static_assert(Rail::TicketPriority::Standard < Rail::TicketPriority::Express);
}

// ---- Detail::TypeName ----

TEST(TypeName, FundamentalTypes)
{
    static_assert(Rail::Detail::TypeName<int>() == "int");
    static_assert(Rail::Detail::TypeName<double>() == "double");
}

TEST(TypeName, ClassAndStructNamesAreQualifiedWithoutTag)
{
    // Ping is a struct, Alpha is a class: neither keeps its "struct "/"class " prefix
    static_assert(Rail::Detail::TypeName<Ping>() == "RailTest::Ping");
    static_assert(Rail::Detail::TypeName<TicketTestStations::Alpha>() == "TicketTestStations::Alpha");
}

TEST(TypeName, TemplateArgumentsAreKept)
{
    static_assert(Rail::Detail::TypeName<TicketTestStations::Numbered<1>>() == "TicketTestStations::Numbered<1>");
    static_assert(Rail::Detail::TypeName<TicketTestStations::Numbered<1>>() !=
                  Rail::Detail::TypeName<TicketTestStations::Numbered<2>>());
}

// ---- Station::GetName ----

class StationNameTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        TicketTestStations::Names::OnAttach.clear();
    }

    template <typename T, typename... Args>
    void Add(Args&&... args)
    {
        network.CreateRailing(
            [&](Rail::NetworkRailing& railing)
            {
                railing.AddStation<T>(std::forward<Args>(args)...);
            }
        );
    }

    LogCapture logs;
    Rail::Network network;
};

TEST_F(StationNameTest, NameIsEmptyBeforeBeingAdded)
{
    TicketTestStations::Alpha station;
    EXPECT_TRUE(station.GetName().empty());
}

TEST_F(StationNameTest, NameIsTheTypeNameDuringOnAttach)
{
    Add<TicketTestStations::NameInAttach>();

    EXPECT_EQ(TicketTestStations::Names::OnAttach, (std::vector<std::string>{"TicketTestStations::NameInAttach"}));
}

TEST_F(StationNameTest, NameWorksForStationsWithConstructorArguments)
{
    // the name comes from the type, not from how it was constructed
    static_assert(Rail::Detail::TypeName<TicketTestStations::Parameterized>() == "TicketTestStations::Parameterized");
    Add<TicketTestStations::Parameterized>(5);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 0);
}

TEST_F(StationNameTest, DifferentStationTypesHaveDifferentNames)
{
    static_assert(Rail::Detail::TypeName<TicketTestStations::Alpha>() !=
                  Rail::Detail::TypeName<TicketTestStations::Beta>());
}

// ---- EventStore tick ----

TEST(EventStoreTick, StartsAtZero)
{
    Rail::EventStore store;
    EXPECT_EQ(store.GetTick(), 0u);
}

TEST(EventStoreTick, SetTickIsReturnedByGetTick)
{
    Rail::EventStore store;

    store.SetTick(5);
    EXPECT_EQ(store.GetTick(), 5u);

    store.SetTick(0);
    EXPECT_EQ(store.GetTick(), 0u);
}

TEST(EventStoreTick, ClearAndCommitDoNotChangeTick)
{
    Rail::EventStore store;
    store.SetTick(3);

    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();
    store.ClearStaged();
    store.Clear();

    EXPECT_EQ(store.GetTick(), 3u);
}
