#pragma once
#include "PortBase.h"
#include "Rail/Details/ParallelGuard.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Event/EventBatch.h"
#include "Rail/Event/EventIterator.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Station/Station.h"
#include "Rail/Threading/ParallelFor.h"
#include <algorithm>
#include <concepts>
#include <exception>
#include <ranges>
#include <span>

namespace Rail
{
    // read-only events (RAIL_READ_ONLY) can't have a modify port
    template <Concept::IsModifiableEvent T>
    class Modify : public PortBase
    {
    public:
        Modify(Station* station) : PortBase(PortAccess::Modify, typeid(T), Detail::TypeName<T>()), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        virtual void Bind() override
        {
            // create batch and assign ptr to it
            m_Batch = &p_Station->m_EventStore->GetOrCreateBatch<T>();
            if (!std::ranges::contains(p_Station->m_CommitList, m_Batch))
            {
                p_Station->m_CommitList.push_back(m_Batch);
            }
            // p_Station->m_Ports.push_back(this);
        }

        // mutable view of events
        std::ranges::view auto Dispatch()
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Dispatch called before OnAttach?");

            return m_Batch->Unhandled() | std::views::transform(
                                              [](EventSlot<T>& e) -> EventRef<T>
                                              {
                                                  return EventRef<T>(e);
                                              }
                                          );
        }

        // the port is a range of its unhandled events: for (auto event : m_In), each an EventRef<T>
        EventIterator<T, true> begin()
        {
            RAIL_ASSERT(p_Station->m_EventStore, "begin called before OnAttach?");

            std::span<EventSlot<T>> slots = m_Batch->GetCurrentSlots();
            return EventIterator<T, true>(slots.data(), slots.data() + slots.size());
        }

        EventIterator<T, true> end()
        {
            RAIL_ASSERT(p_Station->m_EventStore, "end called before OnAttach?");

            std::span<EventSlot<T>> slots = m_Batch->GetCurrentSlots();
            return EventIterator<T, true>(slots.data() + slots.size(), slots.data() + slots.size());
        }

        template <typename Func>
        struct DispatcherParallelState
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

            DispatcherParallelState<Func>* state = static_cast<DispatcherParallelState<Func>*>(context);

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
                        if constexpr (std::invocable<Func&, EventRef<T>, std::size_t>)
                        {
                            (state->fn)(EventRef<T>(slot), chunkIndex);
                        }
                        else
                        {
                            (state->fn)(EventRef<T>(slot));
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
            auto state = DispatcherParallelState<Func>{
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

    private:
        EventBatch<T>* m_Batch = nullptr;
        Station* p_Station = nullptr;
    };
}
