#pragma once
#include "EventBatch.h"
#include "Rail/Logging.h"
#include <memory>
#include <typeindex>
#include <unordered_map>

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
        EventStore();
        ~EventStore();

        // delete copy assignment and constructor
        EventStore(const EventStore&) = delete;
        EventStore& operator=(const EventStore&) = delete;

        // delete move assignment and constructor
        EventStore(EventStore&&) = delete;
        EventStore& operator=(EventStore&&) = delete;

        template <typename T> EventBatch<T>& GetOrCreateBatch()
        {
            auto [it, inserted] = m_EventBatch.try_emplace(std::type_index(typeid(T)));
            if (inserted)
            {
                it->second = std::make_unique<EventBatch<T>>();
                RAIL_INTERNAL_LOG("New event batch created");
            }

            return static_cast<EventBatch<T>&>(*it->second);
        }

        void Clear();

    private:
        std::unordered_map<std::type_index, std::unique_ptr<IEventBatch>> m_EventBatch;
    };
}
