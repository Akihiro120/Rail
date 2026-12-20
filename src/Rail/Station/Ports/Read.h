#pragma once
#include "PortBase.h"
#include "Rail/Details/ParallelGuard.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Event/EventIterator.h"
#include "Rail/Station/Station.h"
#include "Rail/Threading/ParallelFor.h"
#include <concepts>
#include <exception>
#include <mutex>
#include <ranges>
#include <span>
#include <utility>

namespace Rail
{

    template <Concept::IsEvent T>
    class Read : public PortBase
    {
    public:
        Read(Station* station) : PortBase(PortAccess::Read, typeid(T), Detail::TypeName<T>()), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        virtual void Bind() override
        {
            // create batch and assign ptr to it
            m_Batch = &p_Station->m_EventStore->GetOrCreateBatch<T>();
        }

        // immutable view of events
        std::ranges::view auto Observe() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Observe called before OnAttach?");

            return std::as_const(m_Batch)->Unhandled() | std::views::transform(
                                                             [](const EventSlot<T>& e) -> const T&
                                                             {
                                                                 return e.Event;
                                                             }
                                                         );
        }

        template <typename Func>
        struct ObserverParallelState
        {
            Func& fn;
            std::span<EventSlot<T>> slots;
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

            ObserverParallelState<Func>* state = static_cast<ObserverParallelState<Func>*>(context);

            try
            {
                std::size_t start = chunkIndex * state->chunkSize;
                std::size_t end = std::min(start + state->chunkSize, state->slots.size());

                Detail::ParallelGuard guard;
                for (std::size_t i = start; i < end; i++)
                {
                    EventSlot<T>& slot = state->slots[i];
                    if (!slot.Handled)
                    {
                        // the function can also take the chunk index, which no other thread uses at the same time
                        if constexpr (std::invocable<Func&, const T&, std::size_t>)
                        {
                            (state->fn)(std::as_const(slot.Event), chunkIndex);
                        }
                        else
                        {
                            (state->fn)(std::as_const(slot.Event));
                        }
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
            auto [numChunks, chunkSize] = CalculateChunkCount(m_Batch->GetCurrentSlots().size(), reqSize);
            auto state = ObserverParallelState<Func>{
                .fn = func,
                .slots = m_Batch->GetCurrentSlots(),
                .chunkSize = chunkSize,
            };

            ParallelFor(
                tick,
                m_Batch->GetCurrentSlots().size(),
                numChunks,
                Job{
                    .JobFunction = ParallelPerEvent<Func>,
                    .Context = &state,
                    .Index = 0,
                }
            );

            if (state.Exceptions != nullptr)
            {
                std::rethrow_exception(state.Exceptions);
            }
        }

        // the port is a range of its unhandled events: for (const T& event : m_In)
        EventIterator<T, false> begin() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "begin called before OnAttach?");

            std::span<EventSlot<T>> slots = m_Batch->GetCurrentSlots();
            return EventIterator<T, false>(slots.data(), slots.data() + slots.size());
        }

        EventIterator<T, false> end() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "end called before OnAttach?");

            std::span<EventSlot<T>> slots = m_Batch->GetCurrentSlots();
            return EventIterator<T, false>(slots.data() + slots.size(), slots.data() + slots.size());
        }

        // the most recent unhandled event, or nullptr if there are none
        const T* Latest() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Latest called before OnAttach?");

            const T* latest = nullptr;
            for (const T& event : Observe())
            {
                latest = &event;
            }

            return latest;
        }

        // the only unhandled event, for types that are emitted once per tick
        const T& Single() const
        {
            RAIL_ASSERT(Size() == 1, "Only one of '{}' can exist, but there are {}", Detail::TypeName<T>(), Size());
            return *Latest();
        }

        // whether there are no unhandled events
        bool Empty() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Empty called before OnAttach?");

            return m_Batch->Empty();
        }

        // the number of unhandled events
        std::size_t Size() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Size called before OnAttach?");

            return m_Batch->Size();
        }

        // the index-th unhandled event, so it matches Size()
        const T& operator[](std::size_t index) const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "operator[] called before OnAttach?");

            return std::as_const(*m_Batch)[index];
        }

    private:
        EventBatch<T>* m_Batch = nullptr;
        Station* p_Station = nullptr;
    };
}
