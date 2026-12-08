#include "Event/Event.h"
#include "Network/Network.h"
#include "Station/Station.h"
#include <print>

struct Ping : public Rail::Event
{
    int x;
};

class Producer : public Rail::Station
{
public:
    virtual void OnAttach() override
    {
        Produce(
            Ping{
                .x = 32,
            }
        );
    }
};

class Doubler : public Rail::Station
{
public:
    virtual void OnTick() override
    {
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("Before: {}\n", ping->x);
            ping.Mutable().x *= 2;
        }
    }
};

class Reader : public Rail::Station
{
public:
    virtual void OnTick() override
    {
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("After: {}\n", ping->x);
            ping.Handle();
        }
    }
};

class Validator : public Rail::Station
{
public:
    virtual void OnTick() override
    {
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("Ping is not handled?\n");
        }
    }
};

int main()
{
    Rail::Network network;
    network.SetLogCallback(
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

    network.Tick();
}
