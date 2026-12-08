#include "Event/Event.h"
#include "Network/Network.h"
#include "Station/Station.h"
#include <print>

void Rail_LogCallback(Rail::LogType type, const char* msg)
{
    if (type == Rail::LogType::Info)
    {
        std::print("INFO: {}\n", msg);
    }

    if (type == Rail::LogType::Warn)
    {
        std::print("WARN: {}\n", msg);
    }

    if (type == Rail::LogType::Validation)
    {
        std::print("Validation: {}\n", msg);
        std::exit(EXIT_FAILURE);
    }

    if (type == Rail::LogType::Error)
    {
        std::print("ERROR: {}\n", msg);
        std::exit(EXIT_FAILURE);
    }
}

struct Ping : public Rail::Event
{
    int x;
};

struct Pong : public Rail::Event
{
    int x;
};

class Station1 : public Rail::Station
{
public:
    Station1()
    {
    }

    virtual void OnAttach() override
    {
        Produce(
            Ping{
                .x = 32,
            }
        );
    }

    virtual void OnTick() override
    {
        std::print("Station 1\n");
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("{}\n", ping->x);
            ping.Mutable().x *= 2;
        }
    }
};

class Station2 : public Rail::Station
{
public:
    Station2()
    {
    }

    virtual void OnAttach() override
    {
    }

    virtual void OnTick() override
    {
        std::print("Station 2\n");
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("{}\n", ping->x);
            ping.Mutable().x *= 2;
            ping.Handle();
        }
    }
};

class Station3 : public Rail::Station
{
public:
    Station3()
    {
    }

    virtual void OnAttach() override
    {
    }

    virtual void OnTick() override
    {
        std::print("Station 3\n");
        for (const auto& ping : Dispatch<Ping>())
        {
            std::print("{}\n", ping->x);
        }
    }
};

int main()
{
    Rail::Network network;
    network.SetLogCallback(Rail_LogCallback);
    network.CreateRailing(
        [](Rail::NetworkRailing& railing)
        {
            railing.AddStation<Station1>();
            railing.AddStation<Station2>();
            railing.AddStation<Station3>();
        }
    );

    network.Tick();
}
