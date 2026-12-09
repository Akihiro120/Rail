#pragma once
#include "Rail/Logging.h"
#include "NetworkRailing.h"
#include <functional>

namespace Rail
{
    class Network
    {
    public:
        Network();
        ~Network();

        void Tick();
        void CreateRailing(std::function<void(NetworkRailing&)> railingFn);

        // set callbacks
        void SetLogCallback(LogCallback callback);

    private:
        NetworkRailing m_Railing;
    };
}
