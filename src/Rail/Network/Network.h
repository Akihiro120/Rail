#pragma once
#include "Rail/Details/TypeName.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Station/Station.h"
#include "Rail/Threading/Job.h"
#include "Rail/Threading/ThreadPool.h"
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <memory>
#include <vector>

namespace Rail
{
    struct Stage
    {
        std::vector<std::size_t> ThreadedStages;
        std::vector<std::size_t> MainThreadedStages;
    };

    class Network
    {
        friend class Task;

    public:
        Network();
        ~Network();

        void Tick(double dt);
        // void CreateRailing(std::function<void(NetworkRailing&)> railingFn);

        template <Concept::IsStation T, typename... Args>
            requires std::constructible_from<T, Args...>
        void AddStation(Args&&... args)
        {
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
                        RAIL_LOG("{} is now main threaded", station->m_Name);
                        station->m_MainThreaded = true;
                    }

                    for (auto& port : station->m_Ports)
                    {
                        port->Bind();
                    }

                    station->CreateAccessMap();
                    station->OnAttach();
                    station->CommitChanges();
                }
                catch (std::exception& e)
                {
                    // We failed to create and attach the station, discard all staged at this point
                    station->RollbackChanges();
                    RAIL_ERROR("{}", e.what());

                    return;
                }

                // add station to railing
                m_Stations.push_back(std::move(station));
                RAIL_INFO("Station has been added");

                m_StagesDirty = true;
            }
            catch (std::exception& e)
            {
                RAIL_ERROR("{}", e.what());
            }
        }

        bool IsRunning() const;
        void Exit();
        void SetNumberOfWorkers(std::size_t num);

    private:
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
                station->OnTick(tick);
                station->CommitChanges();
            }
            catch (const std::exception& e)
            {
                RAIL_ERROR("{}", e.what());
                station->RollbackChanges();
                station->Deactivate();
            }
            catch (...)
            {
                RAIL_LOG("Error caught at {}, deactivating station", station->GetName());
                station->RollbackChanges();
                station->Deactivate();
            }
        }

        void TickNetwork();
        void Validate();
        void BuildStages();
        bool Conflicts(const AccessMap& a, const AccessMap& b);

        std::vector<Stage> m_Stages;
        bool m_StagesDirty = true;

        EventStore m_EventStore;
        std::vector<std::unique_ptr<Station>> m_Stations;

        bool m_Running = true;
        TickContext m_Tick;

        std::vector<Job> m_Jobs;
        ThreadPool m_ThreadPool;
    };
}
