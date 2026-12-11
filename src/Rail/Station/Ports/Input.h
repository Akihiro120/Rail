#pragma once
#include "PortBase.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Station/Station.h"
#include <ranges>
#include <utility>

namespace Rail
{
    template <Concept::IsEvent T> class Input : public PortBase
    {
    public:
        Input(Station* station) : PortBase(PortAccess::Read, typeid(T), Detail::TypeName<T>()), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        virtual void Bind() override
        {
            // create batch and assign ptr to it
            RAIL_LOG("Ports assigned to {}", p_Station->m_Name);
            m_Batch = &p_Station->m_EventStore->GetOrCreateBatch<T>();
        }

        // immutable view of events
        std::ranges::view auto Observe() const
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Observe called before OnAttach?");

            return std::as_const(*m_Batch)->Unhandled() | std::views::transform(
                                                              [](const EventSlot<T>& e) -> const T&
                                                              {
                                                                  return e.Event;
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
