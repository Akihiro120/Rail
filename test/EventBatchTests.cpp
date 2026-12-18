#include "Rail/Event/EventBatch.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Event/EventStore.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>
#include <type_traits>
#include <vector>

using namespace RailTest;

namespace
{
    // the unhandled current events, in order
    template <typename B>
    std::vector<int> Values(B& batch)
    {
        std::vector<int> values;
        for (const auto& slot : batch.Unhandled())
        {
            values.push_back(slot.Event.x);
        }
        return values;
    }

    // handles every unhandled event whose value matches, the way a Modify port would
    void HandleWhere(Rail::EventBatch<Ping>& batch, int x)
    {
        for (auto& slot : batch.Unhandled())
        {
            if (slot.Event.x == x)
            {
                Rail::EventRef<Ping>(slot).Handle();
            }
        }
    }

    template <typename R>
    concept CanHandle = requires(R& r) { r.Handle(); };

    template <typename R>
    concept CanMutate = requires(R& r) { r.Mutable(); };

    static_assert(CanHandle<Rail::EventRef<Ping>>, "Dispatched refs must allow Handle()");
    static_assert(CanMutate<Rail::EventRef<Ping>>, "Dispatched refs must allow Mutable()");

    // a const batch only hands out const slots
    using ConstSlot = std::ranges::range_reference_t<decltype(std::declval<const Rail::EventBatch<Ping>&>().Unhandled())>;
    static_assert(std::is_same_v<ConstSlot, const Rail::EventSlot<Ping>&>);
}

// ---- staging and committing ----

TEST(EventBatch, IsEmptyByDefault)
{
    Rail::EventBatch<Ping> batch;

    EXPECT_FALSE(batch.Any());
    EXPECT_EQ(batch.Count(), 0u);
    EXPECT_TRUE(Values(batch).empty());
}

TEST(EventBatch, StagedEventsAreInvisibleUntilCommit)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});

    EXPECT_FALSE(batch.Any());
    EXPECT_TRUE(Values(batch).empty());

    batch.Commit();
    EXPECT_EQ(Values(batch), (std::vector<int>{1}));
}

TEST(EventBatch, CommitKeepsProductionOrder)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Stage(Ping{.x = 2});
    batch.Commit();
    batch.Stage(Ping{.x = 3});
    batch.Commit();

    EXPECT_EQ(Values(batch), (std::vector<int>{1, 2, 3}));
}

TEST(EventBatch, CommitWithNothingStagedChangesNothing)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Commit();
    batch.Commit();

    EXPECT_EQ(Values(batch), (std::vector<int>{1}));
}

TEST(EventBatch, RollbackDiscardsStagedEventsOnly)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Commit();

    batch.Stage(Ping{.x = 2});
    batch.StageNext(Ping{.x = 3});
    batch.Rollback();
    batch.Commit();

    EXPECT_EQ(Values(batch), (std::vector<int>{1}));

    // the deferred event was rolled back too
    batch.Clear();
    EXPECT_TRUE(Values(batch).empty());
}

// ---- end of tick ----

TEST(EventBatch, ClearDropsCurrentEvents)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Commit();
    batch.Clear();

    EXPECT_FALSE(batch.Any());
    EXPECT_TRUE(Values(batch).empty());
}

TEST(EventBatch, DeferredEventsBecomeCurrentAfterClear)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.StageNext(Ping{.x = 2});
    batch.Commit();

    // committed, but held back until the next tick
    EXPECT_EQ(Values(batch), (std::vector<int>{1}));

    batch.Clear();
    EXPECT_EQ(Values(batch), (std::vector<int>{2}));

    batch.Clear();
    EXPECT_TRUE(Values(batch).empty());
}

TEST(EventBatch, UncommittedDeferredEventsDoNotSurviveClear)
{
    Rail::EventBatch<Ping> batch;
    batch.StageNext(Ping{.x = 1});
    batch.Clear();

    EXPECT_TRUE(Values(batch).empty());
}

