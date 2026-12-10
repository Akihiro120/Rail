#include "Station.h"

namespace Rail
{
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
}
