#pragma once
#include "../Station/TickContext.h"
#include <array>
#include <atomic>
#include <cstdlib>
#include <span>
#include <utility>

#ifndef RAIL_PARALLEL_CHUNK_LIMIT
#define RAIL_PARALLEL_CHUNK_LIMIT 64u
#endif

namespace Rail
{
    // the most chunks a parallel loop is split into, so chunk indexes are always below this
    inline constexpr std::size_t MaxChunks = RAIL_PARALLEL_CHUNK_LIMIT;

    struct ParallelForState
    {
        std::array<Job, RAIL_PARALLEL_CHUNK_LIMIT> Chunks;
        std::atomic<std::size_t> Counter;
    };

    inline std::pair<std::size_t, std::size_t> CalculateChunkCount(std::size_t count, std::size_t requestedSize)
    {
        std::size_t numChunks = 0;
        std::size_t chunkSize = 0;

        if (count == 0)
        {
            return std::pair(numChunks, chunkSize);
        }

        chunkSize = requestedSize;
        if (chunkSize == 0)
        {
            chunkSize = 64;
        }

        numChunks = (count + chunkSize - 1) / chunkSize;

        if (numChunks > RAIL_PARALLEL_CHUNK_LIMIT)
        {
            chunkSize = (count + RAIL_PARALLEL_CHUNK_LIMIT - 1) / RAIL_PARALLEL_CHUNK_LIMIT;
            numChunks = (count + chunkSize - 1) / chunkSize;
        }

        return std::pair(numChunks, chunkSize);
    }

    inline void RunMainThread(Job job, std::size_t chunkCount)
    {
        // run on main thread
        for (std::size_t i = 0; i < chunkCount; i++)
        {
            job.JobFunction(job.Context, i);
        }
    }

    inline void ParallelFor(const TickContext& tick, std::size_t count, std::size_t chunkCount, Job job)
    {
        if (tick.m_ThreadPool && chunkCount > 1)
        {
            // create threaded jobs
            ParallelForState state;

            // calculate number of chunks
            state.Counter.store(chunkCount);

            for (std::size_t i = 0; i < chunkCount; i++)
            {
                job.Counter = &state.Counter;
                job.Index = i;
                state.Chunks[i] = std::move(job);
            }

            // submit jobs
            tick.m_ThreadPool->SubmitJobs(std::span(state.Chunks).first(chunkCount));
            tick.m_ThreadPool->Wait(&state.Counter);
        }
        else
        {
            RunMainThread(job, chunkCount);
        }
    }
}
