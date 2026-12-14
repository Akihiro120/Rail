#pragma once
#include "PortBase.h"
#include "Rail/Details/ParallelGuard.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Station/Station.h"
#include <algorithm>

namespace Rail
{
    template <Concept::IsEvent T>
    class WriteDefer : public PortBase
    {
    public:
        WriteDefer(Station* station)
            : PortBase(PortAccess::WriteDefer, typeid(T), Detail::TypeName<T>()), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        virtual void Bind() override
        {
            // create batch and assign ptr to it
            m_Batch = &p_Station->m_EventStore->GetOrCreateBatch<T>();
            if (!std::ranges::contains(p_Station->m_CommitList, m_Batch))
            {
                p_Station->m_CommitList.push_back(m_Batch);
            }
        }

        void Emit(T&& event)
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Produce called before OnAttach?");
            RAIL_ASSERT(!Detail::t_InParallelLoop, "Emit called inside a parallel loop");

            // NOTE: do something with this metadata later
            // event.Meta.Sender = p_Station->m_Name;
            // event.Meta.Tick = 0;

            m_Batch->StageNext(std::move(event));
        }

    private:
        EventBatch<T>* m_Batch = nullptr;
        Station* p_Station = nullptr;
    };
}
