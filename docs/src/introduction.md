# Rail

Rail is a small C++23 framework for splitting a program into **Stations** that talk to each other only through typed
**Events**. Each Station declares which events it reads and writes, and Rail uses that to run Stations in parallel
wherever it's safe, without you writing any locks, jobs or thread code.

```cpp
struct Ping
{
    int x = 0;
};

class Producer : public Rail::Station
{
    RAIL_WRITE(m_Out, Ping);

    void OnTick(Rail::TickContext tick) override
    {
        m_Out.Emit({.x = 1});
    }
};

class Printer : public Rail::Station
{
    RAIL_READ(m_In, Ping);

    void OnTick(Rail::TickContext tick) override
    {
        for (const Ping& ping : m_In)
        {
            RAIL_LOG("ping {}", ping.x);
        }
    }
};
```

## The one rule to remember

**Stations behave as if they ran one at a time, in the order you added them.** A Station sees what earlier Stations
wrote this tick, and never what later ones did. Running on more threads changes how long a tick takes, never what it
computes, so a bug you can reproduce on one thread reproduces on any number of threads.

Rail gets parallelism out of that rule by looking at the ports: two Stations that share no event types, or only read
the same ones, can't affect each other, so they run at the same time.

## What it's for

Anything that runs in ticks or frames and splits naturally into systems:

- **Games and engines.** Input, gameplay, physics, AI, audio and rendering as Stations, with any graphics API.
- **Simulations.** Many independent systems updated every step, with large data sets split over threads.
- **Servers with a tick.** A game server or a MUD, where player commands are events and world systems are Stations.

## What it isn't

Rail is the core that runs your systems. It doesn't include a renderer, an entity system, a physics engine, input,
networking or asset loading; those are yours to build as Stations, and [Designing with Rail](design/patterns.md) shows
how.

## Where to go next

- [Installation](getting-started/installation.md) and [Your first network](getting-started/first-network.md) get a
  program running.
- [Core concepts](concepts/events.md) explains events, Stations, ports and ticks.
- [Patterns](design/patterns.md) and [Structuring a game](design/game.md) show how to lay out a real program.
- [API reference](reference/api.md) lists everything in one place.
