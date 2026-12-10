#include "Rail/Event/EventRef.h"
#include "Rail/Event/EventStore.h"
#include "TestHelpers.h"
#include <gtest/gtest.h>
#include <span>
#include <type_traits>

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

    // FindUnhandled and GetFirst are read-only: they hand out const pointers, never an EventRef
    using StoreRef = const Rail::EventStore&;
    static_assert(std::is_same_v<decltype(std::declval<StoreRef>().FindUnhandled<Ping>()), const Ping*>);
    static_assert(std::is_same_v<decltype(std::declval<StoreRef>().GetFirst<Ping>()), const Ping*>);

    template <typename R>
    concept CanHandle = requires(R& r) { r.Handle(); };

    template <typename R>
    concept CanMutate = requires(R& r) { r.Mutable(); };

    static_assert(CanHandle<Rail::EventRef<Ping>>, "Dispatched refs must allow Handle()");
    static_assert(CanMutate<Rail::EventRef<Ping>>, "Dispatched refs must allow Mutable()");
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

TEST(EventStore, UnhandledQueriesDoNotWarnForEmptyKnownBatch)
{
    Rail::EventStore store;
    store.Events<Ping>();

    LogCapture logs;
    EXPECT_FALSE(store.HasUnhandled<Ping>());
    EXPECT_EQ(store.FindUnhandled<Ping>(), nullptr);
    EXPECT_EQ(logs.Count(Rail::LogType::Warn), 0);
}

TEST(EventStore, UnhandledQueriesIgnoreStagedEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Defer);

    EXPECT_FALSE(store.HasUnhandled<Ping>());
    EXPECT_EQ(store.FindUnhandled<Ping>(), nullptr);

    store.CommitEvents();
    EXPECT_TRUE(store.HasUnhandled<Ping>());
}

TEST(EventStore, FindUnhandledReturnsFirstUnhandledEvent)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);
    store.CommitEvents();

    auto ref = store.FindUnhandled<Ping>();
    ASSERT_NE(ref, nullptr);
    EXPECT_EQ(ref->x, 1);
}

TEST(EventStore, UnhandledQueriesSkipHandledEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);
    store.CommitEvents();

    auto& events = store.Events<Ping>();
    events[0].Handled = true;

    EXPECT_TRUE(store.HasUnhandled<Ping>());
    auto ref = store.FindUnhandled<Ping>();
    ASSERT_NE(ref, nullptr);
    EXPECT_EQ(ref->x, 2);

    events[1].Handled = true;
    EXPECT_FALSE(store.HasUnhandled<Ping>());
    EXPECT_EQ(store.FindUnhandled<Ping>(), nullptr);
}

TEST(EventStore, FindUnhandledRefersToStoredEvent)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    auto ref = store.FindUnhandled<Ping>();
    ASSERT_NE(ref, nullptr);

    // changes made through the store are visible through the found ref
    store.Events<Ping>()[0].Event.x = 42;
    EXPECT_EQ(ref->x, 42);
    EXPECT_EQ(ref, &store.Events<Ping>()[0].Event);
}

TEST(EventStore, FindUnhandledDoesNotModifyEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    store.FindUnhandled<Ping>();
    store.HasUnhandled<Ping>();

    const auto& slot = store.Events<Ping>()[0];
    EXPECT_EQ(slot.Event.x, 1);
    EXPECT_FALSE(slot.Handled);
    EXPECT_FALSE(slot.PendingHandled);
}

TEST(EventStore, UnhandledQueriesAreScopedPerEventType)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.Events<Pong>();
    store.CommitEvents();

    EXPECT_TRUE(store.HasUnhandled<Ping>());
    EXPECT_FALSE(store.HasUnhandled<Pong>());
    EXPECT_EQ(store.FindUnhandled<Pong>(), nullptr);
}

TEST(EventStore, DeferredEventsBecomeUnhandledAfterClear)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Defer);
    store.CommitEvents();

    EXPECT_FALSE(store.HasUnhandled<Ping>());

    store.Clear();
    auto ref = store.FindUnhandled<Ping>();
    ASSERT_NE(ref, nullptr);
    EXPECT_EQ(ref->x, 1);
}

