#pragma once
#include "../Event/Event.h"

namespace Rail
{
    namespace NetworkEvents
    {
        struct Exit : public Rail::Event
        {
            Exit() = default;
        };
    }
}
