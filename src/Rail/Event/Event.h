#pragma once
#include <concepts>
#include <type_traits>

namespace Rail
{
    struct Event
    {
    };

    namespace Concept
    {
        // any class that can be moved can be an event; inheriting Rail::Event is optional. pointers, references,
        // const types and built-in types like int are not events
        template <typename T>
        concept IsEvent = std::is_class_v<T> && std::movable<T>;
    }
}