TEST(EventBatch, DeferredEventsArriveUnhandled)
{
    Rail::EventBatch<Ping> batch;
    batch.StageNext(Ping{.x = 1});
    batch.Commit();
    batch.Clear();

    EXPECT_TRUE(batch.Any());
    EXPECT_EQ(batch.Count(), 1u);
}

// ---- handling ----

TEST(EventBatch, HandleIsPendingUntilCommit)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Stage(Ping{.x = 2});
    batch.Commit();

    HandleWhere(batch, 1);
    EXPECT_EQ(batch.Count(), 2u);
    EXPECT_EQ(Values(batch), (std::vector<int>{1, 2}));

    batch.Commit();
    EXPECT_EQ(batch.Count(), 1u);
    EXPECT_EQ(Values(batch), (std::vector<int>{2}));
}

TEST(EventBatch, RollbackUndoesPendingHandles)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Commit();

    HandleWhere(batch, 1);
    batch.Rollback();

    // a later commit must not apply the discarded handle
    batch.Commit();
    EXPECT_EQ(Values(batch), (std::vector<int>{1}));
}

TEST(EventBatch, CountAndAnyIgnoreHandledEvents)
{
    Rail::EventBatch<Ping> batch;
    for (int x = 0; x < 4; ++x)
    {
        batch.Stage(Ping{.x = x});
    }
    batch.Commit();

    HandleWhere(batch, 0);
    HandleWhere(batch, 2);
    batch.Commit();

    EXPECT_EQ(batch.Count(), 2u);
    EXPECT_TRUE(batch.Any());
    EXPECT_EQ(Values(batch), (std::vector<int>{1, 3}));

    HandleWhere(batch, 1);
    HandleWhere(batch, 3);
    batch.Commit();

    EXPECT_EQ(batch.Count(), 0u);
    EXPECT_FALSE(batch.Any());
}

// ---- views ----

TEST(EventBatch, UnhandledRefersToStoredEvents)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Commit();

    const Ping* first = &(*batch.Unhandled().begin()).Event;
    const Ping* second = &(*batch.Unhandled().begin()).Event;
    EXPECT_EQ(first, second);

    // changes made through the view stay in the batch
    Rail::EventRef<Ping>(*batch.Unhandled().begin()).Mutable().x = 5;
    EXPECT_EQ(Values(batch), (std::vector<int>{5}));
}

TEST(EventBatch, ConstBatchCanBeQueried)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Commit();

    const Rail::EventBatch<Ping>& view = batch;
    EXPECT_TRUE(view.Any());
    EXPECT_EQ(view.Count(), 1u);
    EXPECT_EQ(Values(view), (std::vector<int>{1}));
}

TEST(EventBatch, IndexSkipsHandledEvents)
{
    Rail::EventBatch<Ping> batch;
    for (int x = 0; x < 4; ++x)
    {
        batch.Stage(Ping{.x = x});
    }
    batch.Commit();

    HandleWhere(batch, 0);
    HandleWhere(batch, 2);
    batch.Commit();

    // indexes count only unhandled events, the same as Count()
    EXPECT_EQ(batch[0].x, 1);
    EXPECT_EQ(batch[1].x, 3);

    const Rail::EventBatch<Ping>& view = batch;
    EXPECT_EQ(view[batch.Count() - 1].x, 3);
}

TEST(EventBatch, IndexRefersToStoredEvents)
{
    Rail::EventBatch<Ping> batch;
    batch.Stage(Ping{.x = 1});
    batch.Commit();

    batch[0].x = 5;
    EXPECT_EQ(Values(batch), (std::vector<int>{5}));
}

// ---- ownership ----

