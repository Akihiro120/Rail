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
        for (auto& [_, batch] : m_EventBatch)
        {
            batch->Commit();
        }
    }

    void EventStore::ClearStaged()
    {
        for (auto& [_, batch] : m_EventBatch)
        {
            batch->ClearStaged();
        }
    }
}
