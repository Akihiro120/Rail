#include "Rail.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <typeindex>

using namespace RailTest;

// stations live in a named namespace so their names in messages are predictable
namespace DeclTest
{
    class PingWriter : public Rail::Station
    {
    public:
        using Writes = Rail::DepsList<Ping>;
    };

    class PongWriter : public Rail::Station
    {
    public:
        using Writes = Rail::DepsList<Pong>;
    };

    class PingReader : public Rail::Station
    {
    public:
        using Reads = Rail::DepsList<Ping>;
    };

    class PingPongReader : public Rail::Station
    {
    public:
        using Reads = Rail::DepsList<Ping, Pong>;
    };

    class PingSelfLoop : public Rail::Station
    {
    public:
        using Reads = Rail::DepsList<Ping>;
        using Writes = Rail::DepsList<Ping>;
    };

    class Undeclared : public Rail::Station
    {
    };

    class ThrowingPingWriter : public Rail::Station
    {
    public:
        using Writes = Rail::DepsList<Ping>;

        ThrowingPingWriter()
        {
            throw std::runtime_error("constructor failed");
        }
    };

    // ---- stations that break their declarations ----

    class ProducesUndeclared : public Rail::Station
    {
    public:
        using Writes = Rail::DepsList<Pong>;

        void OnTick(Rail::TickContext) override
        {
            Produce(Rail::CreateTicket(Ping{.x = 1}));
        }
    };

    class ProducesWithoutAnyDeclaration : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            Produce(Rail::CreateTicket(Ping{.x = 1}));
        }
    };

    class DispatchesUndeclared : public Rail::Station
    {
    public:
        using Reads = Rail::DepsList<Pong>;

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : Dispatch<Ping>())
            {
                (void)ping;
            }
        }
    };

    class ObservesUndeclared : public Rail::Station
    {
    public:
        using Reads = Rail::DepsList<Pong>;

        void OnTick(Rail::TickContext) override
        {
            for (const Ping* ping : Observe<Ping>())
            {
                (void)ping;
            }
        }
    };

    class ReadsButOnlyDeclaresWrites : public Rail::Station
    {
    public:
        using Writes = Rail::DepsList<Ping>;

        void OnTick(Rail::TickContext) override
        {
            for (auto ping : Dispatch<Ping>())
            {
                (void)ping;
            }
        }
    };

    class ProducesInAttachUndeclared : public Rail::Station
    {
    public:
        using Writes = Rail::DepsList<Pong>;

        void OnAttach() override
        {
            Produce(Rail::CreateTicket(Ping{.x = 1}));
        }
    };
}

namespace
{
    template <typename... Ts>
    concept ValidDepsList = requires { typename Rail::DepsList<Ts...>; };

    class DeclarationTest : public ::testing::Test
    {
    protected:
        template <typename... Stations>
        void Build()
        {
            network.CreateRailing(
                [](Rail::NetworkRailing& railing)
                {
                    (railing.AddStation<Stations>(), ...);
                }
            );
        }

        int Validations() const
        {
            return logs.Count(Rail::LogType::Validation);
        }

        bool AnyValidationContains(const std::string& text) const
        {
            for (const LogEntry& entry : logs.Entries())
            {
                if (entry.Type == Rail::LogType::Validation && entry.Message.find(text) != std::string::npos)
                {
                    return true;
                }
            }
            return false;
        }

        LogCapture logs;
        Rail::Network network;
    };

    // runs a single station for one tick; used inside death tests
    template <typename T>
    void RunStation()
    {
        // route log messages to stderr so the death test can match them
        Rail::Internal::SetLogCallback(
            [](Rail::LogType, const char* msg)
            {
                std::fprintf(stderr, "%s\n", msg);
            }
        );

        Rail::Network network;
        network.CreateRailing(
            [](Rail::NetworkRailing& railing)
            {
                railing.AddStation<T>();
            }
        );
        network.Tick(0.0);
    }
}

// ---- compile-time pieces ----

TEST(Declarations, ConceptsDetectReadsAndWritesIndependently)
{
    static_assert(Rail::DeclaresReads<DeclTest::PingReader>);
    static_assert(!Rail::DeclaresWrites<DeclTest::PingReader>);

    static_assert(!Rail::DeclaresReads<DeclTest::PingWriter>);
    static_assert(Rail::DeclaresWrites<DeclTest::PingWriter>);

    static_assert(Rail::DeclaresReads<DeclTest::PingSelfLoop>);
    static_assert(Rail::DeclaresWrites<DeclTest::PingSelfLoop>);

    static_assert(!Rail::DeclaresReads<DeclTest::Undeclared>);
    static_assert(!Rail::DeclaresWrites<DeclTest::Undeclared>);
}

TEST(Declarations, DepsListOnlyAcceptsEvents)
{
    static_assert(ValidDepsList<>);
    static_assert(ValidDepsList<Ping>);
    static_assert(ValidDepsList<Ping, Pong>);
    static_assert(!ValidDepsList<int>);
    static_assert(!ValidDepsList<Ping, int>);
}

