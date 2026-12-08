#pragma once
#include "Event/EventStore.h"
#include <memory>
#include <ranges>

namespace Rail
{
    class Station
    {
        friend class NetworkRailing;

    public:
        Station() = default;
        virtual ~Station() = default;

        virtual void OnAttach();
        virtual void OnTick();

        bool IsActive() const;
        void Deactivate();
        void Activate();
        void Toggle();

        template <typename T>
        void Produce(T&& event, EventOrder order = EventOrder::Continue)
        {
            m_EventStore->AddEvent(std::forward<T>(event), order);
        }

        template <typename T>
        std::ranges::view auto Dispatch()
        {
            return m_EventStore->Events<T>() |
                   std::views::filter(
                       [](EventSlot<T>& e)
                       {
                           return !e.Handled;
                       }
                   ) |
                   std::views::transform(
                       [](EventSlot<T>& e)
                       {
                           return EventRef<T>(e);
                       }
                   );
        }

    private:
        bool m_Active = true;
        std::shared_ptr<EventStore> m_EventStore;
    };
}
