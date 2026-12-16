#pragma once
#include "PortBase.h"
#include "Rail/Details/ParallelGuard.h"
#include "Rail/Details/TypeName.h"
#include "Rail/Event/Event.h"
#include "Rail/Event/EventBatch.h"
#include "Rail/Station/Station.h"
#include <algorithm>
#include <vector>

namespace Rail
{
    // like Write, but stations that only share-write the same type don't wait for each other. their events still end
    // up in the order the stations were added, as if they had run one at a time
    template <Concept::IsEvent T>
    class WriteShared : public PortBase, public IEventBatch
    {
    public:
        WriteShared(Station* station)
            : PortBase(PortAccess::WriteShared, typeid(T), Detail::TypeName<T>()), p_Station(station)
        {
            station->m_Ports.push_back(this);
        }

        ~WriteShared() override
        {
            // the station rolls back its commit list when it is destroyed, after this port is already gone
            std::erase(p_Station->m_CommitList, static_cast<IEventBatch*>(this));
        }

        virtual void Bind() override
        {
            // create batch and assign ptr to it
            m_Batch = &p_Station->m_EventStore->GetOrCreateBatch<T>();

            // this port stages its own events, so it is committed and rolled back instead of the batch
            if (!std::ranges::contains(p_Station->m_CommitList, static_cast<IEventBatch*>(this)))
            {
                p_Station->m_CommitList.push_back(this);
            }
        }

        void Emit(T&& event)
        {
            RAIL_ASSERT(p_Station->m_EventStore, "Produce called before OnAttach?");
            RAIL_ASSERT(!Detail::t_InParallelLoop, "Emit called inside a parallel loop");

            m_Staged.push_back(
                EventSlot<T>{
                    .Event = std::move(event),
                    .Handled = false,
                }
            );
        }

        virtual void Clear() override
        {
        }

        virtual void Commit() override
        {
            if (!m_Staged.empty())
            {
                m_Batch->CommitShared(m_Staged, p_Station->m_Order);
            }
        }

        virtual void Rollback() override
        {
            m_Staged.clear();
        }

    private:
        EventBatch<T>* m_Batch = nullptr;
        Station* p_Station = nullptr;
        std::vector<EventSlot<T>> m_Staged;
    };
}
