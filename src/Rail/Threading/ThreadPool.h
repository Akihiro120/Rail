#pragma once
#include "Rail/Logging.h"
#include "Task.h"
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace Rail
{
    class ThreadPool
    {
    public:
        ThreadPool() : m_NumWorkers(std::max(1, (int)(std::thread::hardware_concurrency() / 2)) - 1)
        {
        }

        void CreateThreads()
        {
            // no point making more threads, we just keep the existing
            if (!m_Threads.empty())
            {
                return;
            }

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

                                if (m_Stop.load())
                                {
                                    break;
                                }

                                Task work;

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
                                    work = std::move(m_QueuedWork.back());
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
        }

        void QueueMultithreadedWork(Task&& task)
        {
            // lock the queue before adding to prevent data races
            std::lock_guard<std::mutex> lock(m_Mtx);
            m_QueuedWork.push_back(std::move(task));
            // RAIL_LOG("Work queued");
        }

        void QueueSingleThreadedWork(Task&& task)
        {
            // lock the queue before adding to prevent data races
            std::lock_guard<std::mutex> lock(m_Mtx);
            m_QueuedMainThreadWork.push_back(task);
            // RAIL_LOG("Work queued");
        }

        void RunWorkOnMainThread()
        {
            // do all single threaded work
            // then help with the rest of the queued work

            for (auto& work : m_QueuedMainThreadWork)
            {
                work();
            }
            m_QueuedMainThreadWork.clear();

            // help with the rest
            for (;;)
            {
                Task work;

                // obtain work
                {
                    std::unique_lock<std::mutex> lock(m_Mtx);
                    if (m_QueuedWork.empty())
                    {
                        break;
                    }

                    // obtain a piece of work
                    work = std::move(m_QueuedWork.back());
                    m_QueuedWork.pop_back();
                    m_NumActiveThreads++;
                }

                // process work
                work();

                // finish work
                {
                    std::lock_guard<std::mutex> lock(m_Mtx);
                    m_NumActiveThreads--;
                }
            }
        }

        void BeginWork()
        {
            // notify threads that theres work
            {

                std::lock_guard<std::mutex> lock(m_Mtx);
                if (!m_QueuedWork.empty())
                {
                    m_CVWork.notify_all();
                }
            }
            RunWorkOnMainThread();
            // RAIL_LOG("Work begin");
        }

        void Wait()
        {
            // wait if and only if theres threaded work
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
        std::vector<Task> m_QueuedWork;
        std::vector<Task> m_QueuedMainThreadWork;

        int m_NumActiveThreads = 0;
        std::atomic<bool> m_Stop{false};
        std::vector<std::jthread> m_Threads;
    };
}