TEST(Declarations, ToDeclaredListKeepsOrderTypesAndNames)
{
    auto list = Rail::ToDeclaredList(Rail::DepsList<Ping, Pong>{});

    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(list[0].TypeIndex, std::type_index(typeid(Ping)));
    EXPECT_EQ(list[0].EventName, "RailTest::Ping");
    EXPECT_EQ(list[1].TypeIndex, std::type_index(typeid(Pong)));
    EXPECT_EQ(list[1].EventName, "RailTest::Pong");
}

TEST(Declarations, ToDeclaredListOfEmptyListIsEmpty)
{
    EXPECT_TRUE(Rail::ToDeclaredList(Rail::DepsList<>{}).empty());
}

// ---- railing validation ----

TEST_F(DeclarationTest, ReadWithEarlierWriterPassesValidation)
{
    Build<DeclTest::PingWriter, DeclTest::PingReader>();
    EXPECT_EQ(Validations(), 0);
}

TEST_F(DeclarationTest, ReadWithoutAnyWriterFailsValidation)
{
    Build<DeclTest::PingReader>();

    EXPECT_EQ(Validations(), 1);
    EXPECT_TRUE(AnyValidationContains("DeclTest::PingReader"));
    EXPECT_TRUE(AnyValidationContains("RailTest::Ping"));
}

TEST_F(DeclarationTest, ReadWithOnlyALaterWriterFailsValidation)
{
    Build<DeclTest::PingReader, DeclTest::PingWriter>();
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, WriterOfADifferentEventDoesNotSatisfyRead)
{
    Build<DeclTest::PongWriter, DeclTest::PingReader>();
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, EachMissingReadIsReportedSeparately)
{
    Build<DeclTest::PingPongReader>();

    EXPECT_EQ(Validations(), 2);
    EXPECT_TRUE(AnyValidationContains("RailTest::Ping"));
    EXPECT_TRUE(AnyValidationContains("RailTest::Pong"));
}

TEST_F(DeclarationTest, OnlyTheMissingReadIsReported)
{
    Build<DeclTest::PingWriter, DeclTest::PingPongReader>();

    EXPECT_EQ(Validations(), 1);
    EXPECT_TRUE(AnyValidationContains("RailTest::Pong"));
}

TEST_F(DeclarationTest, WritesWithoutReadersPassValidation)
{
    Build<DeclTest::PingWriter, DeclTest::PongWriter>();
    EXPECT_EQ(Validations(), 0);
}

TEST_F(DeclarationTest, StationsWithoutDeclarationsPassValidation)
{
    Build<DeclTest::Undeclared>();
    EXPECT_EQ(Validations(), 0);
}

TEST_F(DeclarationTest, StationReadingItsOwnWriteNeedsAnEarlierWriter)
{
    // validation only looks at stations before this one, so reading your own write is flagged
    Build<DeclTest::PingSelfLoop>();
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, FailedStationDoesNotCountAsWriter)
{
    Build<DeclTest::ThrowingPingWriter, DeclTest::PingReader>();

    EXPECT_EQ(logs.Count(Rail::LogType::Error), 1);
    EXPECT_EQ(Validations(), 1);
}

TEST_F(DeclarationTest, WriterFromEarlierCreateRailingCallSatisfiesRead)
{
    Build<DeclTest::PingWriter>();
    Build<DeclTest::PingReader>();

    EXPECT_EQ(Validations(), 0);
}

// ---- strict Produce / Dispatch / Observe ----

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(DeclarationDeathTest, ProducingUndeclaredEventExits)
{
    EXPECT_EXIT(
        RunStation<DeclTest::ProducesUndeclared>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "DeclTest::ProducesUndeclared produces RailTest::Ping without declaring it in Writes"
    );
}

TEST(DeclarationDeathTest, ProducingWithoutAnyWritesDeclarationExits)
{
    EXPECT_EXIT(
        RunStation<DeclTest::ProducesWithoutAnyDeclaration>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "without declaring it in Writes"
    );
}

TEST(DeclarationDeathTest, ProducingUndeclaredEventInOnAttachExits)
{
    EXPECT_EXIT(
        RunStation<DeclTest::ProducesInAttachUndeclared>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "without declaring it in Writes"
    );
}

TEST(DeclarationDeathTest, DispatchingUndeclaredEventExits)
{
    EXPECT_EXIT(
        RunStation<DeclTest::DispatchesUndeclared>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "DeclTest::DispatchesUndeclared dispatched RailTest::Ping without declaring it in Reads"
    );
}

TEST(DeclarationDeathTest, ObservingUndeclaredEventExits)
{
    EXPECT_EXIT(
        RunStation<DeclTest::ObservesUndeclared>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "DeclTest::ObservesUndeclared observes RailTest::Ping without declaring it in Reads"
    );
}

TEST(DeclarationDeathTest, WritesDeclarationDoesNotAllowReading)
{
    EXPECT_EXIT(
        RunStation<DeclTest::ReadsButOnlyDeclaresWrites>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "without declaring it in Reads"
    );
}

#endif
