#pragma once
#include "Logging.h"
#include <memory>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace Rail
{
    // a slot handle that contains the event itself, and its state(Handled)
    template <typename T>
    struct EventSlot
    {
        T Event;
        bool Handled = false;
    };

    // an interface for type erasure in storage
    struct IEventBatch
    {
        virtual ~IEventBatch() = default;

        virtual void Clear() = 0;
        virtual void Commit() = 0;
    };

    // this holds the events of a specific type
    template <typename T>
    class EventBatch : public IEventBatch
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
            m_NextEvents.push_back(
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
            // move the events from Staged into Current
            m_CurrentEvents.insert(
                m_CurrentEvents.end(),
                std::make_move_iterator(m_StagedEvents.begin()),
                std::make_move_iterator(m_StagedEvents.end())
            );

            m_StagedEvents.clear();
        }

    private:
        std::vector<EventSlot<T>> m_CurrentEvents;
        std::vector<EventSlot<T>> m_NextEvents;

        // this is for events that are added, they will remain staged until committed
        std::vector<EventSlot<T>> m_StagedEvents;
    };

    template <typename T>
    class EventRef
    {
    public:
        EventRef(EventSlot<T>& slot) : m_Slot(&slot)
        {
        }

        operator const T&() const
        {
            return m_Slot->Event;
        }
        const T& operator*() const
        {
            return m_Slot->Event;
        }
        const T* operator->() const
        {
            return &m_Slot->Event;
        }

        void Handle() const
        {
            m_Slot->Handled = true;
        }

        T& Mutable() const
        {
            return m_Slot->Event;
        }

    private:
        EventSlot<T>* m_Slot;
    };

    enum class EventOrder
    {
        Continue,
        Defer
    };

    // this handles events, its manipulation, and how its stored
    class EventStore
    {
    public:
        EventStore() = default;
        ~EventStore() = default;

        // delete copy assignment and constructor
        EventStore(const EventStore&) = delete;
        EventStore& operator=(const EventStore&) = delete;

        // delete move assignment and constructor
        EventStore(EventStore&&) = delete;
        EventStore operator=(EventStore&&) = delete;

        template <typename T>
        void AddEvent(T&& event, EventOrder order)
        {
            // check if the batch exists
            auto [it, inserted] = m_EventBatch.try_emplace(std::type_index(typeid(T)));
            if (inserted)
            {
                it->second = std::make_unique<EventBatch<T>>();
                RAIL_INFO("New event batch created");
            }

            EventBatch<T>& batch = static_cast<EventBatch<T>&>(*it->second);

            switch (order)
            {
            case EventOrder::Continue:
                batch.AddEvent(std::forward<T>(event));
                break;
            case EventOrder::Defer:
                batch.AddNextEvent(std::forward<T>(event));
                break;
            }
        }

        template <typename T>
        std::vector<EventSlot<T>>& Events()
        {
            auto [it, inserted] = m_EventBatch.try_emplace(std::type_index(typeid(T)));
            if (inserted)
            {
                it->second = std::make_unique<EventBatch<T>>();
                RAIL_INFO("New event batch created");
            }

            EventBatch<T>& batch = static_cast<EventBatch<T>&>(*it->second);

            return batch.m_CurrentEvents;
        }

        void Clear();
        void CommitEvents();

    private:
        std::unordered_map<std::type_index, std::unique_ptr<IEventBatch>> m_EventBatch;
    };
}
