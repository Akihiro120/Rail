#pragma once
#include "../Station/Station.h"
#include "Event/EventStore.h"
#include <memory>
#include <typeindex>
#include <unordered_map>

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

        template <typename T>
        void AddStation()
        {
            // ensure the station made is a newly added one
            auto [it, inserted] = m_Stations.try_emplace(std::type_index(typeid(T)));
            if (inserted)
            {
                std::unique_ptr<Station> station = std::make_unique<T>(T());

                if (!station)
                {
                    RAIL_ERROR("Failed to construct station of type");
                    return;
                }

                // run OnAttach for newly added stations
                station->m_EventStore = m_EventStore;
                station->OnAttach();
                m_EventStore->CommitEvents();

                // add station to railing
                it->second = std::move(station);
                RAIL_INFO("Station has been added");

                return;
            }

            RAIL_WARN("This station has already been added to the Rail Network");
        }

    private:
        std::unordered_map<std::type_index, std::unique_ptr<Station>> m_Stations;
        std::shared_ptr<EventStore> m_EventStore;
    };
}
