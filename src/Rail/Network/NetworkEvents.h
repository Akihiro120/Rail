#pragma once
#include "../Event/Event.h"
// #include "../Station/Station.h"

namespace Rail
{
    namespace NetworkEvents
    {
        struct Exit : public Rail::Event
        {
            Exit() = default;
        };

        // template <Concept::IsStation T> struct CreateStation
        // {
        //     std::unique_ptr<Station>
        //
        //     CreateStation()
        //     {
        //     }
        // };
    }
}
