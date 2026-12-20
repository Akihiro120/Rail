// Tests for the fatal handler: the function Rail calls before it stops the program, after a failed assert in a debug
// build or when a second network is created.

#include "Rail.h"
#include "TestHelpers.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <thread>

using namespace RailTest;

namespace FatalTest
{
    inline std::atomic<bool> Logged = false;
    inline std::atomic<int> Calls = 0;

    void LogToStderr(Rail::LogType, const char* message)
    {
        Logged = true;
        std::fprintf(stderr, "logged: %s\n", message);
    }

    // says what it was given, and whether the message was logged first
    void Handler(const char* message)
    {
        std::fprintf(stderr, "handled %s log: %s\n", Logged ? "after" : "before", message);
    }

    // a second call means the handler ran twice, which ends with a different exit code
    void HandlerThatCounts(const char* message)
    {
        if (++Calls > 1)
        {
            std::_Exit(3);
        }
        std::fprintf(stderr, "handled once: %s\n", message);

        // give any other failing thread time to get in, if it could
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    // a handler that fails itself, which must not hang
    void HandlerThatAsserts(const char*)
    {
        std::fprintf(stderr, "handler running\n");
        RAIL_ASSERT(false, "failed inside the handler");
    }

    // emits from every element of a parallel loop, so every chunk asserts at the same time
    class EmitsInParallel : public Rail::Station
    {
        void OnAttach() override
        {
            for (int i = 0; i < 10'000; ++i)
            {
                m_Items.Add(i);
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Items.ParallelForEach(tick, 1, [this](int& item) { m_Out.Emit(Ping{.x = item}); });
        }

        RAIL_WRITE(m_Out, Ping);
        RAIL_DATA(m_Items, int);
    };

    class Reader : public Rail::Station
    {
        RAIL_READ(m_In, Ping);
    };
}

using namespace FatalTest;

TEST(FatalHandler, IsSetAndCleared)
{
    Rail::SetFatalHandler(&Handler);
    EXPECT_EQ(Rail::Detail::s_FatalHandler.load(), &Handler);

    Rail::SetFatalHandler(nullptr);
    EXPECT_EQ(Rail::Detail::s_FatalHandler.load(), nullptr);
}

TEST(FatalHandlerDeathTest, ASecondNetworkCallsItAfterLogging)
{
    EXPECT_EXIT(
        {
            Rail::SetLogCallback(&LogToStderr);
            Rail::SetFatalHandler(&Handler);
            Rail::Network first;
            Rail::Network second;
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "handled after log: Only one Rail::Network can exist at a time"
    );
}

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(FatalHandlerDeathTest, AFailedAssertCallsItAfterLogging)
{
    EXPECT_EXIT(
        {
            Rail::SetLogCallback(&LogToStderr);
            Rail::SetFatalHandler(&Handler);
            RAIL_ASSERT(1 + 1 == 3, "arithmetic is broken: {}", 2);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "handled after log: arithmetic is broken: 2"
    );
}

TEST(FatalHandlerDeathTest, RunsOnceWhenManyThreadsFailTogether)
{
    if (std::thread::hardware_concurrency() < 2)
    {
        GTEST_SKIP() << "needs two threads";
    }

    EXPECT_EXIT(
        {
            Rail::SetFatalHandler(&HandlerThatCounts);
            Rail::Network network;
            network.SetThreadCount(std::min(4u, std::thread::hardware_concurrency()));
            network.AddStation<EmitsInParallel>();
            network.AddStation<Reader>();
            network.Tick(0.0);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "handled once: Emit called inside a parallel loop"
    );
}

TEST(FatalHandlerDeathTest, FailingInsideTheHandlerDoesntHang)
{
    EXPECT_EXIT(
        {
            Rail::SetFatalHandler(&HandlerThatAsserts);
            RAIL_ASSERT(false, "first failure");
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "handler running"
    );
}

TEST(FatalHandlerDeathTest, WithoutAHandlerTheProgramStillStops)
{
    EXPECT_EXIT(
        {
            Rail::SetLogCallback(&LogToStderr);
            RAIL_ASSERT(false, "no handler set");
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "logged: no handler set"
    );
}

#endif
