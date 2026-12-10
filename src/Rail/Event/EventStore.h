#pragma once
#include "Event.h"
#include "EventBatch.h"
#include "Rail/Logging.h"
#include <algorithm>
#include <memory>
#include <span>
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

        template <typename T>
        void AddEvent(T&& event, EventOrder order)
        {
            EventBatch<T>& batch = GetOrCreateBatch<T>();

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

        template <typename T>
        std::vector<EventSlot<T>>& Events()
        {
            EventBatch<T>& batch = GetOrCreateBatch<T>();
            m_StagedBatches.insert(std::type_index(typeid(T)));

            return batch.m_CurrentEvents;
        }

        // read-only view of the current events; empty if the batch doesnt exist
        template <Concept::IsEvent T>
        std::span<const EventSlot<T>> ViewEvents() const
        {
            EventBatch<T>* batch = FindBatch<T>();
            if (!batch)
            {
                return {};
            }

            return batch->m_CurrentEvents;
        }

        // read-only queries over the current (committed) events; these never create a batch
        template <Concept::IsEvent T>
        bool HasUnhandled() const
        {
            return FindUnhandled<T>() != nullptr;
        }

        template <Concept::IsEvent T>
        const T* FindUnhandled() const
        {
            EventBatch<T>* batch = FindBatch<T>();
            if (!batch)
            {
                return nullptr;
            }

            auto it = std::ranges::find_if(
                batch->m_CurrentEvents,
                [](const EventSlot<T>& e)
                {
                    return !e.Handled;
                }
            );

            if (it == batch->m_CurrentEvents.end())
            {
                return nullptr;
            }

            return &it->Event;
        }

        // returns a single event regardless of Handled-ness
        template <Concept::IsEvent T>
        const T* GetFirst() const
        {
            EventBatch<T>* batch = FindBatch<T>();
            if (!batch || batch->m_CurrentEvents.empty())
            {
                return nullptr;
            }

            return &batch->m_CurrentEvents.front().Event;
        }

        template <Concept::IsEvent T>
        std::size_t Count() const
        {
            EventBatch<T>* batch = FindBatch<T>();
            if (!batch)
            {
                return 0;
            }

            return static_cast<std::size_t>(std::ranges::count_if(
                batch->m_CurrentEvents,
                [](const EventSlot<T>& e)
                {
                    return !e.Handled;
                }
            ));
        }

        void Clear();
        void ClearStaged();
        void CommitEvents();

        void SetTick(std::uint64_t tick);
        std::uint64_t GetTick();

    private:
        template <typename T>
        EventBatch<T>& GetOrCreateBatch()
        {
            auto [it, inserted] = m_EventBatch.try_emplace(std::type_index(typeid(T)));
            if (inserted)
            {
                it->second = std::make_unique<EventBatch<T>>();
                RAIL_INFO("New event batch created");
            }

            return static_cast<EventBatch<T>&>(*it->second);
        }

        // const lookup: the store's const-ness does not extend to the batches it owns
        template <typename T>
        EventBatch<T>* FindBatch() const
        {
            auto it = m_EventBatch.find(std::type_index(typeid(T)));
            if (it == m_EventBatch.end())
            {
                return nullptr;
            }

            return static_cast<EventBatch<T>*>(it->second.get());
        }

        std::unordered_map<std::type_index, std::unique_ptr<IEventBatch>> m_EventBatch;
        std::unordered_set<std::type_index> m_StagedBatches;

        std::uint64_t m_CurrentTick = 0;
    };
}
