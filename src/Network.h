#pragma once
#include "Station.h"
#include <assert.h>
#include <memory>
#include <vector>

namespace Rail
{

    struct NetworkSpecification
    {
    };

    class Network
    {
    public:
        Network(const NetworkSpecification& spec);
        ~Network();

        // delete move and copy constructors and operations
        Network(const Network& n) = delete;
        Network(Network&& n) = delete;
        Network& operator=(const Network& n) = delete;
        Network& operator=(Network&& other) = delete;

        template <StationType T> void AddStation()
        {
            std::unique_ptr<Station> station = std::make_unique<T>();
            station->m_EventStore = m_EventStore;
            station->OnAttach();
            m_EventStore->Commit();

            m_GraphNetwork.push_back(std::move(station));
        }

        void Tick();

    private:
        NetworkSpecification m_Spec;

        std::vector<std::unique_ptr<Station>> m_GraphNetwork;
        std::shared_ptr<EventStore> m_EventStore;
    };
}
