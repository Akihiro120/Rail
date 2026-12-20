#pragma once
#include "Rail/Logging.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <ranges>
#include <utility>
#include <vector>

namespace Rail
{
    // a slot handle that contains the event itself, and its state(Handled)
    template <typename T>
    struct EventSlot
    {
        T Event;
        bool Handled = false;
        bool PendingHandled = false;

        // where a shared write sorts, its station's add order + 1; every other event is 0
        std::uint32_t Order = 0;
    };

    // an interface for type erasure in storage
    struct IEventBatch
    {
        virtual ~IEventBatch() = default;

        virtual void Clear() = 0;
        virtual void Commit() = 0;
        virtual void Rollback() = 0;
    };

    // this holds the events of a specific type
    template <typename T>
    class EventBatch : public IEventBatch
    {
        friend class EventStore;

    public:
        EventBatch() = default;
        ~EventBatch() = default;

        void Stage(T&& event)
        {
            m_StagedEvents.push_back(
                EventSlot<T>{
                    .Event = std::forward<T>(event),
                    .Handled = false,
                }
            );
        }

        void StageNext(T&& event)
        {
            // the next events dont need to be staged as they are staged until next tick
            m_StagedNextEvents.push_back(
                EventSlot<T>{
                    .Event = std::forward<T>(event),
                    .Handled = false,
                }
            );
        }

        virtual void Clear() override
        {
            // clear events for this end of this tick
            m_CurrentEvents.clear();

            // move the contents of the next events to the current for the next tick
            std::swap(m_CurrentEvents, m_NextEvents);

            // clear so we dont use invalid data
            m_NextEvents.clear();
        }

        virtual void Commit() override
        {
            for (EventSlot<T>& event : m_CurrentEvents)
            {
                event.Handled |= event.PendingHandled;
                event.PendingHandled = false;
            }

            // move the events from Staged into Current
            m_CurrentEvents.insert(
                m_CurrentEvents.end(),
                std::make_move_iterator(m_StagedEvents.begin()),
                std::make_move_iterator(m_StagedEvents.end())
            );

            m_StagedEvents.clear();

            m_NextEvents.insert(
                m_NextEvents.end(),
                std::make_move_iterator(m_StagedNextEvents.begin()),
                std::make_move_iterator(m_StagedNextEvents.end())
            );

            m_StagedNextEvents.clear();
        }

        // commits the events of a shared writer. shared writers of one type run at the same time and finish in any
        // order, so each one's events are put after those of stations added before it, not at the end. anything else
        // in the batch either comes from an earlier station or from a shared writer running alongside this one
        void CommitShared(std::vector<EventSlot<T>>& staged, std::uint32_t order)
        {
            std::lock_guard<std::mutex> lock(m_SharedMutex);

            for (EventSlot<T>& event : staged)
            {
                event.Order = order;
            }

            auto at = std::ranges::upper_bound(m_CurrentEvents, order, {}, &EventSlot<T>::Order);
            m_CurrentEvents.insert(at, std::make_move_iterator(staged.begin()), std::make_move_iterator(staged.end()));
            staged.clear();
        }

        // swaps the current events into `into`, for the network's listeners. the batch is left with none
        void TakeCurrent(std::vector<EventSlot<T>>& into)
        {
            into.clear();
            std::swap(into, m_CurrentEvents);
        }

        virtual void Rollback() override
        {
            for (EventSlot<T>& event : m_CurrentEvents)
            {
                event.PendingHandled = false;
            }

            m_StagedEvents.clear();
            m_StagedNextEvents.clear();
        }

        // whether there are no unhandled events
        bool Empty() const
        {
            return std::ranges::none_of(m_CurrentEvents, IsUnhandled);
        }

        // the number of unhandled events
        std::size_t Size() const
        {
            return std::ranges::count_if(m_CurrentEvents, IsUnhandled);
        }

        std::span<EventSlot<T>> GetCurrentSlots()
        {
            return m_CurrentEvents;
        }

        // read-only queries over the current (committed) events; these never create a batch
        auto Unhandled() const
        {
            return m_CurrentEvents | std::views::filter(IsUnhandled);
        }

        auto Unhandled()
        {
            return m_CurrentEvents | std::views::filter(IsUnhandled);
        }

        // the index-th unhandled event, so it matches Size()
        T& operator[](std::size_t index)
        {
            RAIL_ASSERT(index < Size(), "Event index {} is out of range, there are {}", index, Size());
            return std::ranges::next(Unhandled().begin(), index)->Event;
        }

        const T& operator[](std::size_t index) const
        {
            RAIL_ASSERT(index < Size(), "Event index {} is out of range, there are {}", index, Size());
            return std::ranges::next(Unhandled().begin(), index)->Event;
        }

    private:
        static bool IsUnhandled(const EventSlot<T>& e)
        {
            return !e.Handled;
        }

        std::vector<EventSlot<T>> m_CurrentEvents;
        std::vector<EventSlot<T>> m_NextEvents;

        // this is for events that are added, they will remain staged until committed
        std::vector<EventSlot<T>> m_StagedEvents;
        std::vector<EventSlot<T>> m_StagedNextEvents;

        // shared writers commit from several threads at once
        std::mutex m_SharedMutex;
    };
}
