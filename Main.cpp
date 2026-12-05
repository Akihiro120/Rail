#include "Event.h"
#include "Network.h"
#include "Station.h"
#include <print>

struct Ping : public Rail::Event
{
    Ping(int count) : Count(count)
    {
    }

    int Count;
};

struct Pong : public Rail::Event
{
    Pong(int count) : Count(count)
    {
    }

    int Count;
};

class AppStation : public Rail::Station
{
public:
    AppStation()
    {
    }

    virtual void OnAttach() override
    {
        Produce(Ping(23));
    }

    virtual void OnTick() override
    {
        for (const auto& event : Events<Ping>())
        {
            event.Mutable().Count *= 2;
            event.Handle();
            PrintPing(event);
        }

        Produce(Pong(120), Rail::Timing::Defer);
        for (const auto& event : Events<Pong>())
        {
            PrintPong(event);
            event.Handle();
        }
    }

    void PrintPong(const Pong& pong)
    {
        std::print("{}\n", pong.Count);
    }

    void PrintPing(const Ping& ping)
    {
        std::print("{}\n", ping.Count);
    }
};

int main()
{
    Rail::Network network({});
    network.AddStation<AppStation>();

    for (int i = 0; i < 4; i++)
    {
        network.Tick();
    }

    return 0;
}
