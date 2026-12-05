#pragma once
#include <concepts>

namespace Rail
{
    class Event
    {
    public:
        Event() = default;
        virtual ~Event() = default;
    };

    // concept
    template <typename T>
    concept EventType = std::derived_from<T, Event>;
}
