#pragma once
#include "NetworkRailing.h"
#include <cstdint>
#include <functional>

namespace Rail
{
    class Network
    {
    public:
        Network();
        ~Network();

        void Tick(double dt);
        void CreateRailing(std::function<void(NetworkRailing&)> railingFn);

        bool IsRunning() const;
        void Exit();

    private:
        void TickNetwork();

        NetworkRailing m_Railing;
        bool m_Running = true;
        std::uint64_t m_NetworkTick = 0;
    };
}
