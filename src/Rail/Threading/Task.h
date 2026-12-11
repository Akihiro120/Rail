#pragma once
#include "Rail/Station/Station.h"
#include <cstdlib>

namespace Rail
{
    struct Task
    {

        Station* Station;
        double DeltaTime;
        std::uint64_t Tick;

        void operator()() const
        {
            Station->OnTick(
                TickContext{
                    .Tick = Tick,
                    .DeltaTime = DeltaTime,
                }
            );
            Station->CommitChanges();
        }
    };
}
