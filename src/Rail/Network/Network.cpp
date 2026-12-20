#include "Network.h"
#include "NetworkEvents.h"
#include "Rail/Station/Ports/Resources.h"
#include "Rail/Station/Station.h"
#include <algorithm>
#include <format>
#include <ranges>
#include <typeindex>

namespace Rail
{
    Network::Network()
    {
        // only one network can exist at a time, checked in every build
        if (s_Exists.exchange(true))
        {
            RAIL_INTERNAL_FATAL("Only one Rail::Network can exist at a time; destroy the existing one before creating another");
            std::exit(EXIT_FAILURE);
        }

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
                RAIL_INTERNAL_ERROR("{} threw in OnDetach: {}", station->GetName(), e.what());
            }
        }

        m_Stations.clear();
        RAIL_INTERNAL_INFO("Network shut down");

        s_Exists.store(false);
    }

    void Network::Tick(double dt)
    {
        RAIL_ASSERT(!m_RunningListeners, "Tick called from a listener");
        m_Ticking = true;

        // set the tick
        m_Tick.DeltaTime = dt;

        // rebuild stages if dirty
        if (m_StagesDirty)
        {
            Validate();
            BuildGraph();

            // the default thread count, unless SetNumberOfWorkers or an earlier rebuild already made the threads
            if (!m_ThreadPool.ThreadsCreated())
            {
                m_ThreadPool.CreateThreads();
            }
            m_StagesDirty = false;

            std::vector<std::size_t> ordinaryRoots;
            for (std::size_t root : m_Roots)
            {
                if (!m_Stations[root]->m_MainThreaded)
                {
                    ordinaryRoots.push_back(root);
                }
            }

            std::size_t threads = m_ThreadPool.GetNumWorkers() + 1;
            std::size_t groupCount = std::min(ordinaryRoots.size(), threads * 2);
            m_RootGroups.assign(groupCount, {});
            for (std::size_t i = 0; i < ordinaryRoots.size(); i++)
            {
                m_RootGroups[i % groupCount].push_back(ordinaryRoots[i]);
            }
        }

        // reset waiting list
        for (std::size_t i = 0; i < m_Stations.size(); i++)
        {
            if (m_DependencyCount[i] > 1)
            {
                m_Waiting[i].store(m_DependencyCount[i], std::memory_order_relaxed);
            }
        }
        m_StationsLeft.store(m_Stations.size());

        bool keepRoot = false;
        for (std::size_t root : m_Roots)
        {
            if (m_Stations[root]->m_MainThreaded)
            {
                std::lock_guard<std::mutex> lock(m_MainReadyMutex);
                m_MainReady.push_back(root);
            }
        }

        // hand out every group but the first, then run the first on this thread
        m_Jobs.clear();
        for (std::size_t group = 1; group < m_RootGroups.size(); group++)
        {
            m_Jobs.push_back(
                Job{
                    .JobFunction = RunRootGroup,
                    .Counter = &m_JobsRunning,
                    .Context = this,
                    .Index = group,
                }
            );
        }
        m_JobsRunning.fetch_add(m_Jobs.size());
        m_ThreadPool.SubmitJobs(m_Jobs);

        if (!m_RootGroups.empty())
        {
            RunRootGroup(this, 0);
        }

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

        // listeners take their events before they are cleared, and run after, so stations they add commit their
        // OnAttach events for the next tick like any station added between ticks
        for (auto& listeners : m_Listeners)
        {
            listeners->Take();
        }

        // clear events
        m_EventStore.Clear();
        m_Tick.Tick += 1;
        m_Ticking = false;

        UpdateResources();
        RunListeners();
    }

    void Network::BindResources(Station& station)
    {
        for (PortBase* port : station.m_Ports)
        {
            if (port->Access != PortAccess::Resource)
            {
                continue;
            }

            auto it = m_ResourceStations.find(port->EventType);
            static_cast<ResourcePortBase*>(port)->m_Provider = it == m_ResourceStations.end() ? nullptr : it->second;
        }
    }

    void Network::BindResources()
    {
        for (auto& station : m_Stations)
        {
            BindResources(*station);
        }
    }

    void Network::UpdateResources()
    {
        // take every committed request, grouped by the resource station it's for, in the order the requesting Stations
        // were added. taking them first means requests made during the updates below wait for the next tick
        std::vector<std::unique_ptr<ResourcePortBase::RequestBase>> taken;
        std::unordered_map<ResourceStationBase*, std::vector<ResourcePortBase::RequestBase*>> inbox;
        for (auto& station : m_Stations)
        {
            for (PortBase* port : station->m_Ports)
            {
                if (port->Access != PortAccess::Resource)
                {
                    continue;
                }

                auto* resources = static_cast<ResourcePortBase*>(port);
                for (auto& request : resources->m_Pending)
                {
                    if (resources->m_Provider == nullptr)
                    {
                        RAIL_INTERNAL_WARN(
                            "{} requested {}, but no resource station provides {}; the request was dropped",
                            station->GetName(),
                            request->Name(),
                            port->EventName
                        );
                        continue;
                    }

                    inbox[resources->m_Provider].push_back(request.get());
                    taken.push_back(std::move(request));
                }
                resources->m_Pending.clear();
            }
        }

        // each resource station in add order: its requests, then its update, alone
        for (auto& station : m_Stations)
        {
            if (!station->m_ProvidesResources)
            {
                continue;
            }

            auto* provider = static_cast<ResourceStationBase*>(station.get());
            std::vector<ResourcePortBase::RequestBase*>& requests = inbox[provider];
            if (!provider->IsActive())
            {
                if (!requests.empty())
                {
                    RAIL_INTERNAL_WARN(
                        "{} is inactive, so {} requests to it were dropped", provider->GetName(), requests.size()
                    );
                }
                continue;
            }

            if (m_OnStationBegin)
            {
                m_OnStationBegin(provider->GetName());
            }

            try
            {
                for (ResourcePortBase::RequestBase* request : requests)
                {
                    if (!provider->Accepts(request->Type()))
                    {
                        RAIL_INTERNAL_VALIDATION(
                            "{} doesn't take requests of type {}; the request was dropped",
                            provider->GetName(),
                            request->Name()
                        );
                        continue;
                    }

                    provider->Deliver(request->Type(), request->Data());
                }

                provider->OnUpdate();
                provider->CommitChanges();
            }
            catch (const std::exception& e)
            {
                RAIL_INTERNAL_ERROR("{} threw and was deactivated: {}", provider->GetName(), e.what());
                provider->RollbackChanges();
                provider->Deactivate();
            }
            catch (...)
            {
                RAIL_INTERNAL_ERROR("{} threw and was deactivated", provider->GetName());
                provider->RollbackChanges();
                provider->Deactivate();
            }

            if (m_OnStationEnd)
            {
                m_OnStationEnd(provider->GetName());
            }
        }
    }

    void Network::RunListeners()
    {
        m_RunningListeners = true;

        // types first listened to while these run start next tick
        std::size_t count = m_Listeners.size();
        for (std::size_t i = 0; i < count; i++)
        {
            m_Listeners[i]->Run(*this);
        }

        m_RunningListeners = false;
    }

    void Network::RemoveStation(Station* station)
    {
        RAIL_ASSERT(!m_Ticking, "RemoveStation called during a tick; call it between ticks or from a listener");

        auto it = std::ranges::find_if(m_Stations, [station](auto& added) { return added.get() == station; });
        if (it == m_Stations.end())
        {
            RAIL_INTERNAL_WARN("RemoveStation was given a station that isn't in the network");
            return;
        }

        try
        {
            (*it)->OnDetach();
        }
        catch (std::exception& e)
        {
            RAIL_INTERNAL_ERROR("{} threw in OnDetach: {}", (*it)->GetName(), e.what());
        }

        // events it already committed stay, including deferred ones for the next tick
        RAIL_INTERNAL_INFO("{} has been removed", (*it)->GetName());
        bool providedResources = (*it)->m_ProvidesResources;
        if (providedResources)
        {
            std::erase_if(m_ResourceStations, [station](const auto& entry) { return entry.second == station; });
        }

        m_Stations.erase(it);
        m_StagesDirty = true;

        // its users now find nothing
        if (providedResources)
        {
            BindResources();
        }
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

                // resources don't order Stations; the only thing to check is that something provides them
                if (port.Access == PortAccess::Resource)
                {
                    if (!m_ResourceStations.contains(port.EventType))
                    {
                        RAIL_INTERNAL_VALIDATION(
                            "{0} (#{1}) uses {2} resources, but no resource station provides them",
                            crntStation.GetName(),
                            i,
                            port.EventName
                        );
                    }
                    continue;
                }
                bool isWriter = port.Access == PortAccess::Write || port.Access == PortAccess::WriteDefer ||
                                port.Access == PortAccess::WriteShared;

                // a station can have several ports of the same type, so only check each type once per side
                bool alreadyChecked = false;
                for (int q = 0; q < p; q++)
                {
                    const PortBase& earlierPort = *crntStation.m_Ports[q];
                    bool earlierIsWriter = earlierPort.Access == PortAccess::Write ||
                                           earlierPort.Access == PortAccess::WriteDefer ||
                                           earlierPort.Access == PortAccess::WriteShared;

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
                    // two stations writing the same type run one after the other, unless both only share-write it.
                    // report each pair once
                    for (int j = i + 1; j < m_Stations.size(); j++)
                    {
                        const Station& otherStation = *m_Stations[j];
                        bool bothShared = crntStation.m_AccessMap.at(port.EventType) == PortAccess::WriteShared &&
                                          otherStation.m_AccessMap.contains(port.EventType) &&
                                          otherStation.m_AccessMap.at(port.EventType) == PortAccess::WriteShared;
                        if (bothShared)
                        {
                            continue;
                        }

                        for (auto& otherPort : otherStation.m_Ports)
                        {
                            bool otherIsWriter = otherPort->Access == PortAccess::Write ||
                                                 otherPort->Access == PortAccess::WriteDefer ||
                                                 otherPort->Access == PortAccess::WriteShared;

                            if (otherPort->EventType == port.EventType && otherIsWriter)
                            {
                                RAIL_INTERNAL_INFO(
                                    "{0} (#{1}) and {2} (#{3}) both write {4}, so they run one after the other. Use "
                                    "RAIL_WRITE_SHARED in both, or give each its own event type, if they should run "
                                    "in parallel",
                                    crntStation.GetName(),
                                    i,
                                    otherStation.GetName(),
                                    j,
                                    port.EventName
                                );
                                break;
                            }
                        }
                    }

                    // the network reads exit events itself
                    if (port.EventType == exitType)
                    {
                        continue;
                    }

                    // check that some other station, or a listener, reads or modifies what this station writes
                    bool read = m_ListenerTypes.contains(port.EventType);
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
                        RAIL_INTERNAL_INFO(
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

                        if (otherPort->Access == PortAccess::Write || otherPort->Access == PortAccess::WriteShared)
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
                        RAIL_INTERNAL_WARN(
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
                    RAIL_INTERNAL_VALIDATION(
                        "{0} (#{1}) reads {2}, but no other station writes it", crntStation.GetName(), i, port.EventName
                    );
                }

                // the network only exits on exit events that no station has handled
                if (port.Access == PortAccess::Modify && port.EventType == exitType)
                {
                    RAIL_INTERNAL_WARN(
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
            // otherwise they do not conflict. shared writers of a type don't conflict with each other either
            if (it == b.end())
            {
                continue;
            }

            bool bothRead = accessA == PortAccess::Read && it->second == PortAccess::Read;
            bool bothShared = accessA == PortAccess::WriteShared && it->second == PortAccess::WriteShared;
            if (!bothRead && !bothShared)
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

        std::vector<std::vector<bool>> ancestors(m_Stations.size(), std::vector<bool>(m_Stations.size(), false));

        for (std::size_t i = 0; i < m_Stations.size(); i++)
        {
            for (std::size_t j = 0; j < i; j++)
            {
                // auto& si = m_Stations[i];
                // auto& sj = m_Stations[j];
                if (!Conflicts(access[i], access[j]) || ancestors[i][j])
                {
                    continue;
                }

                // i depends on j
                m_Dependents[j].push_back(i);

                // i has one more dependency to wait on
                m_DependencyCount[i] += 1;

                ancestors[i][j] = true;
                for (std::size_t k = 0; k < j; k++)
                {
                    if (ancestors[j][k])
                    {
                        ancestors[i][k] = true;
                    }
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

    void Network::EnableDefaultCallbacks()
    {
        SetLogCallback(ColoredConsoleLogCallback);
    }

    void Network::SetProfilerHooks(StationHook onBegin, StationHook onEnd)
    {
        m_OnStationBegin = std::move(onBegin);
        m_OnStationEnd = std::move(onEnd);
    }

    std::string Network::DumpGraph()
    {
        // the graph is otherwise only built on the next tick, which still rebuilds it
        if (m_StagesDirty)
        {
            BuildGraph();
        }

        // mermaid reads some characters in labels as markup, so write them as entity codes
        auto escape = [](std::string_view text)
        {
            std::string out;
            for (char c : text)
            {
                switch (c)
                {
                case '"':
                    out += "#34;";
                    break;
                case '<':
                    out += "#60;";
                    break;
                case '>':
                    out += "#62;";
                    break;
                default:
                    out += c;
                }
            }
            return out;
        };

        std::string graph = "flowchart LR\n";
        for (std::size_t i = 0; i < m_Stations.size(); i++)
        {
            const Station& station = *m_Stations[i];
            graph += std::format(
                "    s{}[\"{} (#{}{})\"]\n",
                i,
                escape(station.GetName()),
                i,
                station.m_MainThreaded ? ", main thread" : ""
            );
        }

        for (std::size_t j = 0; j < m_Stations.size(); j++)
        {
            for (std::size_t i : m_Dependents[j])
            {
                // the event types the two stations conflict on, in the order the later station declared them
                std::string reason;
                std::vector<std::type_index> listed;
                for (const PortBase* port : m_Stations[i]->m_Ports)
                {
                    if (port->Access == PortAccess::Resource)
                    {
                        continue;
                    }

                    AccessMap single{{port->EventType, m_Stations[i]->m_AccessMap.at(port->EventType)}};
                    if (!Conflicts(single, m_Stations[j]->m_AccessMap) || std::ranges::contains(listed, port->EventType))
                    {
                        continue;
                    }

                    listed.push_back(port->EventType);
                    reason += reason.empty() ? "" : ", ";
                    reason += port->EventName;
                }

                graph += std::format("    s{} -->|\"{}\"| s{}\n", j, escape(reason), i);
            }
        }

        return graph;
    }
}
