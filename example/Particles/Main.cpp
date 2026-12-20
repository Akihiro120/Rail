// Rail particles example
//
// A small particle simulation that uses the three parallel loops:
//
// - ParallelForEach  Simulation keeps its particles in a RAIL_DATA and moves them all in parallel each tick
// - ParallelForEach  Muffler softens every bounce event in parallel, and handles the quiet ones
// - ParallelForEach  Meter counts the loud bounces that are left, in parallel
//
// Each loop body only touches the one element it is given. Emitting events or adding particles is not allowed inside
// a parallel loop, so Simulation does both on its own thread, before and after its loop.
//
// Reporter is main-threaded, so it runs on the thread calling Tick and prints a line every simulated second.

#include <Rail.h>
#include <atomic>
#include <cmath>
#include <cstddef>

// ---- events ----

// asks Simulation to add particles
struct Spawn : public Rail::Event
{
    int Count = 0;
};

// a particle hit the floor
struct Bounce : public Rail::Event
{
    float Speed = 0.0f;
};

// how many particles are alive, sent every tick
struct Population : public Rail::Event
{
    std::size_t Count = 0;
};

// how many loud bounces there were this tick
struct LoudBounces : public Rail::Event
{
    int Count = 0;
};

// ---- data ----

// not an event: it lives in Simulation's RAIL_DATA for as long as the particle is alive
struct Particle
{
    float X = 0.0f;
    float Y = 0.0f;
    float VelocityX = 0.0f;
    float VelocityY = 0.0f;
    int Bounces = 0;
    bool HitFloor = false;
};

// ---- stations ----

// asks for a burst of particles twice a second
class Emitter : public Rail::Station
{
public:
    void OnTick(Rail::TickContext tick) override
    {
        if (tick.Number % 30 == 0)
        {
            m_Out.Emit(Spawn{.Count = 5'000});
        }
    }

private:
    RAIL_WRITE(m_Out, Spawn);
};

class Simulation : public Rail::Station
{
public:
    void OnTick(Rail::TickContext tick) override
    {
        // 1. add the requested particles. the Data can only change size here, outside a parallel loop
        for (const Spawn& spawn : m_Spawns.Observe())
        {
            for (int i = 0; i < spawn.Count; ++i)
            {
                // spread them out in a fan, the same way every run
                float angle = 0.3f + 2.5f * static_cast<float>(i) / static_cast<float>(spawn.Count);
                m_Particles.Add(Particle{
                    .Y = 10.0f,
                    .VelocityX = 6.0f * std::cos(angle),
                    .VelocityY = 6.0f * std::sin(angle),
                });
            }
        }

        // 2. move every particle in parallel. each call gets one particle and touches nothing else
        float dt = static_cast<float>(tick.DeltaTime);
        m_Particles.ParallelForEach(
            tick,
            0, // 0 lets Rail pick the chunk size
            [dt](Particle& particle)
            {
                particle.VelocityY -= 9.81f * dt;
                particle.X += particle.VelocityX * dt;
                particle.Y += particle.VelocityY * dt;

                // bounce off the floor, losing some speed
                particle.HitFloor = particle.Y < 0.0f;
                if (particle.HitFloor)
                {
                    particle.Y = -particle.Y;
                    particle.VelocityY = -particle.VelocityY * 0.6f;
                    particle.Bounces++;
                }
            }
        );

        // 3. emitting inside the loop would assert, so the bounces are emitted afterwards, on this thread
        for (const Particle& particle : m_Particles)
        {
            if (particle.HitFloor)
            {
                m_Bounces.Emit(Bounce{.Speed = particle.VelocityY});
            }
        }

        // 4. particles retire after their third bounce
        m_Particles.RemoveIf(
            [](const Particle& particle)
            {
                return particle.Bounces >= 3;
            }
        );

        m_Population.Emit(Population{.Count = m_Particles.Size()});
    }

private:
    RAIL_READ(m_Spawns, Spawn);
    RAIL_WRITE(m_Bounces, Bounce);
    RAIL_WRITE(m_Population, Population);
    RAIL_DATA(m_Particles, Particle);
};

// softens every bounce, and handles the ones that become too quiet to hear, hiding them from later stations
class Muffler : public Rail::Station
{
public:
    void OnTick(Rail::TickContext tick) override
    {
        m_Bounces.ParallelForEach(
            tick,
            0,
            [](Rail::EventRef<Bounce> bounce)
            {
                bounce.Mutable().Speed *= 0.5f;
                if (bounce->Speed < 1.0f)
                {
                    bounce.Handle();
                }
            }
        );
    }

private:
    RAIL_MODIFY(m_Bounces, Bounce);
};

// counts the bounces Muffler left unhandled
class Meter : public Rail::Station
{
public:
    void OnTick(Rail::TickContext tick) override
    {
        // the loop runs on several threads, so the count is atomic
        std::atomic<int> loud = 0;
        m_Bounces.ParallelForEach(
            tick,
            0,
            [&loud](const Bounce&)
            {
                ++loud;
            }
        );

        m_Out.Emit(LoudBounces{.Count = loud.load()});
    }

private:
    RAIL_READ(m_Bounces, Bounce);
    RAIL_WRITE(m_Out, LoudBounces);
};

// prints a line every simulated second; main-threaded, so it always runs on the thread calling Tick
class Reporter : public Rail::Station
{
public:
    RAIL_MAIN_THREADED();

    void OnTick(Rail::TickContext tick) override
    {
        for (const LoudBounces& loud : m_Loud.Observe())
        {
            m_LoudThisSecond += loud.Count;
        }

        if ((tick.Number + 1) % 60 == 0)
        {
            std::size_t alive = 0;
            for (const Population& population : m_Population.Observe())
            {
                alive = population.Count;
            }

            RAIL_LOG(
                "{:>2}s  {:>6} particles alive, {:>5} loud bounces this second",
                (tick.Number + 1) / 60,
                alive,
                m_LoudThisSecond
            );
            m_LoudThisSecond = 0;
        }
    }

private:
    RAIL_READ(m_Population, Population);
    RAIL_READ(m_Loud, LoudBounces);
    int m_LoudThisSecond = 0;
};

int main()
{
    Rail::SetLogCallback(Rail::ColoredConsoleLogCallback);

    Rail::Network network;
    network.AddStation<Emitter>();
    network.AddStation<Simulation>();
    network.AddStation<Muffler>();
    network.AddStation<Meter>();
    network.AddStation<Reporter>();

    // 10 simulated seconds at 60 ticks a second
    for (int i = 0; i < 600; ++i)
    {
        network.Tick(1.0 / 60.0);
    }
}
