#pragma once
#include "NetworkRailing.h"
#include "Rail/Logging.h"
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

        bool IsRunning() const;
        void Exit();

    private:
        NetworkRailing m_Railing;
        bool m_Running = true;
    };
}
