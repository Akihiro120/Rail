#pragma once
#include <concepts>
#include <type_traits>

namespace Rail
{
    struct Event
    {
    };

    // marks an event read-only, see RAIL_READ_ONLY
    struct EventReadOnly
    {
    };

    namespace Concept
    {
        // any class that can be moved can be an event; inheriting Rail::Event is optional. pointers, references,
        // const types and built-in types like int are not events
        template <typename T>
        concept IsEvent = std::is_class_v<T> && std::movable<T>;

        template <typename T>
        concept IsReadOnlyEvent =
            requires { typename T::ReadOnly; } && std::same_as<typename T::ReadOnly, EventReadOnly>;

        // what a modify port takes: an event that isn't read-only
        template <typename T>
        concept IsModifiableEvent = IsEvent<T> && !IsReadOnlyEvent<T>;
    }
}

// signal that this event can only be read and written, never modified or handled
#define RAIL_READ_ONLY() using ReadOnly = Rail::EventReadOnly
