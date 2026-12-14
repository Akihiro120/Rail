#include "ThreadPool.h"
#include "Rail/Logging.h"
#include <algorithm>
#include <condition_variable>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace Rail
{
    void ThreadPool::CreateThreads(std::size_t num)
    {
        // no point making more threads, we just keep the existing
        if (m_ThreadsCreated)
        {
            return;
        }

        if (num <= 0)
        {
            RAIL_FATAL("Number of worker threads must be a value of 1 or more");
            num = 1;
        }

        if (num > std::thread::hardware_concurrency())
        {
            RAIL_FATAL("Number of requested threads must not exceed hardware limit");
            num = std::min((int)num, (int)std::thread::hardware_concurrency());
        }

        m_NumWorkers = num - 1;
        RAIL_LOG("Thread Pool created with {} threads", m_NumWorkers);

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
                            RAIL_FATAL("Failed to set QoS class");
                        }
#endif

                        for (;;)
                        {
                            Job job;
                            {
                                // sleep until a job is found
                                std::unique_lock<std::mutex> lock(m_Mtx);
                                // if (m_QueuedJobs.empty())
                                // {
                                //     std::this_thread::yield();
                                // }
                                m_CVWork.wait(
                                    lock,
                                    st,
                                    [this]()
                                    {
                                        return !m_QueuedJobs.empty();
                                    }
                                );

                                // this thread must stop, it has been requested
                                if (st.stop_requested())
                                {
                                    break;
                                }

                                // acquire a job
                                job = std::move(m_QueuedJobs.back());
                                m_QueuedJobs.pop_back();
                            }

                            if (job.JobFunction != nullptr)
                            {
                                job.JobFunction(job.Context, job.Index);
                                --*job.Counter;
                            }
                        }
                    }
                )
            );
        }

        m_ThreadsCreated = true;
    }

    ThreadPool::~ThreadPool()
    {
    }

    void ThreadPool::SubmitJobs(std::span<Job> jobs)
    {
        // skip if jobs is empty
        if (jobs.empty())
        {
            return;
        }

        // submit jobs
        std::lock_guard<std::mutex> lock(m_Mtx);
        std::ranges::move(jobs, std::back_inserter(m_QueuedJobs));

        // wake threads
        m_CVWork.notify_all();
    }

    void ThreadPool::Wait(std::atomic<std::size_t>* count)
    {
        // wait until the count is 0
        for (;;)
        {
            if (count->load() == 0)
            {
                break;
            }

            // do jobs until the wait yields
            Job job;
            {
                std::lock_guard<std::mutex> lock(m_Mtx);
                if (!m_QueuedJobs.empty())
                {
                    // acquire a job
                    job = std::move(m_QueuedJobs.back());
                    m_QueuedJobs.pop_back();
                }
            }

            if (job.JobFunction != nullptr)
            {
                job.JobFunction(job.Context, job.Index);
                --*job.Counter;
            }
            else
            {
                std::this_thread::yield();
            }
        }
    }

}
