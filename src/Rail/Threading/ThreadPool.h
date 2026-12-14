#pragma once
#include "Job.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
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

    private:
        std::size_t m_NumWorkers = 0;
        bool m_ThreadsCreated = false;

        // work
        std::mutex m_Mtx;
        std::condition_variable_any m_CVWork;
        std::vector<Job> m_QueuedJobs;

        std::vector<std::jthread> m_Threads;
    };
}
