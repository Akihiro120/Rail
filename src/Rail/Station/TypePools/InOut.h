#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Station/Station.h"
#include <algorithm>
#include <ranges>

namespace Rail
{
    template <Concept::IsEvent T> class InOut
    {
    public:
        InOut(Station* station) : p_Station(station)
        {
            // add to stations read pool
            station->m_DeclaresReads = true;
            station->m_Reads.push_back(
                Rail::DeclaredType{
                    .EventName = Detail::TypeName<T>(),
                    .TypeIndex = typeid(T),
                }
            );

            station->m_DeclaresWrites = true;
            station->m_Writes.push_back(
                Rail::DeclaredType{
                    .EventName = Detail::TypeName<T>(),
                    .TypeIndex = typeid(T),
                }
            );
        }

        // a port belongs to exactly one station, which is never copied or moved
        InOut(const InOut&) = delete;
        InOut& operator=(const InOut&) = delete;

        InOut(InOut&&) = delete;
        InOut& operator=(InOut&&) = delete;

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

            // dispatch allows for writes too, so declare that
            RAIL_ASSERT(
                p_Station->m_DeclaresWrites &&
                    std::ranges::contains(p_Station->m_Writes, typeid(T), &DeclaredType::TypeIndex),
                "{} dispatched {} without declaring it in Writes",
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
