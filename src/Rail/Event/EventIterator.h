#pragma once
#include "EventBatch.h"
#include "EventRef.h"
#include <cstddef>
#include <iterator>
#include <type_traits>

namespace Rail
{
    // steps over the unhandled events of a batch, so a port can be used in a range-for directly. read ports hand out
    // const T&, modify ports hand out EventRef<T>
    template <typename T, bool Mutable>
    class EventIterator
    {
        using Slot = std::conditional_t<Mutable, EventSlot<T>, const EventSlot<T>>;

    public:
        using iterator_concept = std::forward_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = std::conditional_t<Mutable, EventRef<T>, T>;

        EventIterator() = default;

        EventIterator(Slot* current, Slot* end) : m_Current(current), m_End(end)
        {
            SkipHandled();
        }

        decltype(auto) operator*() const
        {
            if constexpr (Mutable)
            {
                return EventRef<T>(*m_Current);
            }
            else
            {
                return static_cast<const T&>(m_Current->Event);
            }
        }

        EventIterator& operator++()
        {
            ++m_Current;
            SkipHandled();
            return *this;
        }

        EventIterator operator++(int)
        {
            EventIterator before = *this;
            ++*this;
            return before;
        }

        bool operator==(const EventIterator& other) const
        {
            return m_Current == other.m_Current;
        }

    private:
        void SkipHandled()
        {
            while (m_Current != m_End && m_Current->Handled)
            {
                ++m_Current;
            }
        }

        Slot* m_Current = nullptr;
        Slot* m_End = nullptr;
    };
}
