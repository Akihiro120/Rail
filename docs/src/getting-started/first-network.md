# Your first network

This page builds a complete program in four steps: define events, write Stations, add them to a network, and tick it.

## 1. Define events

An event is any class that can be moved. It carries data from one Station to the next, and lasts one tick.

```cpp
struct KeyPressed
{
    int Key = 0;
};

struct PlayerMoved
{
    float X = 0;
    float Y = 0;
};
```

## 2. Write Stations

A Station is a class that derives from `Rail::Station`, declares **ports** for the events it uses, and does its work in
`OnTick`.

```cpp
#include "Rail.h"

// turns key presses into movement
class Player : public Rail::Station
{
    RAIL_READ(m_Keys, KeyPressed);      // reads key presses
    RAIL_WRITE(m_Moved, PlayerMoved);   // writes where the player went

    float m_X = 0;
    float m_Y = 0;

    void OnTick(Rail::TickContext tick) override
    {
        float speed = 5.0f * static_cast<float>(tick.DeltaTime);

        for (const KeyPressed& key : m_Keys)
        {
            if (key.Key == 'D') m_X += speed;
            if (key.Key == 'A') m_X -= speed;
        }

        m_Moved.Emit({.X = m_X, .Y = m_Y});
    }
};

// plays a footstep when the player moves
class Audio : public Rail::Station
{
    RAIL_READ(m_Moved, PlayerMoved);

    void OnTick(Rail::TickContext tick) override
    {
        if (const PlayerMoved* moved = m_Moved.Latest())
        {
            RAIL_LOG("footstep at {}, {}", moved->X, moved->Y);
        }
    }
};

// pretends to be a keyboard
class Keyboard : public Rail::Station
{
    RAIL_WRITE(m_Keys, KeyPressed);

    void OnTick(Rail::TickContext tick) override
    {
        m_Keys.Emit({.Key = 'D'});
    }
};
```

The port macros declare a member and connect it to the Station. `RAIL_READ(m_Keys, KeyPressed)` is the same as writing
`Rail::Read<KeyPressed> m_Keys{this};`.

## 3. Add them to a network

```cpp
int main()
{
    Rail::SetLogCallback(Rail::ColoredConsoleLogCallback); // print log messages
    Rail::EnableRailLogs(Rail::LogType::Warn);             // and Rail's warnings, while developing

    Rail::Network network;
    network.AddStation<Keyboard>();
    network.AddStation<Player>();
    network.AddStation<Audio>();
```

**Order matters.** A Station only sees events from Stations added before it. `Player` reads what `Keyboard` writes, so
`Keyboard` goes first. If you get it backwards, Rail warns you on the first tick:

```
17:14:53.821  WARN   rail  Player (#0) reads KeyPressed, but Keyboard (#1) writes it later, so Player never sees ...
```

## 4. Tick it

```cpp
    for (int frame = 0; frame < 3; ++frame)
    {
        network.Tick(1.0 / 60.0);
    }
}
```

Each `Tick` runs every Station once. `Keyboard` runs first, then `Player`, then `Audio`, and the events are cleared at
the end of the tick.

## What Rail did for you

- It checked on the first tick that every event someone reads is written by someone. Rail prints only its errors unless
  you ask for more, which is why `main` turns its warnings on too.
- It worked out the order from the ports: `Player` waits for `Keyboard`, `Audio` waits for `Player`.
- If you add a Station that shares no events with these, such as a `Weather` system, it runs at the same time as them,
  on another thread, with no extra code.

Next: [The main loop](main-loop.md) turns this into a program that runs until it's told to stop.
