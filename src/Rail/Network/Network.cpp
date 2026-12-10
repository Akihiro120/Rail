#include "Network.h"
#include "NetworkEvents.h"
#include "Rail/Station/Station.h"
#include <ranges>

namespace Rail
{
    Network::Network()
    {
    }

    Network::~Network()
    {
        // detach stations in reverse; one failing station must not stop the others
        for (auto& station : std::views::reverse(m_Railing.m_Stations))
        {
            try
            {
                station->OnDetach();
            }
            catch (std::exception& e)
            {
                RAIL_ERROR("{}", e.what());
            }
        }

        m_Railing.m_Stations.clear();
        RAIL_INFO("Network shutdown");
    }

    void Network::Tick(double dt)
    {
        for (auto& station : m_Railing.m_Stations)
        {
            if (station->IsActive())
            {
                station->OnTick(
                    TickContext{
                        .Tick = m_NetworkTick,
                        .DeltaTime = dt,
                    }
                );

                // commit events
                m_Railing.m_EventStore->CommitEvents();
            }
        }

        TickNetwork();

        // clear
        m_Railing.m_EventStore->Clear();
        m_NetworkTick++;
        m_Railing.m_EventStore->SetTick(m_NetworkTick);
    }

    void Network::TickNetwork()
    {
        // watch for exit event
        if (m_Railing.m_EventStore->GetFirst<NetworkEvents::Exit>())
        {
            Exit();
        }
    }

    void Network::CreateRailing(std::function<void(NetworkRailing&)> railingFn)
    {
        RAIL_INFO("Constructing network railing");
        railingFn(m_Railing);

        RAIL_INFO("Validating network railing");
        m_Railing.Validate();

        RAIL_INFO("Constructing graph");
        m_Railing.ConstructGraph();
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
