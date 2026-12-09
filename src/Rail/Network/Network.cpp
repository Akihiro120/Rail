#include "Network.h"
#include "Rail/Station/Station.h"

namespace Rail
{
    Network::Network()
    {
    }

    Network::~Network()
    {
    }

    void Network::Tick()
    {
        for (auto& station : m_Railing.m_Stations)
        {
            if (station->IsActive())
            {
                station->OnTick();

                // commit events
                m_Railing.m_EventStore->CommitEvents();
            }
        }

        // clear
        m_Railing.m_EventStore->Clear();
    }

    void Network::CreateRailing(std::function<void(NetworkRailing&)> railingFn)
    {
        RAIL_INFO("Constructing network railing");
        railingFn(m_Railing);
    }

    void Network::SetLogCallback(LogCallback callback)
    {
        Internal::SetLogCallback(callback);
        RAIL_INFO("Enabled log callback");
    }

    bool Network::IsRunning() const
    {
        return m_Running;
    }

    void Network::Exit()
    {
        m_Running = false;
    }
}
