#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Event/Ticket.h"
#include "Rail/Station/Station.h"
#include <algorithm>
#include <ranges>

namespace Rail
{
    // typed ports
    template <Concept::IsEvent T> class Input
    {
    public:
        Input(Station* station) : p_Station(station)
        {
            // add to stations read pool
            station->m_DeclaresReads = true;
            station->m_Reads.push_back(
                Rail::DeclaredType{
                    .EventName = Detail::TypeName<T>(),
                    .TypeIndex = typeid(T),
                }
            );
        }

        // a port belongs to exactly one station, which is never copied or moved
        Input(const Input&) = delete;
        Input& operator=(const Input&) = delete;

        Input(Input&&) = delete;
        Input& operator=(Input&&) = delete;

        // mutable view of events
        std::ranges::view auto Dispatch()
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Dispatch called before OnAttach?");
            RAIL_ASSERT(
                p_Station->m_DeclaresReads &&
                    std::ranges::contains(p_Station->m_Reads, typeid(T), &DeclaredType::TypeIndex),
                "{} dispatched {} without declaring it in Reads",
                p_Station->m_Name,
                Detail::TypeName<T>()
            );

            return p_Station->m_EventStore->Events<T>() |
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
        std::ranges::view auto Observe() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Observe called before OnAttach?");
            RAIL_ASSERT(
                p_Station->m_DeclaresReads &&
                    std::ranges::contains(p_Station->m_Reads, typeid(T), &DeclaredType::TypeIndex),
                "{} observes {} without declaring it in Reads",
                p_Station->m_Name,
                Detail::TypeName<T>()
            );

            return p_Station->m_EventStore->ViewEvents<T>() |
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

        bool HasEvents() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "HasEvents called before OnAttach?");

            return p_Station->m_EventStore->HasUnhandled<T>();
        }

        // returns number of unhandled events
        std::size_t Count() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Count called before OnAttach?");

            return p_Station->m_EventStore->Count<T>();
        }

    private:
        Station* p_Station = nullptr;
    };

    template <Concept::IsEvent T> class Output
    {
    public:
        Output(Station* station) : p_Station(station)
        {
            // add to stations read pool
            station->m_DeclaresWrites = true;
            station->m_Writes.push_back(
                Rail::DeclaredType{
                    .EventName = Detail::TypeName<T>(),
                    .TypeIndex = typeid(T),
                }
            );
        }

        // a port belongs to exactly one station, which is never copied or moved
        Output(const Output&) = delete;
        Output& operator=(const Output&) = delete;

        Output(Output&&) = delete;
        Output& operator=(Output&&) = delete;

        void Produce(Ticket<T>&& event, EventOrder order = EventOrder::Continue)
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Produce called before OnAttach?");
            RAIL_ASSERT(
                p_Station->m_DeclaresWrites &&
                    std::ranges::contains(p_Station->m_Writes, typeid(T), &DeclaredType::TypeIndex),
                "{} produces {} without declaring it in Writes",
                p_Station->m_Name,
                Detail::TypeName<T>()
            );

            event.Sender = p_Station->m_Name;
            event.Tick = p_Station->m_EventStore->GetTick();
            p_Station->m_EventStore->AddEvent<T>(std::move(event.Data), order);
        }

    private:
        Station* p_Station = nullptr;
    };

    // macros
}

// Rail::Input<PressedKeyEvent> m_KeyEvents{this};
// Rail::Output<Rail::NetworkEvents::Exit> m_NetworkEvents{this};

#define RAIL_INPUT(name, ...)                                                                                          \
    Rail::Input<__VA_ARGS__> name                                                                                      \
    {                                                                                                                  \
        this                                                                                                           \
    }
#define RAIL_OUTPUT(name, ...)                                                                                         \
    Rail::Output<__VA_ARGS__> name                                                                                     \
    {                                                                                                                  \
        this                                                                                                           \
    }
