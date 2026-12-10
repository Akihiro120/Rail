#include "Rail.h"
#include <print>

struct Ping : public Rail::Event
{
    int x;
};

class Producer : public Rail::Station
{
public:
    using Writes = Rail::DepsList<Ping>;

    virtual void OnAttach() override
    {
        Ping ping = {
            .x = 32,
        };

        Produce(Rail::CreateTicket(ping));

        Ping ping2 = {
            .x = 19,
        };
        Produce(Rail::CreateTicket(std::move(ping2)));

        Produce(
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
    using Reads = Rail::DepsList<Ping>;

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : Dispatch<Ping>())
        {
            RAIL_LOG("Before: {}", ping->x);
            ping.Mutable().x *= 2;
        }
    }
};

class Reader : public Rail::Station
{
public:
    using Reads = Rail::DepsList<Ping>;

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (auto ping : Dispatch<Ping>())
        {
            RAIL_LOG("After: {}", ping->x);
            ping.Handle();
        }
    }
};

class Validator : public Rail::Station
{
public:
    using Reads = Rail::DepsList<Ping>;

    virtual void OnTick(Rail::TickContext tick) override
    {
        for (const auto& ping : Dispatch<Ping>())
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
