#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Event/Ticket.h"
#include <concepts>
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

    protected:
        template <Concept::IsEvent T> void Produce(Ticket<T>&& event, EventOrder order = EventOrder::Continue)
        {
            RAIL_ASSERT(m_EventStore, "Produce called before OnAttach?");

            m_EventStore->AddEvent<T>(std::move(event.data), order);
        }

        template <Concept::IsEvent T> std::ranges::view auto Dispatch()
        {
            RAIL_ASSERT(m_EventStore, "Dispatch called before OnAttach?");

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

    namespace Concept
    {
        template <typename T>
        concept IsStation = std::derived_from<T, ::Rail::Station>;
    }
}
