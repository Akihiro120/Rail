#include "ThreadPool.h"
#include "Rail/Logging.h"
#include <algorithm>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace Rail
{

    inline void CpuRelax()
    {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_pause(); // <intrin.h>
#elif defined(_MSC_VER) && defined(_M_ARM64)
        __yield(); // <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
        asm volatile("yield");
#else
        std::this_thread::yield();
#endif
    }

    void ThreadPool::CreateThreads(std::size_t num)
    {
        // no point making more threads, we just keep the existing
        if (m_ThreadsCreated)
        {
            RAIL_INTERNAL_WARN("Cannot set threads after initialization");
            return;
        }

        if (num <= 0)
        {
            RAIL_INTERNAL_FATAL("Number of worker threads must be a value of 1 or more");
            num = 1;
        }

        if (num > std::thread::hardware_concurrency())
        {
            RAIL_INTERNAL_FATAL("Number of requested threads must not exceed hardware limit");
            num = std::min((int)num, (int)std::thread::hardware_concurrency());
        }

        m_NumWorkers = num - 1;
        RAIL_INTERNAL_LOG("Thread Pool created with {} threads", m_NumWorkers + 1);

        // create threads
        for (int i = 0; i < m_NumWorkers; i++)
        {
            m_Threads.emplace_back(
                std::jthread(
                    [&](std::stop_token st)
                    {
#if defined(__APPLE__) && defined(__MACH__)
                        int result = pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
                        if (result != 0)
                        {
                            RAIL_INTERNAL_FATAL("Failed to set QoS class");
                        }
#endif
                        using Clock = std::chrono::steady_clock;
                        constexpr auto spinTime = std::chrono::microseconds(20);

                        for (;;)
                        {
                            // read the generation before checking for stop: if the destructor already bumped it, the
                            // stop is visible too, otherwise the bump is still to come and will wake the wait below
                            std::size_t seen = m_Generation.load();
                            if (st.stop_requested())
                            {
                                break;
                            }

                            Job job;
                            if (TryPop(job))
                            {
                                job.JobFunction(job.Context, job.Index);
                                --*job.Counter;
                                continue;
                            }

                            bool newWork = false;
                            auto deadline = Clock::now() + spinTime;
                            for (int i = 0; !newWork; i++)
                            {
                                if (m_Generation.load(std::memory_order_relaxed) != seen)
                                {
                                    newWork = true;
                                }
                                else if (i % 64 == 63 && Clock::now() >= deadline)
                                {
                                    break;
                                }
                                else
                                {
                                    CpuRelax();
                                }
                            }

                            if (newWork)
                            {
                                continue;
                            }

                            m_Sleepers.fetch_add(1);
                            m_Generation.wait(seen);
                            m_Sleepers.fetch_sub(1);
                        }
                    }
                )
            );
        }

        m_ThreadsCreated = true;
    }

    bool ThreadPool::TryPop(Job& job)
    {
        std::lock_guard<std::mutex> lock(m_Mtx);
        if (m_QueuedJobs.empty())
        {
            return false;
        }

        job = std::move(m_QueuedJobs.back());
        m_QueuedJobs.pop_back();
        return true;
    }

    bool ThreadPool::TryRunSingleJob()
    {
        Job job;
        if (!TryPop(job))
        {
            return false;
        }

        job.JobFunction(job.Context, job.Index);
        --*job.Counter;
        return true;
    }

    ThreadPool::~ThreadPool()
    {
        for (auto& thread : m_Threads)
        {
            thread.request_stop();
        }

        // change the generation so every sleeping worker wakes up, sees the stop, and leaves its loop
        m_Generation.fetch_add(1);
        m_Generation.notify_all();

        // joins every thread
        m_Threads.clear();
    }

    void ThreadPool::SubmitJobs(std::span<Job> jobs)
    {
        // skip if jobs is empty
        if (jobs.empty())
        {
            return;
        }

        // submit jobs
        {
            std::lock_guard<std::mutex> lock(m_Mtx);
            std::ranges::move(jobs, std::back_inserter(m_QueuedJobs));
        }

        m_Generation.fetch_add(1);
        if (m_Sleepers.load() > 0)
        {
            m_Generation.notify_all();
        }
    }

    void ThreadPool::Wait(std::atomic<std::size_t>* count)
    {
        while (count->load() != 0)
        {
            if (!TryRunSingleJob())
            {
                CpuRelax();
            }
        }
    }
}
