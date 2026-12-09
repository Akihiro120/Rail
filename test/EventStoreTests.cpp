#include "Rail/Event/EventStore.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>

using namespace RailTest;

namespace
{
    std::vector<int> Values(std::vector<Rail::EventSlot<Ping>>& slots)
    {
        std::vector<int> values;
        for (const auto& slot : slots)
        {
            values.push_back(slot.Event.x);
        }
        return values;
    }
}

TEST(EventStore, EventsIsEmptyForUnknownType)
{
    Rail::EventStore store;
    EXPECT_TRUE(store.Events<Ping>().empty());
}

TEST(EventStore, AddedEventsStayStagedUntilCommit)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);

    EXPECT_TRUE(store.Events<Ping>().empty());

    store.CommitEvents();
    EXPECT_EQ(Values(store.Events<Ping>()), (std::vector<int>{1}));
}

TEST(EventStore, CommitPreservesProductionOrder)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);
    store.CommitEvents();
    store.AddEvent<Ping>(Ping{.x = 3}, Rail::EventOrder::Continue);
    store.CommitEvents();

    EXPECT_EQ(Values(store.Events<Ping>()), (std::vector<int>{1, 2, 3}));
}

TEST(EventStore, EventTypesAreStoredSeparately)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Pong>(Pong{.y = 2}, Rail::EventOrder::Continue);
    store.CommitEvents();

    ASSERT_EQ(store.Events<Ping>().size(), 1u);
    ASSERT_EQ(store.Events<Pong>().size(), 1u);
    EXPECT_EQ(store.Events<Ping>()[0].Event.x, 1);
    EXPECT_EQ(store.Events<Pong>()[0].Event.y, 2);
}

TEST(EventStore, ClearStagedDiscardsUncommittedEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 3}, Rail::EventOrder::Defer);
    store.ClearStaged();
    store.CommitEvents();

    EXPECT_EQ(Values(store.Events<Ping>()), (std::vector<int>{1}));

    store.Clear();
    EXPECT_TRUE(store.Events<Ping>().empty());
}

TEST(EventStore, DeferredEventsBecomeCurrentAfterClear)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Defer);
    store.CommitEvents();

    EXPECT_EQ(Values(store.Events<Ping>()), (std::vector<int>{1}));

    store.Clear();
    EXPECT_EQ(Values(store.Events<Ping>()), (std::vector<int>{2}));

    store.Clear();
    EXPECT_TRUE(store.Events<Ping>().empty());
}

TEST(EventStore, PendingHandledIsAppliedOnCommit)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    auto& slot = store.Events<Ping>()[0];
    slot.PendingHandled = true;
    EXPECT_FALSE(slot.Handled);

    store.CommitEvents();
    EXPECT_TRUE(slot.Handled);
    EXPECT_FALSE(slot.PendingHandled);
}

TEST(EventStore, ClearStagedResetsPendingHandled)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    auto& slot = store.Events<Ping>()[0];
    slot.PendingHandled = true;

    store.ClearStaged();
    EXPECT_FALSE(slot.PendingHandled);

    // a later commit must not resurrect the discarded handle
    store.Events<Ping>();
    store.CommitEvents();
    EXPECT_FALSE(slot.Handled);
}

TEST(EventStore, SupportsMoveOnlyEvents)
{
    Rail::EventStore store;
    store.AddEvent<MoveOnlyEvent>(MoveOnlyEvent{.value = std::make_unique<int>(7)}, Rail::EventOrder::Continue);
    store.AddEvent<MoveOnlyEvent>(MoveOnlyEvent{.value = std::make_unique<int>(8)}, Rail::EventOrder::Defer);
    store.CommitEvents();

    ASSERT_EQ(store.Events<MoveOnlyEvent>().size(), 1u);
    EXPECT_EQ(*store.Events<MoveOnlyEvent>()[0].Event.value, 7);

    store.Clear();
    ASSERT_EQ(store.Events<MoveOnlyEvent>().size(), 1u);
    EXPECT_EQ(*store.Events<MoveOnlyEvent>()[0].Event.value, 8);
}

TEST(EventStore, EventsAreNeverCopied)
{
    CountingEvent::Reset();

    Rail::EventStore store;
    for (int i = 0; i < 16; ++i)
    {
        store.AddEvent<CountingEvent>(CountingEvent(i), Rail::EventOrder::Continue);
        store.AddEvent<CountingEvent>(CountingEvent(i), Rail::EventOrder::Defer);
    }
    store.CommitEvents();
    store.Clear();

    EXPECT_EQ(store.Events<CountingEvent>().size(), 16u);
    EXPECT_EQ(CountingEvent::s_Copies, 0);
    EXPECT_GT(CountingEvent::s_Moves, 0);
}

TEST(EventStore, LogsWhenNewBatchIsCreated)
{
    LogCapture logs;
    Rail::EventStore store;

    store.Events<Ping>();
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Pong>(Pong{.y = 1}, Rail::EventOrder::Continue);

    EXPECT_EQ(logs.Count(Rail::LogType::Info), 2);
}
