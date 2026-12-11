#pragma once
#include "PortBase.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Station/Station.h"
#include <algorithm>

namespace Rail
{
    template <Concept::IsEvent T> class Output : public PortBase
    {
    public:
        Output(Station* station) : PortBase(PortAccess::Write, typeid(T), Detail::TypeName<T>()), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        virtual void Bind() override
        {
            RAIL_LOG("{} Ports assigned to {}", Detail::TypeName<T>(), p_Station->m_Name);
            // create batch and assign ptr to it
            m_Batch = &p_Station->m_EventStore->GetOrCreateBatch<T>();
            if (!std::ranges::contains(p_Station->m_CommitList, m_Batch))
            {
                p_Station->m_CommitList.push_back(m_Batch);
            }
        }

        void Emit(T&& event, EventOrder order = EventOrder::Continue)
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Produce called before OnAttach?");

            // NOTE: do something with this metadata later
            // event.Meta.Sender = p_Station->m_Name;
            // event.Meta.Tick = 0;

            switch (order)
            {
            case Rail::EventOrder::Continue:
            {
                m_Batch->Stage(std::move(event));
                break;
            }
            case Rail::EventOrder::Defer:
            {
                m_Batch->StageNext(std::move(event));
                break;
            }
            }
        }

    private:
        EventBatch<T>* m_Batch = nullptr;
        Station* p_Station = nullptr;
    };
}
