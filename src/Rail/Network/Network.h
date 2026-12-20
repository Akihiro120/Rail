#pragma once
#include "Rail/Details/TypeName.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Resource/ResourceStation.h"
#include "Rail/Station/Station.h"
#include "Rail/Threading/Job.h"
#include "Rail/Threading/ThreadPool.h"
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace Rail
{
    struct Stage
    {
        std::vector<std::size_t> ThreadedStages;
        std::vector<std::size_t> MainThreadedStages;
    };

    class Network;

    namespace Detail
    {
        // the event type a listener takes, read from its call signature; it has no Type for generic lambdas
        template <typename Fn>
        struct ListenerEvent
        {
        };

        template <typename Fn>
            requires requires { &Fn::operator(); }
        struct ListenerEvent<Fn> : ListenerEvent<decltype(&Fn::operator())>
        {
        };

        template <typename Class, typename Return, typename T>
        struct ListenerEvent<Return (Class::*)(Network&, const T&) const>
        {
            using Type = T;
        };

        template <typename Class, typename Return, typename T>
        struct ListenerEvent<Return (Class::*)(Network&, const T&)>
        {
            using Type = T;
        };

        template <typename Return, typename T>
        struct ListenerEvent<Return (*)(Network&, const T&)>
        {
            using Type = T;
        };
    }

    class Network
    {
        friend class Task;

    public:
        Network();
        ~Network();

        void Tick(double dt);
        // void CreateRailing(std::function<void(NetworkRailing&)> railingFn);

        // returns the added station, or nullptr if its constructor or OnAttach threw
        template <Concept::IsStation T, typename... Args>
            requires std::constructible_from<T, Args...>
        T* AddStation(Args&&... args)
        {
            // only one resource station per resource type, so Resources<T> knows where to look
            if constexpr (std::derived_from<T, ResourceStationBase>)
            {
                if (m_ResourceStations.contains(typeid(typename T::Resource)))
                {
                    RAIL_INTERNAL_VALIDATION(
                        "{} was not added: another resource station already provides {}",
                        Detail::TypeName<T>(),
                        Detail::TypeName<typename T::Resource>()
                    );
                    return nullptr;
                }
            }

            // ensure the station made is a newly added one
            std::unique_ptr<Station> station;
            try
            {
                station = std::make_unique<T>(std::forward<Args>(args)...);

                try
                {
                    // run OnAttach for newly added stations
                    station->m_EventStore = &m_EventStore;
                    station->m_Name = Detail::TypeName<T>();

                    if constexpr (IsMainThreaded<T>)
                    {
                        RAIL_INTERNAL_LOG("{} runs on the main thread", station->m_Name);
                        station->m_MainThreaded = true;
                    }

                    for (auto& port : station->m_Ports)
                    {
                        port->Bind();
                    }

                    station->CreateAccessMap();

                    // so OnAttach can already look up resources and send requests
                    BindResources(*station);
                    station->OnAttach();
                    station->CommitChanges();
                }
                catch (std::exception& e)
                {
                    // We failed to create and attach the station, discard all staged at this point
                    station->RollbackChanges();
                    RAIL_INTERNAL_ERROR("{} threw in OnAttach and was not added: {}", station->m_Name, e.what());

                    return nullptr;
                }

                // add station to railing, from now on its shared writes sort by where it was added. a counter rather
                // than the station's position, so it keeps growing when stations are removed
                station->m_Order = ++m_LastOrder;
                T* added = static_cast<T*>(station.get());
                m_Stations.push_back(std::move(station));
                RAIL_INTERNAL_INFO("{} added", Detail::TypeName<T>());

                if constexpr (std::derived_from<T, ResourceStationBase>)
                {
                    added->m_ProvidesResources = true;
                    m_ResourceStations[typeid(typename T::Resource)] = added;
                    BindResources();
                }

                m_StagesDirty = true;
                return added;
            }
            catch (std::exception& e)
            {
                RAIL_INTERNAL_ERROR("{} threw in its constructor and was not added: {}", Detail::TypeName<T>(), e.what());
            }

            return nullptr;
        }

        // OnDetach runs, and the station stops ticking. call it between ticks or from a listener, not from a station
        void RemoveStation(Station* station);

        // removes every station of type T
        template <Concept::IsStation T>
        void RemoveStation()
        {
            std::vector<Station*> matches;
            for (auto& station : std::views::reverse(m_Stations))
            {
                if (station->m_Name == Detail::TypeName<T>())
                {
                    matches.push_back(station.get());
                }
            }

            for (Station* station : matches)
            {
                RemoveStation(station);
            }
        }

        // calls fn for every unhandled T at the end of each tick, once every station has run, on the thread that calls
        // Tick. this is how stations reach the network: they emit an event, and the listener can add or remove
        // stations, exit, and so on. listeners run in the order they were added
        template <Concept::IsEvent T>
        void AddListener(std::function<void(Network&, const T&)> fn)
        {
            auto it = m_ListenerTypes.find(typeid(T));
            if (it == m_ListenerTypes.end())
            {
                auto listeners = std::make_unique<Listeners<T>>();
                listeners->Batch = &m_EventStore.GetOrCreateBatch<T>();
                it = m_ListenerTypes.emplace(typeid(T), listeners.get()).first;
                m_Listeners.push_back(std::move(listeners));
            }

            static_cast<Listeners<T>*>(it->second)->Functions.push_back(std::move(fn));
        }

        // the same, with the event type taken from the listener: AddListener([](Network&, const T&) { ... })
        template <typename Fn>
            requires requires { typename Detail::ListenerEvent<std::decay_t<Fn>>::Type; }
        void AddListener(Fn&& fn)
        {
            using T = typename Detail::ListenerEvent<std::decay_t<Fn>>::Type;
            AddListener<T>(std::function<void(Network&, const T&)>(std::forward<Fn>(fn)));
        }

        bool IsRunning() const;
        void Exit();
        void SetNumberOfWorkers(std::size_t num);

        // prints Rail's log messages to the terminal in color, through Rail::ColoredConsoleLogCallback. the log
        // callback is shared by the whole program, so this replaces one set before
        void EnableDefaultCallbacks();

        // called with the station's name on the thread that runs it, right before and after its OnTick. set them
        // before ticking; they must not throw
        using StationHook = std::function<void(std::string_view station)>;
        void SetProfilerHooks(StationHook onBegin, StationHook onEnd);

        // the dependency graph as a Mermaid flowchart, each edge labelled with the event types that caused it
        std::string DumpGraph();

    private:
        // the listeners of every type, type erased so the network can hold them together
        struct ListenersBase
        {
            virtual ~ListenersBase() = default;

            // takes this tick's events before they are cleared
            virtual void Take() = 0;
            virtual void Run(Network& network) = 0;
        };

        template <Concept::IsEvent T>
        struct Listeners : ListenersBase
        {
            EventBatch<T>* Batch = nullptr;
            std::vector<std::function<void(Network&, const T&)>> Functions;
            std::vector<EventSlot<T>> Taken;

            void Take() override
            {
                Batch->TakeCurrent(Taken);
            }

            void Run(Network& network) override
            {
                // listeners added while these run start next tick
                std::size_t count = Functions.size();
                for (const EventSlot<T>& slot : Taken)
                {
                    if (slot.Handled)
                    {
                        continue;
                    }

                    for (std::size_t i = 0; i < count; i++)
                    {
                        try
                        {
                            Functions[i](network, slot.Event);
                        }
                        catch (std::exception& e)
                        {
                            RAIL_INTERNAL_ERROR("A listener for {} threw: {}", Detail::TypeName<T>(), e.what());
                        }
                    }
                }

                Taken.clear();
            }
        };

        void RunListeners();

        // points every Resources<T> port at the resource station that provides T, or at nothing
        void BindResources(Station& station);
        void BindResources();

        // after each tick: delivers the requests, then runs each resource station's OnUpdate
        void UpdateResources();

        static void RunStation(void* ctx, std::size_t index)
        {
            Network* network = static_cast<Network*>(ctx);
            TickContext tick = network->m_Tick;
            auto& station = network->m_Stations[index];
            try
            {
                if (station->m_MainThreaded)
                {

                    tick.m_ThreadPool = nullptr;
                }
                else
                {
                    tick.m_ThreadPool = &network->m_ThreadPool;
                }

                if (network->m_OnStationBegin)
                {
                    network->m_OnStationBegin(station->GetName());
                }

                station->OnTick(tick);
                station->CommitChanges();
            }
            catch (const std::exception& e)
            {
                RAIL_INTERNAL_ERROR("{} threw and was deactivated: {}", station->GetName(), e.what());
                station->RollbackChanges();
                station->Deactivate();
            }
            catch (...)
            {
                RAIL_INTERNAL_ERROR("{} threw and was deactivated", station->GetName());
                station->RollbackChanges();
                station->Deactivate();
            }

            if (network->m_OnStationEnd)
            {
                network->m_OnStationEnd(station->GetName());
            }
        }

        static void RunGraphStation(void* ctx, std::size_t index)
        {
            Network* network = static_cast<Network*>(ctx);

            thread_local std::vector<Job> freed;

            std::size_t current = index;
            std::size_t ran = 0;
            for (;;)
            {
                if (network->m_Stations[current]->IsActive())
                {
                    RunStation(network, current);
                }

                bool keepOne = false;
                std::size_t next = 0;
                freed.clear();

                for (std::size_t dependent : network->m_Dependents[current])
                {
                    if (network->m_DependencyCount[dependent] > 1 && network->m_Waiting[dependent].fetch_sub(1) != 1)
                    {
                        continue;
                    }

                    if (network->m_Stations[dependent]->m_MainThreaded)
                    {
                        std::lock_guard<std::mutex> lock(network->m_MainReadyMutex);
                        network->m_MainReady.push_back(dependent);
                    }
                    else if (!keepOne)
                    {
                        keepOne = true;
                        next = dependent;
                    }
                    else
                    {
                        freed.push_back(
                            Job{
                                .JobFunction = RunGraphStation,
                                .Counter = &network->m_JobsRunning,
                                .Context = network,
                                .Index = dependent,
                            }
                        );
                    }
                }

                if (!freed.empty())
                {
                    network->m_JobsRunning.fetch_add(freed.size());
                    network->m_ThreadPool.SubmitJobs(freed);
                }

                // network->m_StationsLeft.fetch_sub(1);
                ran++;

                if (!keepOne)
                {
                    network->m_StationsLeft.fetch_sub(ran);
                    return;
                }
                current = next;
            }
        }

        static void RunRootGroup(void* ctx, std::size_t group)
        {
            Network* network = static_cast<Network*>(ctx);
            for (std::size_t root : network->m_RootGroups[group])
            {
                RunGraphStation(network, root);
            }
        }

        bool TakeMainReady(std::size_t& id);

        void TickNetwork();
        void Validate();
        void BuildGraph();
        bool Conflicts(const AccessMap& a, const AccessMap& b);

        // std::vector<Stage> m_Stages;
        // what stations depends on this station
        std::vector<std::vector<std::size_t>> m_Dependents;

        // how many stations this station waits for
        std::vector<std::size_t> m_DependencyCount;
        std::unique_ptr<std::atomic<std::size_t>[]> m_Waiting;
        std::atomic<std::size_t> m_StationsLeft{0};
        std::atomic<std::size_t> m_JobsRunning{0};

        std::mutex m_MainReadyMutex;
        std::vector<std::size_t> m_MainReady;

        // stations that dont wait and can fire immediately
        std::vector<std::size_t> m_Roots;
        std::vector<std::vector<std::size_t>> m_RootGroups;
        bool m_StagesDirty = true;

        EventStore m_EventStore;
        std::vector<std::unique_ptr<Station>> m_Stations;

        bool m_Running = true;
        TickContext m_Tick;

        std::vector<Job> m_Jobs;
        ThreadPool m_ThreadPool;

        StationHook m_OnStationBegin;
        StationHook m_OnStationEnd;

        // the resource station for each resource type
        std::unordered_map<std::type_index, ResourceStationBase*> m_ResourceStations;

        std::vector<std::unique_ptr<ListenersBase>> m_Listeners;
        std::unordered_map<std::type_index, ListenersBase*> m_ListenerTypes;

        // stations can't be removed while they run, and a listener can't tick
        bool m_Ticking = false;
        bool m_RunningListeners = false;
        std::uint32_t m_LastOrder = 0;

        // only one network can exist at a time
        inline static std::atomic<bool> s_Exists{false};
    };
}
