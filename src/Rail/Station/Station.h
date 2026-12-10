#pragma once
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Event/Ticket.h"
#include "Rail/Station/TickContext.h"
#include "Rail/Station/TypeList.h"
#include <algorithm>
#include <concepts>
#include <memory>
#include <ranges>
#include <vector>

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
            RAIL_ASSERT(
                m_DeclaresWrites && std::ranges::contains(m_Writes, typeid(T), &DeclaredType::TypeIndex),
                "{} produces {} without declaring it in Writes",
                m_Name,
                Detail::TypeName<T>()
            );

            event.Sender = m_Name;
            event.Tick = m_EventStore->GetTick();
            m_EventStore->AddEvent<T>(std::move(event.Data), order);
        }

        // mutable view of events
        template <Concept::IsEvent T>
        std::ranges::view auto Dispatch()
        {
            RAIL_ASSERT(m_EventStore, "Dispatch called before OnAttach?");
            RAIL_ASSERT(
                m_DeclaresReads && std::ranges::contains(m_Reads, typeid(T), &DeclaredType::TypeIndex),
                "{} dispatched {} without declaring it in Reads",
                m_Name,
                Detail::TypeName<T>()
            );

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
            RAIL_ASSERT(
                m_DeclaresReads && std::ranges::contains(m_Reads, typeid(T), &DeclaredType::TypeIndex),
                "{} observes {} without declaring it in Reads",
                m_Name,
                Detail::TypeName<T>()
            );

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

        bool m_DeclaresReads = false;
        bool m_DeclaresWrites = false;
        std::vector<DeclaredType> m_Reads;
        std::vector<DeclaredType> m_Writes;
    };

    namespace Concept
    {
        template <typename T>
        concept IsStation = std::derived_from<T, ::Rail::Station>;
    }
}
