#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Station/Ports/PortBase.h"
#include "Rail/Station/TickContext.h"
#include <concepts>
#include <vector>

namespace Rail
{
    struct StationMainThreaded
    {
    };

    template <typename T>
    concept IsMainThreaded = requires { typename T::MainThreaded; };

    enum class ThreadingPolicy
    {
        Allow,
        Deny
    };

    class Station
    {
        template <Concept::IsEvent T>
        friend class Read;
        template <Concept::IsEvent T>
        friend class Write;
        template <Concept::IsEvent T>
        friend class Modify;
        template <Concept::IsEvent T>
        friend class WriteDefer;

        friend class Task;
        friend class Network;
        friend class PortBase;

    public:
        Station() = default;
        virtual ~Station();

        // stations live behind a unique_ptr, so their address never changes.
        // ports hold a pointer to their station, so it must not be copied or moved
        Station(const Station&) = delete;
        Station& operator=(const Station&) = delete;

        Station(Station&&) = delete;
        Station& operator=(Station&&) = delete;

        virtual void OnAttach();
        virtual void OnDetach();
        virtual void OnTick(TickContext tick);

        bool IsActive() const;
        void Deactivate();
        void Activate();
        void Toggle();
        void CreateAccessMap();

        std::string_view GetName() const;

    private:
        void CommitChanges();
        void RollbackChanges();

        std::string_view m_Name;
        bool m_Active = true;
        EventStore* m_EventStore = nullptr;

        std::vector<PortBase*> m_Ports;
        std::vector<IEventBatch*> m_CommitList;
        AccessMap m_AccessMap;
        bool m_MainThreaded = false;
    };

    namespace Concept
    {
        template <typename T>
        concept IsStation = std::derived_from<T, ::Rail::Station>;
    }

}

// signal that this station is to be ran only on the main thread
#define RAIL_MAIN_THREADED() using MainThreaded = Rail::StationMainThreaded
