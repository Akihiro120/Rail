#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Station/Ports/PortBase.h"
#include "Rail/Station/TickContext.h"
#include <concepts>
#include <cstdint>
#include <string_view>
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

    // what Rail keeps for every Station: its name, and whether it ticks. a Station reaches it as Self, and anything
    // holding a Station as station->Self
    class StationSelf
    {
        friend class Network;

    public:
        StationSelf() = default;

        // it belongs to its Station, so it can't be copied away from it
        StationSelf(const StationSelf&) = delete;
        StationSelf& operator=(const StationSelf&) = delete;

        // the Station's type name, such as "Game::Enemies"
        std::string_view Name() const
        {
            return m_Name;
        }

        // whether it ticks. a Station that throws is deactivated for you
        bool IsActive() const
        {
            return m_Active;
        }

        void Activate()
        {
            m_Active = true;
        }

        void Deactivate()
        {
            m_Active = false;
        }

        void Toggle()
        {
            m_Active = !m_Active;
        }

    private:
        std::string_view m_Name;
        bool m_Active = true;
    };

    class Station
    {
        template <Concept::IsEvent T>
        friend class Read;
        template <Concept::IsEvent T>
        friend class Write;
        template <Concept::IsModifiableEvent T>
        friend class Modify;
        template <Concept::IsEvent T>
        friend class WriteDefer;
        template <Concept::IsEvent T>
        friend class WriteShared;

        template <typename T>
        friend class Resources;

        friend class Task;
        friend class Network;
        friend class PortBase;
        friend class ResourcePortBase;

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

        // Rail's built-in state for this Station: Self.Name(), Self.IsActive(), Self.Activate(), Self.Deactivate(),
        // Self.Toggle()
        StationSelf Self;

    private:
        void CreateAccessMap();
        void CommitChanges();
        void RollbackChanges();

        EventStore* m_EventStore = nullptr;

        std::vector<PortBase*> m_Ports;
        std::vector<IEventBatch*> m_CommitList;
        AccessMap m_AccessMap;
        bool m_MainThreaded = false;
        bool m_ProvidesResources = false;

        // its add order + 1 while ticking, and 0 in OnAttach, which commits before the tick like every other event;
        // shared writes use it to keep their events in add order
        std::uint32_t m_Order = 0;
    };

    namespace Concept
    {
        template <typename T>
        concept IsStation = std::derived_from<T, ::Rail::Station>;
    }

}

// signal that this station is to be ran only on the main thread
#define RAIL_MAIN_THREADED() using MainThreaded = Rail::StationMainThreaded
