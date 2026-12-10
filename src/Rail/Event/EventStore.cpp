#include "EventStore.h"
#include "Rail/Logging.h"
#include <stdexcept>

namespace Rail
{
    void EventStore::Clear()
    {
        for (auto& [_, batch] : m_EventBatch)
        {
            batch->Clear();
        }
    }

    void EventStore::CommitEvents()
    {
        for (auto& id : m_StagedBatches)
        {
            try
            {
                auto& batch = m_EventBatch.at(id);
                batch->Commit();
            }
            catch (std::out_of_range& e)
            {
                RAIL_FATAL("{}", e.what());
            }
        }

        m_StagedBatches.clear();
    }

    void EventStore::ClearStaged()
    {
        for (auto& id : m_StagedBatches)
        {
            try
            {
                auto& batch = m_EventBatch.at(id);
                batch->ClearStaged();
            }
            catch (std::out_of_range& e)
            {
                RAIL_FATAL("{}", e.what());
            }
        }

        m_StagedBatches.clear();
    }

    void EventStore::SetTick(std::uint64_t tick)
    {
        m_CurrentTick = tick;
    }

    std::uint64_t EventStore::GetTick()
    {
        return m_CurrentTick;
    }
}
