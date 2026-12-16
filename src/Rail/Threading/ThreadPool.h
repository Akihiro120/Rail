#pragma once
#include "Job.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

namespace Rail
{
    class ThreadPool
    {
    public:
        ThreadPool()
        {
        }
        ~ThreadPool();

        void CreateThreads(std::size_t num = std::max(1, (int)(std::thread::hardware_concurrency() / 2)));

        void SubmitJobs(std::span<Job> jobs);

        void Wait(std::atomic<std::size_t>* count);

        bool TryRunSingleJob();

        std::size_t GetNumWorkers() const
        {
            return m_NumWorkers;
        }

        bool ThreadsCreated() const
        {
            return m_ThreadsCreated;
        }

    private:
        bool TryPop(Job& job);

        std::size_t m_NumWorkers = 0;
        bool m_ThreadsCreated = false;

        // work
        std::mutex m_Mtx;
        std::vector<Job> m_QueuedJobs;
        std::atomic<std::size_t> m_Sleepers{0};
        std::atomic<std::size_t> m_Generation{0};

        std::vector<std::jthread> m_Threads;
    };
}
