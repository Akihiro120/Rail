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
    Rail::Input<Ping> m_PingIn{this};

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
    Rail::Input<Ping> m_PingIn{this};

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
        for (const auto& ping : m_PingIn.Dispatch())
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

    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Producer>();
            railing.AddStation<Doubler>();
            railing.AddStation<Reader>();
            railing.AddStation<Validator>();
        }
    );

    network.Tick(0.0);
}
