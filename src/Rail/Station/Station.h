#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Event/Ticket.h"
#include "Rail/Station/TickContext.h"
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
        virtual void OnDetach();
        virtual void OnTick(TickContext tick);

        bool IsActive() const;
        void Deactivate();
        void Activate();
        void Toggle();

        std::string_view GetName() const;

    protected:
        template <Concept::IsEvent T>
        void Produce(Ticket<T>&& event, EventOrder order = EventOrder::Continue)
        {
            RAIL_ASSERT(m_EventStore, "Produce called before OnAttach?");

            event.Sender = m_Name;
            event.Tick = m_EventStore->GetTick();
            m_EventStore->AddEvent<T>(std::move(event.data), order);
        }

        // mutable view of events
        template <Concept::IsEvent T>
        std::ranges::view auto Dispatch()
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
                       [](EventSlot<T>& e) -> EventRef<T>
                       {
                           return EventRef<T>(e);
                       }
                   );
        }

        // immutable view of events
        template <Concept::IsEvent T>
        std::ranges::view auto Observe() const
        {
            RAIL_ASSERT(m_EventStore, "Observe called before OnAttach?");

            return m_EventStore->ViewEvents<T>() |
                   std::views::filter(
                       [](const EventSlot<T>& e)
                       {
                           return !e.Handled;
                       }
                   ) |
                   // we return const T* instead of EventRef, is because theres no point
                   std::views::transform(
                       [](const EventSlot<T>& e) -> const T*
                       {
                           return &e.Event;
                       }
                   );
        }

        template <Concept::IsEvent T>
        bool HasEvents() const
        {
            RAIL_ASSERT(m_EventStore, "HasEvents called before OnAttach?");

            return m_EventStore->HasUnhandled<T>();
        }

        // returns number of unhandled events
        template <Concept::IsEvent T>
        std::size_t Count() const
        {
            RAIL_ASSERT(m_EventStore, "Count called before OnAttach?");

            return m_EventStore->Count<T>();
        }

    private:
        std::string_view m_Name;
        bool m_Active = true;
        std::shared_ptr<EventStore> m_EventStore;
    };

    namespace Concept
    {
        template <typename T>
        concept IsStation = std::derived_from<T, ::Rail::Station>;
    }
}
