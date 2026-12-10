#pragma once
#include <cstdint>

namespace Rail
{
    struct TickContext
    {
        std::uint64_t Tick = 0;
        double DeltaTime = 0.0;
    };
}
