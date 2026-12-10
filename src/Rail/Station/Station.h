#pragma once
#include "Rail/Event/Event.h"
#include "Rail/Event/EventStore.h"
#include "Rail/Station/TickContext.h"
#include "Rail/Station/TypeList.h"
#include <concepts>
#include <memory>
#include <vector>

namespace Rail
{
    class Station
    {
        template <Concept::IsEvent T> friend class Input;
        template <Concept::IsEvent T> friend class Output;
        template <Concept::IsEvent T> friend class InOut;

        friend class NetworkRailing;

    public:
        Station() = default;
        virtual ~Station() = default;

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

        std::string_view GetName() const;

        std::shared_ptr<EventStore> GetEventStore() const
        {
            return m_EventStore;
        }

    protected:
    private:
        std::string_view m_Name;
        bool m_Active = true;
        std::shared_ptr<EventStore> m_EventStore;

        bool m_DeclaresReads = false;
        bool m_DeclaresWrites = false;
        std::vector<DeclaredType> m_Reads;
        std::vector<DeclaredType> m_Writes;
    };

    namespace Concept
    {
        template <typename T>
        concept IsStation = std::derived_from<T, ::Rail::Station>;
    }
}
