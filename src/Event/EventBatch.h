#pragma once
#include <iterator>
#include <utility>
#include <vector>

namespace Rail
{
    // a slot handle that contains the event itself, and its state(Handled)
    template <typename T> struct EventSlot
    {
        T Event;
        bool Handled = false;
        bool PendingHandled = false;
    };

    // an interface for type erasure in storage
    struct IEventBatch
    {
        virtual ~IEventBatch() = default;

        virtual void Clear() = 0;
        virtual void Commit() = 0;
        virtual void ClearStaged() = 0;
    };

    // this holds the events of a specific type
    template <typename T> class EventBatch : public IEventBatch
    {
        friend class EventStore;

    public:
        EventBatch() = default;
        ~EventBatch() = default;

        void AddEvent(T&& event)
        {
            // move the event, we dont want to copy expensive data
            // TEST: add this as a test to ensure events arent copied at any stage, and are only moved
            // NOTE: we only want to move data that is unowned, if the data is owned then just copy it
            // NOTE: we want to convert const T&, to just T for storage
            m_StagedEvents.push_back(
                EventSlot<T>{
                    .Event = std::forward<T>(event),
                    .Handled = false,
                }
            );
        }

        void AddNextEvent(T&& event)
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
            m_CurrentEvents = std::move(m_NextEvents);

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

        virtual void ClearStaged() override
        {
            for (EventSlot<T>& event : m_CurrentEvents)
            {
                event.PendingHandled = false;
            }

            m_StagedEvents.clear();
            m_StagedNextEvents.clear();
        }

    private:
        std::vector<EventSlot<T>> m_CurrentEvents;
        std::vector<EventSlot<T>> m_NextEvents;

        // this is for events that are added, they will remain staged until committed
        std::vector<EventSlot<T>> m_StagedEvents;
        std::vector<EventSlot<T>> m_StagedNextEvents;
    };
}