TEST(EventStore, UnhandledQueriesOnUnknownTypeDoNotCreateBatch)
{
    Rail::EventStore store;

    LogCapture logs;
    EXPECT_FALSE(store.HasUnhandled<Ping>());
    EXPECT_EQ(store.FindUnhandled<Ping>(), nullptr);
    EXPECT_EQ(logs.Count(Rail::LogType::Info), 0);
}

TEST(EventStore, UnhandledQueriesWorkOnConstStore)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 5}, Rail::EventOrder::Continue);
    store.CommitEvents();

    const Rail::EventStore& constStore = store;
    EXPECT_TRUE(constStore.HasUnhandled<Ping>());
    auto ref = constStore.FindUnhandled<Ping>();
    ASSERT_NE(ref, nullptr);
    EXPECT_EQ(ref->x, 5);
}

TEST(EventStore, CountIsZeroForUnknownType)
{
    Rail::EventStore store;
    EXPECT_EQ(store.Count<Ping>(), 0u);
}

TEST(EventStore, CountOnUnknownTypeDoesNotCreateBatch)
{
    Rail::EventStore store;

    LogCapture logs;
    EXPECT_EQ(store.Count<Ping>(), 0u);
    EXPECT_EQ(logs.Count(Rail::LogType::Info), 0);
}

TEST(EventStore, CountWorksOnConstStore)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    const Rail::EventStore& constStore = store;
    EXPECT_EQ(constStore.Count<Ping>(), 1u);
}

TEST(EventStore, CountIgnoresStagedEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);

    EXPECT_EQ(store.Count<Ping>(), 0u);

    store.CommitEvents();
    EXPECT_EQ(store.Count<Ping>(), 2u);
}

TEST(EventStore, CountExcludesHandledEvents)
{
    Rail::EventStore store;
    for (int i = 0; i < 3; ++i)
    {
        store.AddEvent<Ping>(Ping{.x = i}, Rail::EventOrder::Continue);
    }
    store.CommitEvents();
    EXPECT_EQ(store.Count<Ping>(), 3u);

    auto& events = store.Events<Ping>();
    events[1].Handled = true;
    EXPECT_EQ(store.Count<Ping>(), 2u);

    events[0].Handled = true;
    events[2].Handled = true;
    EXPECT_EQ(store.Count<Ping>(), 0u);
}

TEST(EventStore, CountIgnoresPendingHandledUntilCommit)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    store.Events<Ping>()[0].PendingHandled = true;
    EXPECT_EQ(store.Count<Ping>(), 1u);

    store.CommitEvents();
    EXPECT_EQ(store.Count<Ping>(), 0u);
}

TEST(EventStore, CountIsScopedPerEventType)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);
    store.AddEvent<Pong>(Pong{.y = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    EXPECT_EQ(store.Count<Ping>(), 2u);
    EXPECT_EQ(store.Count<Pong>(), 1u);
}

TEST(EventStore, CountTracksDeferredEventsAcrossClear)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Defer);
    store.AddEvent<Ping>(Ping{.x = 3}, Rail::EventOrder::Defer);
    store.CommitEvents();

    EXPECT_EQ(store.Count<Ping>(), 1u);

    store.Clear();
    EXPECT_EQ(store.Count<Ping>(), 2u);

    store.Clear();
    EXPECT_EQ(store.Count<Ping>(), 0u);
}

TEST(EventStore, CountMatchesHasUnhandled)
{
    Rail::EventStore store;
    EXPECT_EQ(store.Count<Ping>() > 0, store.HasUnhandled<Ping>());

    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();
    EXPECT_EQ(store.Count<Ping>() > 0, store.HasUnhandled<Ping>());

    store.Events<Ping>()[0].Handled = true;
    EXPECT_EQ(store.Count<Ping>() > 0, store.HasUnhandled<Ping>());
}

TEST(EventStore, GetFirstIsNullForUnknownTypeAndDoesNotCreateBatch)
{
    Rail::EventStore store;

    LogCapture logs;
    EXPECT_EQ(store.GetFirst<Ping>(), nullptr);
    EXPECT_EQ(logs.Count(Rail::LogType::Info), 0);
}

