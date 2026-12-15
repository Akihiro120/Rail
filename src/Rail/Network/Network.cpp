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
            BuildGraph();

            m_ThreadPool.CreateThreads();
            m_StagesDirty = false;
        }

        // reset waiting list
        for (int i = 0; i < m_Stations.size(); i++)
        {
            m_Waiting[i].store(m_DependencyCount[i]);
        }
        m_StationsLeft.store(m_Stations.size());

        m_Jobs.clear();
        for (std::size_t root : m_Roots)
        {
            if (m_Stations[root]->m_MainThreaded)
            {
                std::lock_guard<std::mutex> lock(m_MainReadyMutex);
                m_MainReady.push_back(root);
            }
            else
            {
                m_Jobs.push_back(
                    Job{
                        .JobFunction = RunGraphStation,
                        .Counter = &m_JobsRunning,
                        .Context = this,
                        .Index = root,
                    }
                );
            }
        }
        m_JobsRunning.fetch_add(m_Jobs.size());
        m_ThreadPool.SubmitJobs(m_Jobs);

        while (m_StationsLeft != 0 || m_JobsRunning != 0)
        {
            std::size_t id = 0;
            if (TakeMainReady(id))
            {
                RunGraphStation(this, id);
                continue;
            }

            if (m_ThreadPool.TryRunSingleJob())
            {
                continue;
            }

            std::this_thread::yield();
        }

        TickNetwork();

        // clear events
        m_EventStore.Clear();
        m_Tick.Tick += 1;
    }

    bool Network::TakeMainReady(std::size_t& id)
    {
        std::lock_guard<std::mutex> lock(m_MainReadyMutex);
        if (m_MainReady.empty())
        {
            return false;
        }

        id = m_MainReady.back();
        m_MainReady.pop_back();
        return true;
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

    void Network::BuildGraph()
    {
        std::vector<AccessMap> access;
        for (auto& station : m_Stations)
        {
            access.push_back(station->m_AccessMap);
        }

        m_Dependents.assign(m_Stations.size(), {});
        m_DependencyCount.assign(m_Stations.size(), 0);
        m_Roots.clear();

        for (std::size_t i = 0; i < m_Stations.size(); i++)
        {
            for (std::size_t j = 0; j < i; j++)
            {
                // auto& si = m_Stations[i];
                // auto& sj = m_Stations[j];
                if (Conflicts(access[i], access[j]))
                {
                    // i depends on j
                    m_Dependents[j].push_back(i);

                    // i has one more dependency to wait on
                    m_DependencyCount[i] += 1;
                }
            }
        }

        // stations with a dependency count of 0 will fire first
        for (int i = 0; i < m_DependencyCount.size(); i++)
        {
            if (m_DependencyCount[i] == 0)
            {
                m_Roots.push_back(i);
            }
        }

        // build waiting list
        m_Waiting = std::make_unique<std::atomic<std::size_t>[]>(m_Stations.size());
    }

    void Network::SetNumberOfWorkers(std::size_t num)
    {
        m_ThreadPool.CreateThreads(num);
    }
}
