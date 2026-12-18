// Tests for logging: a level for your messages, a switch per type for Rail's own, where each message came from, both kinds of
// callback, and the console format.

#include "Rail.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
#include <format>
#include <gtest/gtest.h>
#include <regex>
#include <stdexcept>
#include <string>
#include <vector>

using namespace RailTest;

namespace LogTest
{
    // counts how often it's formatted, to check filtered messages are never formatted
    struct Counted
    {
        inline static int Formatted = 0;
    };

    struct Seen
    {
        inline static std::vector<LogEntry> Entries;
        inline static std::vector<std::string> Plain;
    };

    void Record(const Rail::LogMessage& message)
    {
        Seen::Entries.push_back(LogEntry{message.Type, std::string(message.Text), message.Source});
    }

    // a reader added before its writer, which Rail warns about, and two writers of one type, which it hints about
    class Reader : public Rail::Station
    {
        RAIL_READ(m_In, Ping);
    };

    class Writer : public Rail::Station
    {
        RAIL_WRITE(m_Out, Ping);
    };

    // reads a type nothing writes, which Rail reports as a validation error
    class Orphan : public Rail::Station
    {
        RAIL_READ(m_In, Pong);
    };

    class Thrower : public Rail::Station
    {
        void OnTick(Rail::TickContext) override
        {
            throw std::runtime_error("out of ammo");
        }
    };

    // each test starts and ends with the default levels and no callback
    class LoggingTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Reset();
            Rail::Internal::SetLogCallback(&Record);
        }

        void TearDown() override
        {
            Reset();
        }

        static void Reset()
        {
            Rail::Internal::SetLogCallback(nullptr);
            Rail::SetLogLevel(Rail::LogType::Log);
            Rail::ResetRailLogs();
            Seen::Entries.clear();
            Seen::Plain.clear();
            Counted::Formatted = 0;
        }

        static int Count(Rail::LogSource source, Rail::LogType type)
        {
            int count = 0;
            for (const LogEntry& entry : Seen::Entries)
            {
                count += entry.Source == source && entry.Type == type;
            }
            return count;
        }

        static bool AnyContains(const std::string& text)
        {
            for (const LogEntry& entry : Seen::Entries)
            {
                if (entry.Message.find(text) != std::string::npos)
                {
                    return true;
                }
            }
            return false;
        }
    };
}

template <>
struct std::formatter<LogTest::Counted> : std::formatter<int>
{
    auto format(const LogTest::Counted&, std::format_context& context) const
    {
        LogTest::Counted::Formatted++;
        return std::formatter<int>::format(0, context);
    }
};

using namespace LogTest;

// ---- levels ----

// a network that makes Rail say something of every kind: details, hints, a warning, a validation error and an error
void RunNoisyNetwork()
{
    Rail::Network network;
    network.AddStation<Reader>();  // added before its writers: a warning
    network.AddStation<Writer>();
    network.AddStation<Writer>();  // a second writer of the same type: a hint
    network.AddStation<Orphan>();  // reads what nothing writes: a validation error
    network.AddStation<Thrower>(); // throws: an error
    network.Tick(0.0);
}

TEST_F(LoggingTest, RailShowsOnlyItsErrorsByDefault)
{
    RunNoisyNetwork();

    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Validation), 1);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Error), 1);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Warn), 0);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Info), 0);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Log), 0);

    EXPECT_TRUE(Rail::IsRailLogEnabled(Rail::LogType::Error));
    EXPECT_FALSE(Rail::IsRailLogEnabled(Rail::LogType::Warn));
}

TEST_F(LoggingTest, EachTypeOfRailMessageCanBeTurnedOn)
{
    Rail::EnableRailLogs(Rail::LogType::Warn);
    RunNoisyNetwork();
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Warn), 2);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Info), 0);

    // several at once, without the types in between
    Seen::Entries.clear();
    Rail::ResetRailLogs();
    Rail::EnableRailLogs(Rail::LogType::Log, Rail::LogType::Info);
    RunNoisyNetwork();
    EXPECT_TRUE(AnyContains("both write"));
    EXPECT_GT(Count(Rail::LogSource::Rail, Rail::LogType::Log), 0);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Warn), 0);
}

TEST_F(LoggingTest, EachTypeOfRailMessageCanBeTurnedOff)
{
    Rail::DisableRailLogs(Rail::LogType::Validation, Rail::LogType::Error);
    RunNoisyNetwork();

    EXPECT_TRUE(Seen::Entries.empty());
}

TEST_F(LoggingTest, RailMessagesCanBeSetExactly)
{
    Rail::SetRailLogs({Rail::LogType::Warn, Rail::LogType::Error});
    RunNoisyNetwork();
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Warn), 2);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Error), 1);
    EXPECT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Validation), 0);

    // everything, then back to the default
    Rail::EnableAllRailLogs();
    for (Rail::LogType type : {Rail::LogType::Log, Rail::LogType::Info, Rail::LogType::Warn, Rail::LogType::Validation,
                               Rail::LogType::Error, Rail::LogType::Fatal})
    {
        EXPECT_TRUE(Rail::IsRailLogEnabled(type));
    }

    Rail::ResetRailLogs();
    EXPECT_TRUE(Rail::IsRailLogEnabled(Rail::LogType::Validation));
    EXPECT_FALSE(Rail::IsRailLogEnabled(Rail::LogType::Warn));
}

