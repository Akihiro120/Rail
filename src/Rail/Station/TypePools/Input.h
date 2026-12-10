#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Station/Station.h"
#include <algorithm>
#include <ranges>

namespace Rail
{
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
}
