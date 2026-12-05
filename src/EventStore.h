#pragma once
#include "Event.h"
#include <memory>
#include <typeindex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Rail
{
    template <EventType T> struct Slot
    {
        T Event;
        bool Handled = false;
    };

    struct IBatch
    {
        IBatch() = default;
        virtual ~IBatch() = default;

        virtual void Clear() = 0;
        virtual void Commit() = 0;
    };

    template <EventType T> struct Batch : public IBatch
    {
        std::vector<Slot<T>> Events;
        std::vector<Slot<T>> NextEvents;
        std::vector<Slot<T>> Staging;

        virtual void Clear() override
        {
            Events.clear();
            std::swap(Events, NextEvents);
        }

        void Add(T event)
        {
            Staging.push_back(Slot<T>(std::move(event)));
        }

        void AddNext(T event)
        {
            NextEvents.push_back(Slot<T>(std::move(event)));
        }

        virtual void Commit() override
        {
            Events.insert(
                Events.end(), std::make_move_iterator(Staging.begin()), std::make_move_iterator(Staging.end())
            );
            Staging.clear();
        }
    };

    template <EventType T> class EventRef
    {
    public:
        explicit EventRef(Slot<T>& slot) : m_Slot(&slot)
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
        Slot<T>* m_Slot;
    };

    class EventStore
    {
    public:
        EventStore();
        ~EventStore();

        template <EventType T> Batch<T>& GetOrCreate()
        {
            auto [it, inserted] = m_Batches.try_emplace(typeid(T));
            if (inserted)
            {
                it->second = std::make_unique<Batch<T>>();
            }

            return static_cast<Batch<T>&>(*it->second);
        }

        template <EventType T> void StageBatch()
        {
            m_StagedBatches.insert(std::type_index(typeid(T)));
        }

        void Clear();
        void Commit();

    private:
        std::unordered_map<std::type_index, std::unique_ptr<IBatch>> m_Batches;
        std::unordered_set<std::type_index> m_StagedBatches;
    };
}