TEST(EventBatch, SupportsMoveOnlyEvents)
{
    Rail::EventBatch<MoveOnlyEvent> batch;
    batch.Stage(MoveOnlyEvent{.value = std::make_unique<int>(7)});
    batch.StageNext(MoveOnlyEvent{.value = std::make_unique<int>(8)});
    batch.Commit();

    ASSERT_EQ(batch.Count(), 1u);
    EXPECT_EQ(*(*batch.Unhandled().begin()).Event.value, 7);

    batch.Clear();
    ASSERT_EQ(batch.Count(), 1u);
    EXPECT_EQ(*(*batch.Unhandled().begin()).Event.value, 8);
}

TEST(EventBatch, EventsAreNeverCopied)
{
    CountingEvent::Reset();

    Rail::EventBatch<CountingEvent> batch;
    for (int i = 0; i < 16; ++i)
    {
        batch.Stage(CountingEvent(i));
        batch.StageNext(CountingEvent(i));
    }
    batch.Commit();
    batch.Clear();

    EXPECT_EQ(batch.Count(), 16u);
    EXPECT_EQ(CountingEvent::s_Copies, 0);
    EXPECT_GT(CountingEvent::s_Moves, 0);
}

// ---- EventStore ----

TEST(EventStore, SameTypeGivesTheSameBatch)
{
    Rail::EventStore store;
    EXPECT_EQ(&store.GetOrCreateBatch<Ping>(), &store.GetOrCreateBatch<Ping>());
}

TEST(EventStore, EachTypeGetsItsOwnBatch)
{
    Rail::EventStore store;
    auto& pings = store.GetOrCreateBatch<Ping>();
    auto& pongs = store.GetOrCreateBatch<Pong>();

    pings.Stage(Ping{.x = 1});
    pings.Commit();

    EXPECT_NE(static_cast<void*>(&pings), static_cast<void*>(&pongs));
    EXPECT_EQ(pings.Count(), 1u);
    EXPECT_EQ(pongs.Count(), 0u);
}

TEST(EventStore, BatchesKeepTheirAddressAsMoreAreCreated)
{
    Rail::EventStore store;
    auto* pings = &store.GetOrCreateBatch<Ping>();

    store.GetOrCreateBatch<Pong>();
    store.GetOrCreateBatch<MoveOnlyEvent>();
    store.GetOrCreateBatch<CountingEvent>();

    EXPECT_EQ(&store.GetOrCreateBatch<Ping>(), pings);
}

TEST(EventStore, LogsOnlyWhenABatchIsCreated)
{
    LogCapture logs;
    Rail::EventStore store;

    store.GetOrCreateBatch<Ping>();
    store.GetOrCreateBatch<Ping>();
    store.GetOrCreateBatch<Pong>();

    int created = 0;
    for (const LogEntry& entry : logs.Entries())
    {
        created += entry.Message == "New event batch created";
    }
    EXPECT_EQ(created, 2);
}

TEST(EventStore, ClearEndsTheTickForEveryBatch)
{
    Rail::EventStore store;
    auto& pings = store.GetOrCreateBatch<Ping>();
    auto& pongs = store.GetOrCreateBatch<Pong>();

    pings.Stage(Ping{.x = 1});
    pings.StageNext(Ping{.x = 2});
    pongs.Stage(Pong{.y = 3});
    pings.Commit();
    pongs.Commit();

    store.Clear();

    EXPECT_EQ(Values(pings), (std::vector<int>{2}));
    EXPECT_EQ(pongs.Count(), 0u);
}

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

TEST(EventBatchDeathTest, IndexOutOfRangeExits)
{
    EXPECT_EXIT(
        {
            // route log messages to stderr so the death test can match them
            Rail::Internal::SetLogCallback(
                [](Rail::LogType, const char* msg)
                {
                    std::fprintf(stderr, "%s\n", msg);
                }
            );

            Rail::EventBatch<Ping> batch;
            batch.Stage(Ping{.x = 1});
            batch.Commit();
            (void)batch[1];
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "out of range"
    );
}

#endif
