#pragma once
#include "Rail/Details/TypeName.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Station/Station.h"
#include "Rail/Station/TypeList.h"
#include <algorithm>
#include <concepts>
#include <cstdlib>
#include <exception>
#include <memory>
#include <set>
#include <vector>

namespace Rail
{
    class NetworkRailing
    {
        friend class Network;

    public:
        NetworkRailing() : m_EventStore(std::make_shared<EventStore>())
        {
        }

        ~NetworkRailing() = default;

        template <Concept::IsStation T, typename... Args>
            requires std::constructible_from<T, Args...>
        void AddStation(Args&&... args)
        {
            // ensure the station made is a newly added one
            if (!m_ExistingStations.contains(std::type_index(typeid(T))))
            {
                try
                {
                    std::unique_ptr<Station> station = std::make_unique<T>(std::forward<Args>(args)...);

                    // check for declared dependencies
                    // if constexpr (DeclaresReads<T>)
                    // {
                    //     station->m_Reads = ToDeclaredList(typename T::Reads());
                    //     station->m_DeclaresReads = true;
                    // }
                    //
                    // if constexpr (DeclaresWrites<T>)
                    // {
                    //     station->m_Writes = ToDeclaredList(typename T::Writes());
                    //     station->m_DeclaresWrites = true;
                    // }

                    // run OnAttach for newly added stations
                    station->m_EventStore = m_EventStore;
                    station->m_Name = Detail::TypeName<T>();
                    station->OnAttach();

                    m_EventStore->CommitEvents();

                    // add station to railing
                    m_Stations.push_back(std::move(station));
                    m_ExistingStations.insert(std::type_index(typeid(T)));
                    RAIL_INFO("Station has been added");
                }
                catch (std::exception& e)
                {
                    // We failed to create and attach the station, discard all staged at this point
                    m_EventStore->ClearStaged();
                    RAIL_ERROR("{}", e.what());
                }

                return;
            }

            RAIL_WARN("This station has already been added to the Rail Network and is ignored");
        }

    private:
        void Validate() const
        {
            for (int i = 0; i < m_Stations.size(); i++)
            {
                // check if there are any reads that exist that dont have a write.
                // check if the stations before it have declared the write the read is waiting for

                auto& station = *m_Stations[i];
                auto previousStations = std::span(m_Stations).first(i);

                // check its reads
                for (DeclaredType& read : station.m_Reads)
                {
                    bool writtenBefore = std::ranges::any_of(
                        previousStations,
                        [&](const std::unique_ptr<Station>& prevStation)
                        {
                            return prevStation->m_DeclaresWrites &&
                                   std::ranges::contains(
                                       prevStation->m_Writes, read.TypeIndex, &DeclaredType::TypeIndex
                                   );
                        }
                    );

                    if (!writtenBefore)
                    {
                        RAIL_VALIDATION(
                            "{0} reads {1}, but no station before it writes {1}", station.m_Name, read.EventName
                        );
                    }
                }
            }
        }

        void ConstructGraph()
        {
            m_Dependencies.clear();
            m_Stages.clear();

            // create a node per station
            m_Dependencies.resize(m_Stations.size());

            // for each station, find out which stations it must wait on for its Read events
            for (int i = 0; i < m_Stations.size(); i++)
            {
                // get stations before it
                auto prevStations = std::span(m_Stations).first(i);

                // check its reads
                for (auto& read : m_Stations[i]->m_Reads)
                {
                    for (int j = 0; j < prevStations.size(); j++)
                    {
                        auto& prev = prevStations[i];
                        bool writtenBefore =
                            prev->m_DeclaresWrites &&
                            std::ranges::contains(prev->m_Writes, read.TypeIndex, &DeclaredType::TypeIndex);

                        // j writes something i reads
                        if (!writtenBefore)
                        {
                            m_Dependencies[i].push_back(j);
                        }
                    }
                }

                // check its writes
                for (auto& writes : m_Stations[i]->m_Writes)
                {
                    for (int j = 0; j < prevStations.size(); j++)
                    {
                        auto& prev = prevStations[j];
                        bool writtenBefore =
                            prev->m_DeclaresWrites &&
                            std::ranges::contains(prev->m_Writes, writes.TypeIndex, &DeclaredType::TypeIndex);

                        // j and i write the same thing
                        if (!writtenBefore)
                        {
                            m_Dependencies[i].push_back(j);
                        }
                    }
                }
            }

            RAIL_LOG("{}", m_Dependencies);
        }

        std::vector<std::unique_ptr<Station>> m_Stations;
        std::set<std::type_index> m_ExistingStations;
        std::shared_ptr<EventStore> m_EventStore;

        // parallel stuff ig
        std::vector<std::vector<std::size_t>> m_Dependencies;
        std::vector<std::vector<std::size_t>> m_Stages;
    };
}
