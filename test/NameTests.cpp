#include "Rail.h"
#include "Rail/Details/TypeName.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

using namespace RailTest;

// stations in a named namespace, so their type names are predictable across compilers
namespace NameTestStations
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
            Names::OnAttach.emplace_back(Self.Name());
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
    static_assert(Rail::Detail::TypeName<NameTestStations::Alpha>() == "NameTestStations::Alpha");
}

TEST(TypeName, TemplateArgumentsAreKept)
{
    static_assert(Rail::Detail::TypeName<NameTestStations::Numbered<1>>() == "NameTestStations::Numbered<1>");
    static_assert(Rail::Detail::TypeName<NameTestStations::Numbered<1>>() !=
                  Rail::Detail::TypeName<NameTestStations::Numbered<2>>());
}

// ---- Station::Name ----

class StationNameTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        NameTestStations::Names::OnAttach.clear();
    }

    template <typename T, typename... Args>
    void Add(Args&&... args)
    {
        network.AddStation<T>(std::forward<Args>(args)...);
    }

    LogCapture logs;
    Rail::Network network;
};

TEST_F(StationNameTest, NameIsEmptyBeforeBeingAdded)
{
    NameTestStations::Alpha station;
    EXPECT_TRUE(station.Self.Name().empty());
}

TEST_F(StationNameTest, NameIsTheTypeNameDuringOnAttach)
{
    Add<NameTestStations::NameInAttach>();

    EXPECT_EQ(NameTestStations::Names::OnAttach, (std::vector<std::string>{"NameTestStations::NameInAttach"}));
}

TEST_F(StationNameTest, NameWorksForStationsWithConstructorArguments)
{
    // the name comes from the type, not from how it was constructed
    static_assert(Rail::Detail::TypeName<NameTestStations::Parameterized>() == "NameTestStations::Parameterized");
    Add<NameTestStations::Parameterized>(5);
    EXPECT_EQ(logs.Count(Rail::LogType::Error), 0);
}

TEST_F(StationNameTest, DifferentStationTypesHaveDifferentNames)
{
    static_assert(Rail::Detail::TypeName<NameTestStations::Alpha>() !=
                  Rail::Detail::TypeName<NameTestStations::Beta>());
}
