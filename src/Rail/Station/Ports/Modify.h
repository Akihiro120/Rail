#pragma once
#include "PortBase.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Event/EventBatch.h"
#include "Rail/Event/EventRef.h"
#include "Rail/Station/Station.h"
#include <algorithm>
#include <ranges>

namespace Rail
{
    template <Concept::IsEvent T> class Modify : public PortBase
    {
    public:
        Modify(Station* station) : PortBase(PortAccess::Modify, typeid(T), Detail::TypeName<T>()), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        virtual void Bind() override
        {
            // create batch and assign ptr to it
            RAIL_LOG("Ports assigned to {}", p_Station->m_Name);
            m_Batch = &p_Station->m_EventStore->GetOrCreateBatch<T>();
            if (!std::ranges::contains(p_Station->m_CommitList, m_Batch))
            {
                p_Station->m_CommitList.push_back(m_Batch);
            }
            // p_Station->m_Ports.push_back(this);
        }

        // mutable view of events
        std::ranges::view auto Dispatch()
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Dispatch called before OnAttach?");

            return m_Batch->Unhandled() | std::views::transform(
                                              [](EventSlot<T>& e) -> EventRef<T>
                                              {
                                                  return EventRef<T>(e);
                                              }
                                          );
        }

        bool Any() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "HasEvents called before OnAttach?");

            return m_Batch->Any();
        }

        // returns number of unhandled events
        std::size_t Count() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Count called before OnAttach?");

            return m_Batch->Count();
        }

    private:
        EventBatch<T>* m_Batch = nullptr;
        Station* p_Station = nullptr;
    };
}