TEST_F(LoggingTest, YourMessagesAreAllShownByDefault)
{
    RAIL_LOG("a");
    RAIL_INFO("b");
    RAIL_WARN("c");
    RAIL_ERROR("d");

    ASSERT_EQ(Seen::Entries.size(), 4u);
    for (const LogEntry& entry : Seen::Entries)
    {
        EXPECT_EQ(entry.Source, Rail::LogSource::App);
    }
}

TEST_F(LoggingTest, YourLevelFiltersOnlyYourMessages)
{
    Rail::SetLogLevel(Rail::LogType::Warn);
    Rail::EnableAllRailLogs();

    RAIL_LOG("dropped");
    RAIL_INFO("dropped");
    RAIL_WARN("kept");
    {
        Rail::Network network; // Rail's own messages still come through
    }

    EXPECT_FALSE(AnyContains("dropped"));
    EXPECT_TRUE(AnyContains("kept"));
    EXPECT_GT(Count(Rail::LogSource::Rail, Rail::LogType::Info), 0);
}

TEST_F(LoggingTest, LevelsAreOrderedBySeverity)
{
    using enum Rail::LogType;
    static_assert(Log < Info && Info < Warn && Warn < Validation && Validation < Error && Error < Fatal);

    Rail::SetLogLevel(Error);
    RAIL_VALIDATION("dropped");
    RAIL_ERROR("kept");
    RAIL_FATAL("kept too");

    EXPECT_EQ(Seen::Entries.size(), 2u);
}

TEST_F(LoggingTest, FilteredMessagesAreNeverFormatted)
{
    Rail::SetLogLevel(Rail::LogType::Warn);
    RAIL_INFO("{}", Counted{});
    EXPECT_EQ(Counted::Formatted, 0);

    RAIL_WARN("{}", Counted{});
    EXPECT_EQ(Counted::Formatted, 1);
}

// ---- what the messages say ----

TEST_F(LoggingTest, AStationThatThrowsIsNamed)
{
    {
        Rail::Network network;
        network.AddStation<Thrower>();
        network.Tick(0.0);
    }

    ASSERT_EQ(Count(Rail::LogSource::Rail, Rail::LogType::Error), 1);
    EXPECT_TRUE(AnyContains("LogTest::Thrower threw and was deactivated: out of ammo"));
}

// ---- callbacks ----

TEST_F(LoggingTest, AnOldStyleCallbackGetsTheFilteredMessages)
{
    Rail::Internal::SetLogCallback(
        [](Rail::LogType, const char* message)
        {
            Seen::Plain.push_back(message);
        }
    );
    Rail::SetLogLevel(Rail::LogType::Info);

    RAIL_LOG("dropped");
    RAIL_INFO("kept");
    EXPECT_EQ(Seen::Plain, (std::vector<std::string>{"kept"}));
    EXPECT_TRUE(Seen::Entries.empty());
}

TEST_F(LoggingTest, SettingOneKindOfCallbackReplacesTheOther)
{
    Rail::Internal::SetLogCallback([](Rail::LogType, const char* message) { Seen::Plain.push_back(message); });
    Rail::Internal::SetLogCallback(&Record);

    RAIL_INFO("once");
    EXPECT_TRUE(Seen::Plain.empty());
    EXPECT_EQ(Seen::Entries.size(), 1u);

    Rail::SetLogCallback(nullptr);
    RAIL_INFO("nobody");
    EXPECT_EQ(Seen::Entries.size(), 1u);
}

// ---- console format ----

TEST_F(LoggingTest, ConsoleLinesHaveATimeTheTypeAndATagForRail)
{
    Rail::SetLogCallback(Rail::ColoredConsoleLogCallback);
    Rail::EnableRailLogs(Rail::LogType::Warn);

    ::testing::internal::CaptureStdout();
    RAIL_INFO("level {} loaded", "forest");
    std::string mine = ::testing::internal::GetCapturedStdout();

    ::testing::internal::CaptureStderr();
    {
        Rail::Network network;
        network.AddStation<Reader>();
        network.AddStation<Writer>();
        network.Tick(0.0);
    }
    std::string rails = ::testing::internal::GetCapturedStderr();

    // strip the colors to check the text
    std::regex colors("\x1b\\[[0-9;]*m");
    mine = std::regex_replace(mine, colors, "");
    rails = std::regex_replace(rails, colors, "");

    EXPECT_TRUE(std::regex_match(mine, std::regex(R"(\d\d:\d\d:\d\d\.\d\d\d  INFO   level forest loaded\n)"))) << mine;
    EXPECT_NE(rails.find("WARN   rail  LogTest::Reader (#0) reads"), std::string::npos) << rails;
}

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(LoggingDeathTest, AssertsPrintWhateverTheLevel)
{
    EXPECT_EXIT(
        {
            Rail::Internal::SetLogCallback(
                [](Rail::LogType, const char* msg)
                {
                    std::fprintf(stderr, "%s\n", msg);
                }
            );
            Rail::SetRailLogs({});
            RAIL_ASSERT(false, "the assert message");
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "the assert message"
    );
}

#endif
