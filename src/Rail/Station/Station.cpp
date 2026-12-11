#include "Station.h"

namespace Rail
{
    Station::~Station()
    {
        RollbackChanges();
    }

    void Station::OnAttach()
    {
    }

    void Station::OnDetach()
    {
    }

    void Station::OnTick(TickContext /*tick*/)
    {
    }

    bool Station::IsActive() const
    {
        return m_Active;
    }

    void Station::Deactivate()
    {
        m_Active = false;
    }

    void Station::Activate()
    {
        m_Active = true;
    }

    void Station::Toggle()
    {
        m_Active = !m_Active;
    }

    std::string_view Station::GetName() const
    {
        return m_Name;
    }

    void Station::CommitChanges()
    {
        // commit its changes
        for (auto& batch : m_CommitList)
        {
            batch->Commit();
        }
    }

    void Station::RollbackChanges()
    {
        // rollball all its changes
        for (auto& batch : m_CommitList)
        {
            batch->Rollback();
        }
    }

    void Station::CreateAccessMap()
    {
        for (const PortBase* port : m_Ports)
        {
            auto [it, inserted] = m_AccessMap.try_emplace(port->EventType, port->Access);
            if (!inserted)
            {
                it->second = std::max(it->second, port->Access);
            }
        }
    }
}
