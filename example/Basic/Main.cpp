#include "Rail.h"
#include <print>

struct Ping : public Rail::Event
{
    int x;
};

class Producer : public Rail::Station
{
public:
    Rail::Output<Ping> m_PingOut{this};

    virtual void OnAttach() override
    {
        Ping ping = {
            .x = 32,
        };

        m_PingOut.Produce(Rail::CreateTicket(ping));

        Ping ping2 = {
            .x = 19,
        };
        m_PingOut.Produce(Rail::CreateTicket(std::move(ping2)));

        m_PingOut.Produce(
            Rail::CreateTicket(
                Ping{
                    .x = 16,
                }
            )
        );
    }
};

class Doubler : public Rail::Station
{
public:
    Rail::InOut<Ping> m_PingIn{this};

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : m_PingIn.Dispatch())
        {
            RAIL_LOG("Before: {}", ping->x);
            ping.Mutable().x *= 2;
        }
    }
};

class Reader : public Rail::Station
{
public:
    Rail::InOut<Ping> m_PingIn{this};

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : m_PingIn.Dispatch())
        {
            RAIL_LOG("After: {}", ping->x);
            ping.Handle();
        }
    }
};

class Validator : public Rail::Station
{
public:
    Rail::Input<Ping> m_PingIn{this};

    virtual void OnTick(Rail::TickContext tick) override
    {
        // read only: Reader already handled every Ping, so there is nothing left to observe
        if (m_PingIn.HasEvents())
        {
            RAIL_ERROR("Ping is available?");
        }
    }
};

int main()
{
    Rail::Network network;
    Rail::SetLogCallback(
        [](Rail::LogType, const char* msg)
        {
            std::print("{}\n", msg);
        }
    );

    network.AddStation<Producer>();
    network.AddStation<Doubler>();
    network.AddStation<Reader>();
    network.AddStation<Validator>();

    network.Tick(0.0);
}
