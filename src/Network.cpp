#include "Network.h"

namespace Rail
{
    Network::Network(const NetworkSpecification& spec) : m_Spec(spec), m_EventStore(std::make_shared<EventStore>())
    {
    }

    Network::~Network()
    {
    }

    void Network::Tick()
    {
        for (auto& event : m_GraphNetwork)
        {
            event->OnTick();
            m_EventStore->Commit();
        }

        m_EventStore->Clear();
    }
}
