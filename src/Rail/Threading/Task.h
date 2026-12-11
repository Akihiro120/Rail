#pragma once
#include "Rail/Station/Station.h"
#include <cstdlib>

namespace Rail
{
    struct Task
    {

        Station* StationPtr;
        double DeltaTime;
        std::uint64_t Tick;

        void operator()() const
        {
            StationPtr->OnTick(
                TickContext{
                    .Tick = Tick,
                    .DeltaTime = DeltaTime,
                }
            );
            StationPtr->CommitChanges();
        }
    };
}
