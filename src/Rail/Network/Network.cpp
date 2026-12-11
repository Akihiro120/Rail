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
        for (auto& station : std::views::reverse(m_Stations))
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

        m_Stations.clear();
        RAIL_INFO("Network shutdown");
    }

    void Network::Tick(double dt)
    {
        // rebuild stages if dirty
        if (!m_StagesDirty)
        {
            Validate();
            BuildStages();
        }

        for (auto& station : m_Stations)
        {
            if (station->IsActive())
            {
                station->OnTick(
                    TickContext{
                        .Tick = m_NetworkTick,
                        .DeltaTime = dt,
                    }
                );

                station->CommitChanges();
            }
        }

        TickNetwork();

        // clear events
        m_EventStore.Clear();

        m_NetworkTick++;
    }

    void Network::TickNetwork()
    {
        // watch for exit event
        if (m_EventStore.GetOrCreateBatch<NetworkEvents::Exit>().Any())
        {
            Exit();
        }
    }

    bool Network::IsRunning() const
    {
        return m_Running;
    }

    void Network::Exit()
    {
        m_Running = false;
    }

    void Network::Validate()
    {
        // for each station, check its read/modify parts and see if any stations before or after write it
        for (int i = 0; i < m_Stations.size(); i++)
        {
            const Station& crntStation = *m_Stations[i];

            // for all its reads/modifies
            for (auto& port : crntStation.m_Ports)
            {
                // we dont check its writes
                if (port->Access == PortAccess::Write)
                {
                    continue;
                }

                // compare to all other stations
                bool writtenBefore = false;
                bool writtenAfter = false;
                for (int j = 0; j < m_Stations.size(); j++)
                {
                    // skip identical stations
                    if (i == j)
                    {
                        continue;
                    }

                    const Station& otherStation = *m_Stations[j];

                    // check the other stations ports, and which direction the write is coming from
                    for (auto& otherPort : otherStation.m_Ports)
                    {
                        // check if the access of the other is Write, then check whether the event matches
                        // then check if the station is before or after the crnt.
                        if (otherPort->Access == PortAccess::Write && otherPort->EventType == port->EventType)
                        {
                            if (j < i)
                            {
                                writtenBefore = true;
                            }
                            else
                            {
                                writtenAfter = true;
                            }
                        }
                    }
                }

                // declare validation or inform user of status
                // if no station emits the event
                if (!writtenAfter && !writtenBefore)
                {
                    RAIL_VALIDATION("{} reads {}, but no station emits it", crntStation.GetName(), port->EventName);
                }
            }
        }
    }

    void Network::BuildStages()
    {
    }

    void Network::RunStation(Station& station, double dt)
    {
    }

    AccessMap Network::CollectAccess(const Station& station)
    {
        AccessMap map;
        for (const PortBase* port : station.m_Ports)
        {
            auto [it, inserted] = map.try_emplace(port->EventType, port->Access);
            if (!inserted)
            {
                it->second = std::max(it->second, port->Access);
            }
        }

        return map;
    }
}
