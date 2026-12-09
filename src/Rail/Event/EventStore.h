#pragma once
#include "EventBatch.h"
#include "Rail/Logging.h"
#include <typeindex>
#include <unordered_map>
#include <unordered_set>

namespace Rail
{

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
        EventStore& operator=(EventStore&&) = delete;

        template <typename T> void AddEvent(T&& event, EventOrder order)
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

            m_StagedBatches.insert(std::type_index(typeid(T)));
        }

        template <typename T> std::vector<EventSlot<T>>& Events()
        {
            auto [it, inserted] = m_EventBatch.try_emplace(std::type_index(typeid(T)));
            if (inserted)
            {
                it->second = std::make_unique<EventBatch<T>>();
                RAIL_INFO("New event batch created");
            }

            EventBatch<T>& batch = static_cast<EventBatch<T>&>(*it->second);
            m_StagedBatches.insert(std::type_index(typeid(T)));

            return batch.m_CurrentEvents;
        }

        void Clear();
        void ClearStaged();
        void CommitEvents();

    private:
        std::unordered_map<std::type_index, std::unique_ptr<IEventBatch>> m_EventBatch;
        std::unordered_set<std::type_index> m_StagedBatches;
    };
}
