#pragma once
#include "Rail/Details/ParallelGuard.h"
#include "Rail/Logging.h"
#include "Rail/Station/TickContext.h"
#include "Rail/Threading/ParallelFor.h"
#include <algorithm>
#include <concepts>
#include <exception>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace Rail
{
    template <typename T>
    class Data
    {
    public:
        Data()
        {
        }

        void Add(T data)
        {
            RAIL_ASSERT(!m_Looping, "Cannot modify internal vector whilst in parallel");
            m_Data.push_back(std::move(data));
        }

        template <typename... Args>
        void Emplace(Args&&... args)
        {
            RAIL_ASSERT(!m_Looping, "Cannot modify internal vector whilst in parallel");
            m_Data.emplace_back(std::forward<Args>(args)...);
        }

        void Remove(std::size_t index)
        {
            RAIL_ASSERT(!m_Looping, "Cannot modify internal vector whilst in parallel");
            m_Data.erase(m_Data.begin() + index);
        }

        template <typename Pred>
        void RemoveIf(Pred&& pred)
        {
            RAIL_ASSERT(!m_Looping, "Cannot modify internal vector whilst in parallel");
            std::erase_if(m_Data, std::forward<Pred>(pred));
        }

        void Reserve(std::size_t size)
        {
            RAIL_ASSERT(!m_Looping, "Cannot modify internal vector whilst in parallel");
            m_Data.reserve(size);
        }

        void Clear()
        {
            RAIL_ASSERT(!m_Looping, "Cannot modify internal vector whilst in parallel");
            m_Data.clear();
        }

        std::size_t Size() const
        {
            return m_Data.size();
        }

        bool Empty() const
        {
            return m_Data.empty();
        }

        const T& operator[](std::size_t index) const
        {
            return m_Data[index];
        }

        T& operator[](std::size_t index)
        {
            return m_Data[index];
        }

        auto begin()
        {
            return m_Data.begin();
        }

        auto end()
        {
            return m_Data.end();
        }

        auto begin() const
        {
            return m_Data.begin();
        }

        auto end() const
        {
            return m_Data.end();
        }

        // parallel
        template <typename Func>
        struct DataParallelState
        {
            Func& fn;
            std::span<T> slots;
            std::size_t chunkSize;
            std::mutex ExeceptionMutex;
            std::exception_ptr Exceptions;
        };

        template <typename Func>
        static void ParallelPerEvent(void* context, std::size_t chunkIndex)
        {

            if (context == nullptr)
            {
                return;
            }

            DataParallelState<Func>* state = static_cast<DataParallelState<Func>*>(context);

            try
            {
                std::size_t start = chunkIndex * state->chunkSize;
                std::size_t end = std::min(start + state->chunkSize, state->slots.size());

                Detail::ParallelGuard guard;
                for (std::size_t i = start; i < end; i++)
                {
                    T& slot = state->slots[i];
                    // the function can also take the chunk index, which no other thread uses at the same time
                    if constexpr (std::invocable<Func&, T&, std::size_t>)
                    {
                        (state->fn)(slot, chunkIndex);
                    }
                    else
                    {
                        (state->fn)(slot);
                    }
                }
            }
            catch (...)
            {
                std::lock_guard<std::mutex> lock(state->ExeceptionMutex);
                if (!state->Exceptions)
                {
                    state->Exceptions = std::current_exception();
                }

                return;
            }
        }

        // parallel
        template <typename Func>
        void ParallelForEach(const TickContext& tick, std::size_t reqSize, Func&& func)
        {
            RAIL_ASSERT(!m_Looping, "Cannot modify internal vector whilst in parallel");

            auto [numChunks, chunkSize] = CalculateChunkCount(m_Data.size(), reqSize);
            auto state = DataParallelState<Func>{
                .fn = func,
                .slots = m_Data,
                .chunkSize = chunkSize,
            };

            m_Looping = true;
            ParallelFor(
                tick,
                m_Data.size(),
                numChunks,
                Job{
                    .JobFunction = ParallelPerEvent<Func>,
                    .Context = &state,
                    .Index = 0,
                }
            );
            m_Looping = false;

            if (state.Exceptions != nullptr)
            {
                std::rethrow_exception(state.Exceptions);
            }
        }

    private:
        std::vector<T> m_Data;
        bool m_Looping = false;
    };
}
