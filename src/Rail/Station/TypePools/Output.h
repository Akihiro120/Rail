#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/Ticket.h"
#include "Rail/Station/Station.h"
#include <algorithm>

namespace Rail
{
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
}
