#include "EventStore.h"

namespace Rail
{
    EventStore::EventStore()
    {
    }

    EventStore::~EventStore()
    {
    }

    void EventStore::Clear()
    {
        // clear each vector
        for (auto& [type, batch] : m_Batches)
        {
            batch->Clear();
        }
    }

    void EventStore::Commit()
    {
        for (auto& type : m_StagedBatches)
        {
            m_Batches[type]->Commit();
        }

        m_StagedBatches.clear();
    }

}
