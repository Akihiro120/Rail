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
            try
            {
                StationPtr->OnTick(
                    TickContext{
                        .Tick = Tick,
                        .DeltaTime = DeltaTime,
                    }
                );
                StationPtr->CommitChanges();
            }
            catch (const std::exception& e)
            {
                RAIL_ERROR("{}", e.what());
                RAIL_LOG("Error found for station {}, deactivating station", StationPtr->GetName());
                StationPtr->RollbackChanges();
                StationPtr->Deactivate();
            }
        }
    };
}
