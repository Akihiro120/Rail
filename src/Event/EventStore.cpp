#include "EventStore.h"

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
            m_EventBatch[id]->Commit();
        }

        m_StagedBatches.clear();
    }

    void EventStore::ClearStaged()
    {
        for (auto& id : m_StagedBatches)
        {
            m_EventBatch[id]->ClearStaged();
        }

        m_StagedBatches.clear();
    }
}
