// Tests for the chunk index parallel loops pass to functions that take one.
//
// Each element gets the index of the chunk it is in. Chunks are contiguous, below Rail::MaxChunks, and no two threads
// work on the same chunk at once, so per-chunk resources such as scratch buffers or command lists need no locks.

#include "Rail.h"
#include "TestHelpers.h"
#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <thread>
#include <vector>

using namespace RailTest;

namespace
{
    // each element's index, and the chunk it was given
    struct Element
    {
        std::size_t Index = 0;
        std::size_t Chunk = 0;
    };

    struct Seen
    {
        inline static std::vector<Element> Elements;
        inline static std::array<std::size_t, Rail::MaxChunks> PerChunk{};

        static void Reset()
        {
            Elements.clear();
            PerChunk.fill(0);
        }
    };

    class ChunkIndexTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Reset();
            network.SetNumberOfWorkers(std::min(4u, std::max(1u, std::thread::hardware_concurrency())));
        }

        LogCapture logs;
        Rail::Network network;
    };

    // loops over `Count` data elements in chunks of `Chunk`, recording each element's chunk
    template <std::size_t Count, std::size_t Chunk>
    class DataLoop : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            for (std::size_t i = 0; i < Count; ++i)
            {
                m_Data.Add(Element{.Index = i});
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Data.Parallel(
                tick,
                Chunk,
                [](Element& element, std::size_t chunk)
                {
                    element.Chunk = chunk;

                    // not atomic on purpose: only one thread works on a chunk at a time
                    Seen::PerChunk[chunk]++;
                }
            );

            Seen::Elements.assign(m_Data.begin(), m_Data.end());
        }

    private:
        RAIL_DATA(m_Data, Element);
    };

    // writes `Count` pings with x = 0..Count-1
    template <std::size_t Count>
    class Writer : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            for (std::size_t i = 0; i < Count; ++i)
            {
                m_Out.Emit(Ping{.x = static_cast<int>(i)});
            }
        }

    private:
        RAIL_WRITE(m_Out, Ping);
    };

    // observes pings in chunks of 10, recording each one's chunk
    class ObserveLoop : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            std::vector<Element> elements(m_In.Count());
            m_In.ParallelObserve(
                tick,
                10,
                [&elements](const Ping& ping, std::size_t chunk)
                {
                    elements[ping.x] = Element{.Index = static_cast<std::size_t>(ping.x), .Chunk = chunk};
                    Seen::PerChunk[chunk]++;
                }
            );
            Seen::Elements = elements;
        }

    private:
        RAIL_READ(m_In, Ping);
    };

    // dispatches pings in chunks of 10, recording each one's chunk
    class DispatchLoop : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            std::vector<Element> elements(m_In.Count());
            m_In.ParallelDispatch(
                tick,
                10,
                [&elements](Rail::EventRef<Ping> ping, std::size_t chunk)
                {
                    elements[ping->x] = Element{.Index = static_cast<std::size_t>(ping->x), .Chunk = chunk};
                    Seen::PerChunk[chunk]++;
                }
            );
            Seen::Elements = elements;
        }

    private:
        RAIL_MODIFY(m_In, Ping);
    };

    // every element must be in the chunk its position puts it in
    void ExpectContiguousChunks(std::size_t count, std::size_t chunkSize)
    {
        ASSERT_EQ(Seen::Elements.size(), count);
        for (const Element& element : Seen::Elements)
        {
            EXPECT_EQ(element.Chunk, element.Index / chunkSize) << "element " << element.Index;
        }
    }

    std::size_t Total()
    {
        std::size_t total = 0;
        for (std::size_t count : Seen::PerChunk)
        {
            total += count;
        }
        return total;
    }
}

TEST(ChunkIndex, MaxChunksIsTheChunkLimit)
{
    static_assert(Rail::MaxChunks == RAIL_PARALLEL_CHUNK_LIMIT);
}

TEST_F(ChunkIndexTest, DataLoopPassesTheChunkIndex)
{
    network.AddStation<DataLoop<100, 10>>();
    network.Tick(0.0);

    ExpectContiguousChunks(100, 10);
    EXPECT_EQ(Total(), 100u);
}

TEST_F(ChunkIndexTest, ParallelObservePassesTheChunkIndex)
{
    network.AddStation<Writer<95>>();
    network.AddStation<ObserveLoop>();
    network.Tick(0.0);

    ExpectContiguousChunks(95, 10);
    EXPECT_EQ(Total(), 95u);
}

TEST_F(ChunkIndexTest, ParallelDispatchPassesTheChunkIndex)
{
    network.AddStation<Writer<95>>();
    network.AddStation<DispatchLoop>();
    network.Tick(0.0);

    ExpectContiguousChunks(95, 10);
    EXPECT_EQ(Total(), 95u);
}

TEST_F(ChunkIndexTest, ChunkIndexesStayBelowMaxChunks)
{
    // a chunk size of 1 asks for far more chunks than the limit, so Rail makes the chunks bigger
    network.AddStation<DataLoop<10'000, 1>>();
    network.Tick(0.0);

    std::size_t highest = 0;
    for (const Element& element : Seen::Elements)
    {
        highest = std::max(highest, element.Chunk);
    }
    EXPECT_LT(highest, Rail::MaxChunks);
    EXPECT_EQ(Total(), 10'000u);
}

TEST_F(ChunkIndexTest, NoTwoThreadsShareAChunk)
{
    // each chunk's counter is a plain integer, so if two threads ever shared a chunk some increments would be lost
    // (and a thread sanitizer build reports the race)
    network.AddStation<DataLoop<200'000, 0>>();
    for (int i = 0; i < 5; ++i)
    {
        network.Tick(0.0);
    }

    EXPECT_EQ(Total(), 1'000'000u);
}
