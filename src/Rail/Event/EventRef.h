#pragma once
#include "EventBatch.h"

namespace Rail
{
    template <typename T> class EventRef
    {
    public:
        EventRef(EventSlot<T>& slot) : m_Slot(&slot)
        {
        }

        operator const T&() const
        {
            return m_Slot->Event;
        }
        const T& operator*() const
        {
            return m_Slot->Event;
        }
        const T* operator->() const
        {
            return &m_Slot->Event;
        }

        void Handle() const
        {
            // m_Slot->Handled = true;
            m_Slot->PendingHandled = true;
        }

        T& Mutable() const
        {
            return m_Slot->Event;
        }

    private:
        EventSlot<T>* m_Slot;
    };

}
