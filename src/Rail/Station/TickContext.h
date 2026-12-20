#pragma once
#include "Rail/Threading/ThreadPool.h"
#include <cstdint>
#include <cstdlib>

namespace Rail
{

    struct TickContext
    {
        friend class Task;
        friend class Network;
        friend class ThreadPool;

        std::uint64_t Number = 0; // ticks before this one: 0 on the first
        double DeltaTime = 0.0;

    private:
        ThreadPool* m_ThreadPool = nullptr;

        friend void ParallelFor(const TickContext& tick, std::size_t count, std::size_t chunkSize, Job job);
    };
}
