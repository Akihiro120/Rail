#pragma once
#include "Rail/Logging.h"
#include <algorithm>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace Rail
{
    class ThreadPool
    {
    public:
        ThreadPool() : m_NumWorkers(std::max(1, (int)(std::thread::hardware_concurrency() / 2)))
        {
        }

        void CreateThreads()
        {
            m_Threads.clear();

            // create threads
            for (int i = 0; i < m_NumWorkers; i++)
            {
                m_Threads.emplace_back(
                    std::jthread(
                        [&](std::stop_token st)
                        {
                            for (;;)
                            {

                                if (m_Stop.load())
                                {
                                    break;
                                }

                                std::function<void()> work;

                                // obtain work
                                {
                                    std::unique_lock<std::mutex> lock(m_Mtx);

                                    // sleep until awakened, and theres work
                                    m_CVWork.wait(
                                        lock,
                                        st,
                                        [&]()
                                        {
                                            return !m_QueuedWork.empty();
                                        }
                                    );

                                    if (st.stop_requested())
                                    {
                                        break;
                                    }

                                    // obtain a piece of work
                                    work = m_QueuedWork.back();
                                    m_QueuedWork.pop_back();
                                    m_NumActiveThreads++;
                                }

                                // process work
                                work();

                                // finish work
                                {
                                    std::lock_guard<std::mutex> lock(m_Mtx);
                                    m_NumActiveThreads--;

                                    if (m_NumActiveThreads == 0 && m_QueuedWork.empty())
                                    {
                                        // theres no more work, we can continue
                                        m_CVFinished.notify_all();
                                    }
                                }
                            }
                        }
                    )
                );
            }
        }

        ~ThreadPool()
        {
            Stop();
        }

        void SetNumWorkers(std::size_t num)
        {
            m_NumWorkers = num;

            if (num <= 0)
            {
                RAIL_FATAL("Number of worker threads must be a value of 0 or more");
                return;
            }

            if (num > std::thread::hardware_concurrency())
            {
                RAIL_FATAL("Number of requested threads must not exceed hardware limit");
                m_NumWorkers = std::max((int)num, (int)std::thread::hardware_concurrency());
            }
        }

        void QueueWork(std::function<void()> work)
        {
            // lock the queue before adding to prevent data races
            std::lock_guard<std::mutex> lock(m_Mtx);
            m_QueuedWork.push_back(work);
            // RAIL_LOG("Work queued");
        }

        void BeginWork()
        {
            // notify threads that theres work
            m_CVWork.notify_all();
            // RAIL_LOG("Work begin");
        }

        void Wait()
        {
            // essentially block the main thread until the work is finished
            // m_CVFinished will notify us if work is complete
            std::unique_lock<std::mutex> lock(m_Mtx);
            m_CVFinished.wait(
                lock,
                [&]()
                {
                    return m_QueuedWork.empty() && m_NumActiveThreads == 0;
                }
            );

            // std::cout << "Work finished" << std::endl;
        }

        void Stop()
        {
            m_Stop.store(true);
            m_CVWork.notify_all();
        }

    private:
        std::size_t m_NumWorkers;

        // work
        std::mutex m_Mtx;
        std::condition_variable_any m_CVWork;
        std::condition_variable m_CVFinished;
        // std::condition_variable m_CVStop;
        std::vector<std::function<void()>> m_QueuedWork;

        int m_NumActiveThreads = 0;
        std::atomic<bool> m_Stop{false};
        std::vector<std::jthread> m_Threads;
    };
}
