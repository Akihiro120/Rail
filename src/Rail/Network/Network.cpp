#include "Network.h"
#include "NetworkEvents.h"
#include "Rail/Station/Station.h"
#include <ranges>
#include <typeindex>

namespace Rail
{
    Network::Network()
    {
        // create the batch on construction
        m_EventStore.GetOrCreateBatch<NetworkEvents::Exit>();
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
        // set the tick
        m_Tick.DeltaTime = dt;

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
            if (stage.ThreadedStages.empty() && stage.MainThreadedStages.empty())
            {
                continue;
            }

            std::atomic<std::size_t> stageCounter;
            for (std::size_t stationId : stage.ThreadedStages)
            {
                if (m_Stations[stationId]->IsActive())
                {
                    // PERF: Run stages with a single station on the main thread
                    // PERF: Allow the main thread to work instead of just waiting
                    m_Jobs.push_back(
                        Job{
                            .JobFunction = RunStation,
                            .Counter = &stageCounter,
                            .Context = this,
                            .Index = stationId,
                        }
                    );
                }
            }

            if (!stage.ThreadedStages.empty())
            {
                stageCounter.store(m_Jobs.size());
                m_ThreadPool.SubmitJobs(m_Jobs);
            }

            for (std::size_t stationId : stage.MainThreadedStages)
            {
                if (m_Stations[stationId]->IsActive())
                {
                    RunStation(this, stationId);
                }
            }

            if (!stage.ThreadedStages.empty())
            {
                m_Jobs.clear();
                m_ThreadPool.Wait(&stageCounter);
            }
        }

        TickNetwork();

        // clear events
        m_EventStore.Clear();
        m_Tick.Tick += 1;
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
        const std::type_index exitType = typeid(NetworkEvents::Exit);

        // for each station, check every event type it uses against the other stations
        for (int i = 0; i < m_Stations.size(); i++)
        {
            const Station& crntStation = *m_Stations[i];

            for (int p = 0; p < crntStation.m_Ports.size(); p++)
            {
                const PortBase& port = *crntStation.m_Ports[p];
                bool isWriter = port.Access == PortAccess::Write || port.Access == PortAccess::WriteDefer;

                // a station can have several ports of the same type, so only check each type once per side
                bool alreadyChecked = false;
                for (int q = 0; q < p; q++)
                {
                    const PortBase& earlierPort = *crntStation.m_Ports[q];
                    bool earlierIsWriter =
                        earlierPort.Access == PortAccess::Write || earlierPort.Access == PortAccess::WriteDefer;

                    if (earlierPort.EventType == port.EventType && earlierIsWriter == isWriter)
                    {
                        alreadyChecked = true;
                    }
                }

                if (alreadyChecked)
                {
                    continue;
                }

                if (isWriter)
                {
                    // the network reads exit events itself
                    if (port.EventType == exitType)
                    {
                        continue;
                    }

                    // check that some other station reads or modifies what this station writes
                    bool read = false;
                    for (int j = 0; j < m_Stations.size(); j++)
                    {
                        if (i == j)
                        {
                            continue;
                        }

                        for (auto& otherPort : m_Stations[j]->m_Ports)
                        {
                            if (otherPort->EventType == port.EventType &&
                                (otherPort->Access == PortAccess::Read || otherPort->Access == PortAccess::Modify))
                            {
                                read = true;
                            }
                        }
                    }

                    if (!read)
                    {
                        RAIL_INFO(
                            "{0} (#{1}) writes {2}, but no other station reads it",
                            crntStation.GetName(),
                            i,
                            port.EventName
                        );
                    }

                    continue;
                }

                // check that something writes what this station reads or modifies
                bool written = false;
                for (int j = 0; j < m_Stations.size(); j++)
                {
                    const Station& otherStation = *m_Stations[j];

                    bool writes = false;
                    bool writesDeferred = false;
                    for (auto& otherPort : otherStation.m_Ports)
                    {
                        if (otherPort->EventType != port.EventType)
                        {
                            continue;
                        }

                        if (otherPort->Access == PortAccess::Write)
                        {
                            writes = true;
                        }
                        else if (otherPort->Access == PortAccess::WriteDefer)
                        {
                            writesDeferred = true;
                        }
                    }

                    // a station only sees its own events if they are deferred, its other events are committed after
                    // it runs and cleared before it runs again
                    if (i == j)
                    {
                        written |= writesDeferred;
                        continue;
                    }

                    written |= writes || writesDeferred;

                    // events written this tick by a later station are cleared before this station runs again.
                    // deferred events reach every station next tick, so those are fine wherever the writer is
                    if (writes && j > i)
                    {
                        RAIL_WARN(
                            "{0} (#{1}) reads {2}, but {3} (#{4}) writes it later, so {0} never sees those events. "
                            "Add {0} after {3}, or use RAIL_WRITE_DEFER in {3}",
                            crntStation.GetName(),
                            i,
                            port.EventName,
                            otherStation.GetName(),
                            j
                        );
                    }
                }

                if (!written)
                {
                    RAIL_VALIDATION(
                        "{0} (#{1}) reads {2}, but no other station writes it", crntStation.GetName(), i, port.EventName
                    );
                }

                // the network only exits on exit events that no station has handled
                if (port.Access == PortAccess::Modify && port.EventType == exitType)
                {
                    RAIL_WARN(
                        "{0} (#{1}) modifies {2}, handling it stops the network from exiting",
                        crntStation.GetName(),
                        i,
                        port.EventName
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
            if (m_Stations[i]->m_MainThreaded)
            {
                m_Stages[stageOf[i]].MainThreadedStages.push_back(i);
                continue;
            }
            m_Stages[stageOf[i]].ThreadedStages.push_back(i);
        }

        // move single station stages to the main thread
        for (int i = 0; i < m_Stages.size(); i++)
        {
            if (m_Stages[i].ThreadedStages.size() == 1)
            {
                // this threaded stage has a single station
                // move it to main thread
                m_Stages[i].MainThreadedStages.push_back(m_Stages[i].ThreadedStages[0]);
                m_Stages[i].ThreadedStages.clear();
            }
        }

        RAIL_LOG("Stage graph built");
    }

    void Network::SetNumberOfWorkers(std::size_t num)
    {
        m_ThreadPool.CreateThreads(num);
    }
}
