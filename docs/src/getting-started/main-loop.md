# The main loop

Rail doesn't own your loop. You call `Tick` as often as you like, with the time that passed.

## Running until a Station says stop

Any Station can end the program by emitting `Rail::NetworkEvents::Exit`. After that tick, `IsRunning()` returns
`false`.

```cpp
class Window : public Rail::Station
{
    RAIL_MAIN_THREADED(); // window systems must run on the main thread
    RAIL_WRITE(m_Exit, Rail::NetworkEvents::Exit);

    void OnTick(Rail::TickContext tick) override
    {
        if (CloseButtonPressed())
        {
            m_Exit.Emit({});
        }
    }
};

int main()
{
    Rail::Network network;
    network.EnableDefaultCallbacks(); // print Rail's log messages in color
    network.AddStation<Window>();
    // ... the rest of your Stations

    auto last = std::chrono::steady_clock::now();
    while (network.IsRunning())
    {
        auto now = std::chrono::steady_clock::now();
        network.Tick(std::chrono::duration<double>(now - last).count());
        last = now;
    }
}
```

You can also stop it from outside with `network.Exit()`.

## A fixed timestep

For physics or a game server, tick at a fixed rate and let the loop catch up:

```cpp
constexpr double Step = 1.0 / 60.0;
double pending = 0.0;
auto last = std::chrono::steady_clock::now();

while (network.IsRunning())
{
    auto now = std::chrono::steady_clock::now();
    pending += std::chrono::duration<double>(now - last).count();
    last = now;

    while (pending >= Step && network.IsRunning())
    {
        network.Tick(Step);
        pending -= Step;
    }
}
```

Inside a Station, `tick.DeltaTime` is the value you passed and `tick.Tick` counts ticks from 0.

## Threads

By default Rail uses half the hardware threads, counting the thread that calls `Tick`. To choose:

```cpp
Rail::Network network;
network.SetNumberOfWorkers(4); // 4 threads in total; 1 runs everything on the calling thread
```

Call it once, before the first tick. The thread count can't change after the threads exist; a later call logs a
warning and is ignored.

## One network per program

Only one `Rail::Network` can exist at a time. Create it once, for example in `main`, and keep it until the program
ends. Creating a second one while the first exists logs a fatal error and exits, in every build.
