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
        if (m_StagesDirty)
        {
            Validate();
            BuildStages();

            m_ThreadPool.CreateThreads();
            m_StagesDirty = false;
        }

        for (const auto& stage : m_Stages)
        {
            for (int stationId : stage)
            {
                if (m_Stations[stationId]->IsActive())
                {
                    // run it on the main thread
                    if (m_Stations[stationId]->m_MainThreaded)
                    {
                        m_Stations[stationId]->OnTick(
                            TickContext{
                                .Tick = m_NetworkTick,
                                .DeltaTime = dt,
                            }
                        );
                        this->m_Stations[stationId]->CommitChanges();
                    }
                    else
                    {
                        // thread it
                        m_ThreadPool.QueueWork(
                            [this, stationId, dt]()
                            {
                                this->m_Stations[stationId]->OnTick(
                                    TickContext{
                                        .Tick = m_NetworkTick,
                                        .DeltaTime = dt,
                                    }
                                );

                                this->m_Stations[stationId]->CommitChanges();
                            }
                        );
                    }
                }
            }

            m_ThreadPool.BeginWork();
            m_ThreadPool.Wait();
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
            m_ThreadPool.Stop();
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
                else if (writtenAfter)
                {
                    RAIL_INFO(
                        "{0} is written after {1}, {1} will only see deferred version of {0}",
                        port->EventName,
                        crntStation.GetName()
                    );
                }
            }
        }
    }

    bool Network::Conflicts(const AccessMap& a, const AccessMap& b)
    {
        for (auto& [type, accessA] : a)
        {
            auto it = b.find(type);

            // see if at least one member of the access map of another station
            // for a type is writing it, if it is then they conflict
            // otherwise they do not conflict
            if (it != b.end() && !(accessA == PortAccess::Read && it->second == PortAccess::Read))
            {
                return true;
            }
        }

        return false;
    }

    void Network::BuildStages()
    {
        std::vector<AccessMap> access;
        for (auto& station : m_Stations)
        {
            access.push_back(station->m_AccessMap);
        }

        // for each station i..numStations, put them in order by stage,
        // multiple stations can share a stage, those stations dont conflict
        std::vector<std::size_t> stageOf(m_Stations.size(), 0);
        std::size_t stageCount = 0;

        // for each station, i
        for (int i = 0; i < m_Stations.size(); i++)
        {
            // check against other stations before it, j
            for (int j = 0; j < i; j++)
            {
                // check for conflict
                // i conflicts with j
                if (Conflicts(access[i], access[j]))
                {
                    // try to move i in after the current stage j is on to preserve order
                    // this is done via the + 1
                    stageOf[i] = std::max(stageOf[i], stageOf[j] + 1);
                }
            }

            stageCount = std::max(stageCount, stageOf[i] + 1);
        }

        m_Stages.assign(stageCount, {});
        for (int i = 0; i < m_Stations.size(); i++)
        {
            m_Stages[stageOf[i]].push_back(i);
        }

        RAIL_LOG("Stage graph built");
    }

    void Network::SetNumberOfWorkers(std::size_t num)
    {
        m_ThreadPool.SetNumWorkers(num);
    }
}
