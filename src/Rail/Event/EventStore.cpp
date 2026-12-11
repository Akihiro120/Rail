#include "EventStore.h"
// #include "Rail/Logging.h"
// #include <stdexcept>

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
        for (auto& [_, batch] : m_EventBatch)
        {
            batch->Clear();
        }
    }
}