TEST(EventStore, GetFirstIsNullForEmptyBatch)
{
    Rail::EventStore store;
    store.Events<Ping>();

    EXPECT_EQ(store.GetFirst<Ping>(), nullptr);
}

TEST(EventStore, GetFirstIgnoresStagedEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    EXPECT_EQ(store.GetFirst<Ping>(), nullptr);

    store.CommitEvents();
    ASSERT_NE(store.GetFirst<Ping>(), nullptr);
    EXPECT_EQ(store.GetFirst<Ping>()->x, 1);
}

TEST(EventStore, GetFirstReturnsEarliestEvent)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);
    store.CommitEvents();

    const Ping* event = store.GetFirst<Ping>();
    ASSERT_NE(event, nullptr);
    EXPECT_EQ(event, &store.Events<Ping>()[0].Event);
}

TEST(EventStore, GetFirstIncludesHandledEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Continue);
    store.CommitEvents();

    for (auto& slot : store.Events<Ping>())
    {
        slot.Handled = true;
    }

    EXPECT_EQ(store.FindUnhandled<Ping>(), nullptr);
    const Ping* event = store.GetFirst<Ping>();
    ASSERT_NE(event, nullptr);
    EXPECT_EQ(event->x, 1);
}

TEST(EventStore, GetFirstTracksDeferredEventsAcrossClear)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 2}, Rail::EventOrder::Defer);
    store.CommitEvents();
    EXPECT_EQ(store.GetFirst<Ping>(), nullptr);

    store.Clear();
    ASSERT_NE(store.GetFirst<Ping>(), nullptr);
    EXPECT_EQ(store.GetFirst<Ping>()->x, 2);
}

static_assert(std::is_same_v<decltype(std::declval<const Rail::EventStore&>().ViewEvents<Ping>()), std::span<const Rail::EventSlot<Ping>>>,
              "ViewEvents must be a read-only view");

TEST(EventStore, ViewEventsIsEmptyForUnknownTypeAndDoesNotCreateBatch)
{
    Rail::EventStore store;

    LogCapture logs;
    EXPECT_TRUE(store.ViewEvents<Ping>().empty());
    EXPECT_EQ(logs.Count(Rail::LogType::Info), 0);
}

TEST(EventStore, ViewEventsIgnoresStagedEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    EXPECT_TRUE(store.ViewEvents<Ping>().empty());

    store.CommitEvents();
    ASSERT_EQ(store.ViewEvents<Ping>().size(), 1u);
    EXPECT_EQ(store.ViewEvents<Ping>()[0].Event.x, 1);
}

TEST(EventStore, ViewEventsIncludesHandledEventsInOrder)
{
    Rail::EventStore store;
    for (int i = 1; i <= 3; ++i)
    {
        store.AddEvent<Ping>(Ping{.x = i}, Rail::EventOrder::Continue);
    }
    store.CommitEvents();
    store.Events<Ping>()[1].Handled = true;

    auto view = store.ViewEvents<Ping>();
    ASSERT_EQ(view.size(), 3u);
    EXPECT_EQ(view[0].Event.x, 1);
    EXPECT_EQ(view[1].Event.x, 2);
    EXPECT_TRUE(view[1].Handled);
    EXPECT_EQ(view[2].Event.x, 3);
}

TEST(EventStore, ViewEventsRefersToStoredEvents)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    EXPECT_EQ(store.ViewEvents<Ping>().data(), store.Events<Ping>().data());
}

TEST(EventStore, ViewEventsDoesNotStageBatch)
{
    Rail::EventStore store;
    store.AddEvent<Ping>(Ping{.x = 1}, Rail::EventOrder::Continue);
    store.CommitEvents();

    // Events() stages the batch; commit once so it is no longer staged
    auto& slot = store.Events<Ping>()[0];
    store.CommitEvents();
    slot.PendingHandled = true;

    // viewing must not stage the batch, so this commit leaves the handle pending
    store.ViewEvents<Ping>();
    store.CommitEvents();
    EXPECT_FALSE(slot.Handled);
    EXPECT_TRUE(slot.PendingHandled);
}
