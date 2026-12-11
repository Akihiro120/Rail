#pragma once
#include "Rail/Details/TypeName.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Station/Station.h"
#include "Rail/Threading/ThreadPool.h"
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>

namespace Rail
{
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
        void TickNetwork();
        void Validate();
        void BuildStages();
        bool Conflicts(const AccessMap& a, const AccessMap& b);

        std::vector<std::vector<std::size_t>> m_Stages;
        bool m_StagesDirty = true;

        EventStore m_EventStore;
        std::vector<std::unique_ptr<Station>> m_Stations;

        bool m_Running = true;
        std::uint64_t m_NetworkTick = 0;

        ThreadPool m_ThreadPool;
    };
}
