#pragma once
#include <concepts>

namespace Rail
{
    struct Event
    {
    };

    namespace Concept
    {
        template <typename T>
        concept IsEvent = std::derived_from<T, ::Rail::Event>;
    }
}
