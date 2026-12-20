// Rail stress test
//
// The same idea as example/Benchmark, at a much bigger scale: millions of events, hundreds of stations and loops over
// millions of elements. Every scenario runs once on a single thread and once with several threads, so it shows how
// Rail holds up when a network is pushed far past a typical frame, and how much the threads give back.
//
// Each scenario builds a fresh network, ticks it a few times to warm up, then times a fixed number of ticks. This is
// repeated several times; the median time per tick is reported, with the spread between runs. Every run also sums
// what its stations consumed, and all runs of a scenario must give the same sum, whatever the thread count.
//
// The last section reruns three scenarios at every thread count up to the hardware's, to show how they scale.
//
// Usage: Stress [ticks] [runs] [threads]
// threads is passed to SetThreadCount and counts the thread calling Tick. Default: half the hardware threads.
// Build in Release for meaningful numbers: Debug builds keep every RAIL_ASSERT.

#include <Rail.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// ---- events ----

struct Value : public Rail::Event
{
    std::uint64_t X = 0;
};

// one event type per pipeline step, so pipelines never share a type
template <int N> struct Lane : public Rail::Event
{
    std::uint64_t X = 0;
};

// carries its index, so a parallel observer can write its result into its own slot
struct Item : public Rail::Event
{
    std::uint64_t X = 0;
    std::size_t Index = 0;
};

// the game frame's events
struct FrameInput : public Rail::Event
{
    std::uint64_t Seed = 0;
};

template <int N> struct SystemReport : public Rail::Event
{
    std::uint64_t Sum = 0;
};

namespace
{
    // what the stations of the current run consumed, so the compiler can't remove the work
    std::uint64_t g_Sink = 0;

    // stations that run at the same time must never write to g_Sink directly. each one sums into its own LocalSink,
    // which adds to g_Sink when the station is destroyed, on the thread that owns the network
    class LocalSink
    {
    public:
        LocalSink() = default;
        LocalSink(const LocalSink&) = delete;
        LocalSink& operator=(const LocalSink&) = delete;

        ~LocalSink()
        {
            g_Sink += m_Sum;
        }

        void Add(std::uint64_t value)
        {
            m_Sum += value;
        }

    private:
        std::uint64_t m_Sum = 0;
    };

    // a chain of 40 dependent multiplies, tens of nanoseconds. Adding the round number stops the optimiser folding it
    std::uint64_t HeavyMix(std::uint64_t x)
    {
        for (std::uint64_t round = 0; round < 40; ++round)
        {
            x = (x ^ (x >> 31)) * 0xbf58476d1ce4e5b9ULL + round;
        }
        return x;
    }

    // a single multiply and add, a few nanoseconds
    std::uint64_t LightMix(std::uint64_t x)
    {
        return x * 6364136223846793005ULL + 1442695040888963407ULL;
    }
}

// ---- stations: moving events ----

// produces `count` Value events every tick
class ValueProducer : public Rail::Station
{
public:
    explicit ValueProducer(int count) : m_Count(count)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        for (int i = 0; i < m_Count; ++i)
        {
            m_ValueOut.Emit(Value{.X = tick.Number + i});
        }
    }

private:
    RAIL_WRITE(m_ValueOut, Value);
    int m_Count;
};

// reads every Value through Dispatch and handles it
class ValueConsumer : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto value : m_ValueIn.Dispatch())
        {
            m_Sink.Add(value->X);
            value.Handle();
        }
    }

private:
    RAIL_MODIFY(m_ValueIn, Value);
    LocalSink m_Sink;
};

// reads every Value through Observe and does light work on it
template <int N> class ValueObserver : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (const Value& value : m_ValueIn.Observe())
        {
            m_Sink.Add(LightMix(value.X + N));
        }
    }

private:
    RAIL_READ(m_ValueIn, Value);
    LocalSink m_Sink;
};

// ---- stations: many stations ----

// does `rounds` heavy mixes on its own data and shares nothing, so every HeavyStation can run at the same time
template <int N> class HeavyStation : public Rail::Station
{
public:
    explicit HeavyStation(int rounds) : m_Rounds(rounds)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        std::uint64_t x = tick.Number * 0x9E3779B97F4A7C15ULL + N;
        for (int i = 0; i < m_Rounds; ++i)
        {
            x = HeavyMix(x);
        }
        m_Sink.Add(x);
    }

private:
    int m_Rounds;
    LocalSink m_Sink;
};

// does nothing; measures the cost of a station on its own
template <int N> class IdleStation : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
    }
};

// pipeline P, step 0: produces `count` events every tick
template <int P, int Depth> class LaneSource : public Rail::Station
{
public:
    explicit LaneSource(int count) : m_Count(count)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        for (int i = 0; i < m_Count; ++i)
        {
            m_Out.Emit(Lane<P * Depth>{.X = tick.Number * 1'000'003ULL + i + P});
        }
    }

private:
    RAIL_WRITE(m_Out, Lane<P * Depth>);
    int m_Count;
};

// pipeline P, step K: does heavy work on every event of step K - 1 and passes it on as step K
template <int P, int Depth, int K> class LaneRelay : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto event : m_In.Dispatch())
        {
            m_Out.Emit(Lane<P * Depth + K>{.X = HeavyMix(event->X)});
            event.Handle();
        }
    }

private:
    RAIL_MODIFY(m_In, Lane<P * Depth + K - 1>);
    RAIL_WRITE(m_Out, Lane<P * Depth + K>);
};

// pipeline P, last step: consumes everything
template <int P, int Depth> class LaneSink : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto event : m_In.Dispatch())
        {
            m_Sink.Add(event->X);
            event.Handle();
        }
    }

private:
    RAIL_MODIFY(m_In, Lane<P * Depth + Depth - 1>);
    LocalSink m_Sink;
};

// ---- stations: parallel loops ----

// owns `count` numbers and updates every one of them each tick with ParallelForEach
class DataLoop : public Rail::Station
{
public:
    DataLoop(int count, bool heavy) : m_Heavy(heavy)
    {
        m_Values.Reserve(count);
        for (int i = 0; i < count; ++i)
        {
            m_Values.Add(static_cast<std::uint64_t>(i) * 0x9E3779B97F4A7C15ULL);
        }
    }

    ~DataLoop() override
    {
        for (std::uint64_t value : m_Values)
        {
            m_Sink.Add(value);
        }
    }

    void OnTick(Rail::TickContext tick) override
    {
        if (m_Heavy)
        {
            m_Values.ParallelForEach(tick, 0, [](std::uint64_t& value) { value = HeavyMix(value); });
        }
        else
        {
            m_Values.ParallelForEach(tick, 0, [](std::uint64_t& value) { value = LightMix(value); });
        }
    }

private:
    RAIL_DATA(m_Values, std::uint64_t);
    bool m_Heavy;
    LocalSink m_Sink;
};

// the same work as DataLoop in a plain for loop, as the baseline
class SerialLoop : public Rail::Station
{
public:
    SerialLoop(int count, bool heavy) : m_Heavy(heavy)
    {
        for (int i = 0; i < count; ++i)
        {
            m_Values.push_back(static_cast<std::uint64_t>(i) * 0x9E3779B97F4A7C15ULL);
        }
    }

    ~SerialLoop() override
    {
        for (std::uint64_t value : m_Values)
        {
            m_Sink.Add(value);
        }
    }

    void OnTick(Rail::TickContext) override
    {
        for (std::uint64_t& value : m_Values)
        {
            value = m_Heavy ? HeavyMix(value) : LightMix(value);
        }
    }

private:
    std::vector<std::uint64_t> m_Values;
    bool m_Heavy;
    LocalSink m_Sink;
};

// emits `count` Items every tick
class ItemProducer : public Rail::Station
{
public:
    explicit ItemProducer(int count) : m_Count(count)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        for (int i = 0; i < m_Count; ++i)
        {
            m_Out.Emit(Item{.X = tick.Number * 1'000'003ULL + static_cast<std::uint64_t>(i), .Index = static_cast<std::size_t>(i)});
        }
    }

private:
    RAIL_WRITE(m_Out, Item);
    int m_Count;
};

// reads every Item with ParallelForEach, writing each result into its own slot
class ObserveLoop : public Rail::Station
{
public:
    explicit ObserveLoop(int count) : m_Results(count)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        m_In.ParallelForEach(tick, 0, [this](const Item& item) { m_Results[item.Index] = HeavyMix(item.X); });

        for (std::uint64_t result : m_Results)
        {
            m_Sink.Add(result);
        }
    }

private:
    RAIL_READ(m_In, Item);
    std::vector<std::uint64_t> m_Results;
    LocalSink m_Sink;
};

// changes every Item in place with ParallelForEach
class DispatchLoop : public Rail::Station
{
public:
    void OnTick(Rail::TickContext tick) override
    {
        m_In.ParallelForEach(tick, 0, [](Rail::EventRef<Item> item) { item.Mutable().X = HeavyMix(item->X); });
    }

private:
    RAIL_MODIFY(m_In, Item);
};

// consumes the Items a DispatchLoop changed
class ItemConsumer : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (const Item& item : m_In.Observe())
        {
            m_Sink.Add(item.X);
        }
    }

private:
    RAIL_READ(m_In, Item);
    LocalSink m_Sink;
};

// ---- stations: a game frame ----
//
//   Input (main thread) -> Physics, Particles, 8 x AI, Audio, all side by side -> Renderer (main thread)
//
// Each system owns its own data and reports a sum; the renderer reads the reports, the way a real renderer would read
// what the systems produced.

struct Body
{
    float X = 0.0f, Y = 0.0f, Z = 0.0f;
    float VX = 0.0f, VY = 0.0f, VZ = 0.0f;
};

// fills the frame's input on the thread calling Tick, as a window would
class GameInput : public Rail::Station
{
public:
    RAIL_MAIN_THREADED();

    void OnTick(Rail::TickContext tick) override
    {
        m_Out.Emit(FrameInput{.Seed = tick.Number});
    }

private:
    RAIL_WRITE(m_Out, FrameInput);
};

// moves and bounces `count` bodies with ParallelForEach
class GamePhysics : public Rail::Station
{
public:
    explicit GamePhysics(int count)
    {
        m_Bodies.Reserve(count);
        for (int i = 0; i < count; ++i)
        {
            float f = static_cast<float>(i % 1000);
            m_Bodies.Add(Body{.X = f, .Y = f * 0.5f, .Z = -f, .VX = 1.0f, .VY = 0.5f, .VZ = -0.25f});
        }
    }

    void OnTick(Rail::TickContext tick) override
    {
        for (const FrameInput& input : m_Input.Observe())
        {
            (void)input;
        }

        constexpr float dt = 1.0f / 60.0f;
        m_Bodies.ParallelForEach(
            tick,
            0,
            [](Body& body)
            {
                body.VY -= 9.8f * dt;
                body.X += body.VX * dt;
                body.Y += body.VY * dt;
                body.Z += body.VZ * dt;
                if (body.Y < 0.0f)
                {
                    body.Y = -body.Y;
                    body.VY = -body.VY * 0.9f;
                }
            }
        );

        m_Report.Emit(SystemReport<0>{.Sum = static_cast<std::uint64_t>(m_Bodies[0].Y * 1000.0f)});
    }

private:
    RAIL_READ(m_Input, FrameInput);
    RAIL_WRITE(m_Report, SystemReport<0>);
    RAIL_DATA(m_Bodies, Body);
};

// ages `count` cheap particles with ParallelForEach
class GameParticles : public Rail::Station
{
public:
    explicit GameParticles(int count)
    {
        m_Life.Reserve(count);
        for (int i = 0; i < count; ++i)
        {
            m_Life.Add(static_cast<std::uint32_t>(i));
        }
    }

    void OnTick(Rail::TickContext tick) override
    {
        m_Life.ParallelForEach(tick, 0, [](std::uint32_t& life) { life = life * 1664525u + 1013904223u; });
        m_Report.Emit(SystemReport<1>{.Sum = m_Life[0]});
    }

private:
    RAIL_WRITE(m_Report, SystemReport<1>);
    RAIL_DATA(m_Life, std::uint32_t);
};

// `count` agents doing a heavy decision each, with ParallelForEach
template <int N> class GameAI : public Rail::Station
{
public:
    explicit GameAI(int count)
    {
        m_Agents.Reserve(count);
        for (int i = 0; i < count; ++i)
        {
            m_Agents.Add(static_cast<std::uint64_t>(i) * 31 + N);
        }
    }

    ~GameAI() override
    {
        for (std::uint64_t agent : m_Agents)
        {
            m_Sink.Add(agent);
        }
    }

    void OnTick(Rail::TickContext tick) override
    {
        std::uint64_t seed = 0;
        for (const FrameInput& input : m_Input.Observe())
        {
            seed = input.Seed;
        }
        m_Agents.ParallelForEach(tick, 0, [seed](std::uint64_t& agent) { agent = HeavyMix(agent ^ seed); });
    }

private:
    RAIL_READ(m_Input, FrameInput);
    RAIL_DATA(m_Agents, std::uint64_t);
    LocalSink m_Sink;
};

// a single heavy station with no parallel loop, like a mixer or a script runner
class GameAudio : public Rail::Station
{
public:
    void OnTick(Rail::TickContext tick) override
    {
        std::uint64_t x = tick.Number;
        for (int i = 0; i < 4'000; ++i)
        {
            x = HeavyMix(x);
        }
        m_Report.Emit(SystemReport<2>{.Sum = x});
    }

private:
    RAIL_WRITE(m_Report, SystemReport<2>);
};

// reads every report on the thread calling Tick, as a renderer would
class GameRenderer : public Rail::Station
{
public:
    RAIL_MAIN_THREADED();

    void OnTick(Rail::TickContext) override
    {
        for (const auto& report : m_Physics.Observe())
        {
            m_Sink.Add(report.Sum);
        }
        for (const auto& report : m_Particles.Observe())
        {
            m_Sink.Add(report.Sum);
        }
        for (const auto& report : m_Audio.Observe())
        {
            m_Sink.Add(report.Sum);
        }
    }

private:
    RAIL_READ(m_Physics, SystemReport<0>);
    RAIL_READ(m_Particles, SystemReport<1>);
    RAIL_READ(m_Audio, SystemReport<2>);
    LocalSink m_Sink;
};

// ---- harness ----

namespace
{
    using Clock = std::chrono::steady_clock;

    struct Config
    {
        int Ticks = 50;
        int WarmupTicks = 5;
        int Runs = 5;
        int Threads = 1; // used for the threaded column, set in main
    };

    // timings of one scenario at one thread count
    struct Timing
    {
        double MedianNs = 0.0; // median time per tick
        double Spread = 0.0;   // (slowest - fastest) / median across runs
        std::vector<std::uint64_t> Sums;
    };

    struct Result
    {
        std::string Name;
        std::string Note;
        std::uint64_t ItemsPerTick = 0; // events or elements handled per tick
        Timing Single;
        Timing Threaded;

        bool Consistent() const
        {
            std::uint64_t first = Single.Sums.front();
            auto same = [first](std::uint64_t sum) { return sum == first; };
            return std::ranges::all_of(Single.Sums, same) && std::ranges::all_of(Threaded.Sums, same);
        }

        double Speedup() const
        {
            return Single.MedianNs / Threaded.MedianNs;
        }
    };

    // adds S<Offset + 0>, S<Offset + 1>, ... so each station has its own type
    template <template <int> class S, int Offset, int... Ns, typename... Args>
    void AddEach(Rail::Network& network, std::integer_sequence<int, Ns...>, Args... args)
    {
        (network.AddStation<S<Offset + Ns>>(args...), ...);
    }

    // adds one pipeline: source -> Depth - 2 relays -> sink
    template <int P, int Depth, int... Ks>
    void AddPipeline(Rail::Network& network, int count, std::integer_sequence<int, Ks...>)
    {
        network.AddStation<LaneSource<P, Depth>>(count);
        (network.AddStation<LaneRelay<P, Depth, Ks + 1>>(), ...);
        network.AddStation<LaneSink<P, Depth>>();
    }

    template <int Depth, int... Ps>
    void AddPipelines(Rail::Network& network, int count, std::integer_sequence<int, Ps...>)
    {
        (AddPipeline<Ps, Depth>(network, count, std::make_integer_sequence<int, Depth - 2>{}), ...);
    }

    template <typename Setup> Timing Time(const Config& config, int threads, Setup& setup)
    {
        std::vector<double> samples;
        Timing timing;

        for (int run = 0; run < config.Runs; ++run)
        {
            g_Sink = 0;
            {
                Rail::Network network;
                network.SetThreadCount(threads);
                setup(network);

                for (int i = 0; i < config.WarmupTicks; ++i)
                {
                    network.Tick(0.0);
                }

                auto start = Clock::now();
                for (int i = 0; i < config.Ticks; ++i)
                {
                    network.Tick(0.0);
                }
                auto elapsed = std::chrono::duration<double, std::nano>(Clock::now() - start).count();

                samples.push_back(elapsed / config.Ticks);
            }
            // the network is destroyed, so every LocalSink has reported
            timing.Sums.push_back(g_Sink);
        }

        std::ranges::sort(samples);
        timing.MedianNs = samples[samples.size() / 2];
        timing.Spread = (samples.back() - samples.front()) / timing.MedianNs;
        return timing;
    }

    template <typename Setup>
    Result Measure(std::string name, std::string note, std::uint64_t itemsPerTick, const Config& config, Setup setup)
    {
        return Result{
            .Name = std::move(name),
            .Note = std::move(note),
            .ItemsPerTick = itemsPerTick,
            .Single = Time(config, 1, setup),
            .Threaded = Time(config, config.Threads, setup),
        };
    }

    std::string FormatTime(double ns)
    {
        if (ns >= 1'000'000.0)
        {
            return std::format("{:.2f} ms", ns / 1'000'000.0);
        }
        if (ns >= 1'000.0)
        {
            return std::format("{:.2f} us", ns / 1'000.0);
        }
        return std::format("{:.1f} ns", ns);
    }

    void PrintHeader(const Config& config)
    {
        std::string threaded = std::format("{} threads", config.Threads);
        std::println(
            "{:<44} {:>8} {:>11} {:>11} {:>8} {:>10} {:>7} {:>6}",
            "scenario",
            "items",
            "1 thread",
            threaded,
            "speedup",
            "per item",
            "spread",
            "check"
        );
        std::println("{}", std::string(112, '-'));
    }

    void PrintResult(const Result& result)
    {
        std::string perItem = "-";
        if (result.ItemsPerTick > 0)
        {
            perItem = FormatTime(result.Threaded.MedianNs / static_cast<double>(result.ItemsPerTick));
        }

        std::println(
            "{:<44} {:>8} {:>11} {:>11} {:>7.2f}x {:>10} {:>6.0f}% {:>6}",
            result.Name,
            result.ItemsPerTick,
            FormatTime(result.Single.MedianNs),
            FormatTime(result.Threaded.MedianNs),
            result.Speedup(),
            perItem,
            std::max(result.Single.Spread, result.Threaded.Spread) * 100.0,
            result.Consistent() ? "ok" : "FAIL"
        );
        std::println("  {}", result.Note);
    }

    int ParseOr(std::string_view text, int fallback)
    {
        int value = 0;
        auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        return (ec == std::errc{} && ptr == text.data() + text.size() && value > 0) ? value : fallback;
    }

    // scenario sizes
    constexpr int ThroughputEvents = 1'000'000;
    constexpr int FanOutObservers = 64;
    constexpr int FanOutEvents = 10'000;
    constexpr int HeavyStations = 64;
    constexpr int HeavyRounds = 250; // about 20 us per station
    constexpr int IdleStations = 256;
    constexpr int Pipelines = 16;
    constexpr int PipelineDepth = 4; // source, 2 relays, sink
    constexpr int PipelineEvents = 10'000;
    constexpr int LightElements = 4'000'000;
    constexpr int HeavyElements = 1'000'000;
    constexpr int LoopEvents = 200'000;
    constexpr int GameBodies = 500'000;
    constexpr int GameParticleCount = 2'000'000;
    constexpr int GameAgents = 25'000;
    constexpr int GameAISystems = 8;

    void AddGameFrame(Rail::Network& network)
    {
        network.AddStation<GameInput>();
        network.AddStation<GamePhysics>(GameBodies);
        network.AddStation<GameParticles>(GameParticleCount);
        AddEach<GameAI, 0>(network, std::make_integer_sequence<int, GameAISystems>{}, GameAgents);
        network.AddStation<GameAudio>();
        network.AddStation<GameRenderer>();
    }

    void AddHeavyStations(Rail::Network& network)
    {
        AddEach<HeavyStation, 0>(network, std::make_integer_sequence<int, HeavyStations>{}, HeavyRounds);
    }

    void AddPipelineGrid(Rail::Network& network)
    {
        AddPipelines<PipelineDepth>(network, PipelineEvents, std::make_integer_sequence<int, Pipelines>{});
    }
}

int main(int argc, char** argv)
{
    int hardwareThreads = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));

    Config config;
    config.Threads = std::max(1, hardwareThreads / 2);
    if (argc > 1)
    {
        config.Ticks = ParseOr(argv[1], config.Ticks);
    }
    if (argc > 2)
    {
        config.Runs = ParseOr(argv[2], config.Runs);
    }
    if (argc > 3)
    {
        config.Threads = std::min(ParseOr(argv[3], config.Threads), hardwareThreads);
    }

#ifndef NDEBUG
    std::println("warning: this is a Debug build; numbers include every RAIL_ASSERT and no optimisation\n");
#endif
    std::println("Rail stress test");
    std::println("================");
    std::println("{} ticks per run after {} warm-up ticks, median of {} runs", config.Ticks, config.WarmupTicks,
                 config.Runs);
    std::println("Each scenario runs on 1 thread, then on {} threads (the thread calling Tick + {} workers), out of {}",
                 config.Threads, config.Threads - 1, hardwareThreads);
    std::println("hardware threads. Times are per tick.");
    std::println("  items      events or elements handled per tick");
    std::println("  speedup    1 thread time / {} thread time", config.Threads);
    std::println("  per item   {} thread time / items per tick", config.Threads);
    std::println("  spread     (slowest - fastest) / median across runs; above ~10% the numbers are noisy");
    std::println("  check      every run consumed exactly the same values, on any number of threads\n");

    PrintHeader(config);
    std::vector<Result> results;
    auto report = [&results](Result result)
    {
        PrintResult(result);
        results.push_back(std::move(result));
    };

    report(Measure(
        "throughput: 1,000,000 events",
        "1 producer -> 1 consumer; one after the other, so this is the raw cost of moving events",
        ThroughputEvents,
        config,
        [](Rail::Network& network)
        {
            network.AddStation<ValueProducer>(ThroughputEvents);
            network.AddStation<ValueConsumer>();
        }
    ));

    report(Measure(
        "fan-out: 64 observers x 10,000 events",
        "1 producer -> 64 observers that only read, so all 64 run side by side",
        static_cast<std::uint64_t>(FanOutObservers) * FanOutEvents,
        config,
        [](Rail::Network& network)
        {
            network.AddStation<ValueProducer>(FanOutEvents);
            AddEach<ValueObserver, 0>(network, std::make_integer_sequence<int, FanOutObservers>{});
        }
    ));

    report(Measure(
        "pipelines: 16 x 4 stations, 10,000 events",
        "16 independent source -> relay -> relay -> sink pipelines, heavy work per event in the relays",
        static_cast<std::uint64_t>(Pipelines) * PipelineEvents * (PipelineDepth - 2),
        config,
        [](Rail::Network& network) { AddPipelineGrid(network); }
    ));

    report(Measure(
        "heavy: 64 independent stations",
        "64 stations of about 20 us of CPU work each, sharing nothing",
        0,
        config,
        [](Rail::Network& network) { AddHeavyStations(network); }
    ));

    Config idle = config;
    idle.Ticks = config.Ticks * 40;
    idle.WarmupTicks = config.WarmupTicks * 20;
    report(Measure(
        "idle: 256 stations",
        "empty stations sharing nothing; the cost of scheduling a wide network",
        0,
        idle,
        [](Rail::Network& network)
        {
            AddEach<IdleStation, 0>(network, std::make_integer_sequence<int, IdleStations>{});
        }
    ));

    report(Measure(
        "game frame: 13 systems",
        "input -> physics (500k bodies), particles (2M), 8 AI (25k heavy agents each), audio -> renderer",
        static_cast<std::uint64_t>(GameBodies) + GameParticleCount + GameAgents * GameAISystems,
        config,
        [](Rail::Network& network) { AddGameFrame(network); }
    ));

    report(Measure(
        "plain loop: 4,000,000 light",
        "a std::vector updated in a for loop, no parallel loop; the baseline",
        LightElements,
        config,
        [](Rail::Network& network) { network.AddStation<SerialLoop>(LightElements, false); }
    ));
    report(Measure(
        "ParallelForEach, data: 4,000,000 light",
        "the same work with ParallelForEach; bound by memory bandwidth more than by the CPU",
        LightElements,
        config,
        [](Rail::Network& network) { network.AddStation<DataLoop>(LightElements, false); }
    ));
    report(Measure(
        "plain loop: 1,000,000 heavy",
        "a std::vector updated in a for loop; the baseline",
        HeavyElements,
        config,
        [](Rail::Network& network) { network.AddStation<SerialLoop>(HeavyElements, true); }
    ));
    report(Measure(
        "ParallelForEach, data: 1,000,000 heavy",
        "the same work with ParallelForEach",
        HeavyElements,
        config,
        [](Rail::Network& network) { network.AddStation<DataLoop>(HeavyElements, true); }
    ));
    report(Measure(
        "ParallelForEach, read: 200,000 heavy events",
        "a producer, then a reader doing heavy work per event with ParallelForEach",
        LoopEvents,
        config,
        [](Rail::Network& network)
        {
            network.AddStation<ItemProducer>(LoopEvents);
            network.AddStation<ObserveLoop>(LoopEvents);
        }
    ));
    report(Measure(
        "ParallelForEach, modify: 200,000 heavy events",
        "a producer, a modifier changing every event with ParallelForEach, then a consumer",
        LoopEvents,
        config,
        [](Rail::Network& network)
        {
            network.AddStation<ItemProducer>(LoopEvents);
            network.AddStation<DispatchLoop>();
            network.AddStation<ItemConsumer>();
        }
    ));

    // ---- scaling ----

    std::println("");
    std::println("Scaling: time per tick at every thread count, and the speedup over 1 thread");
    std::println("");

    struct Scaled
    {
        const char* Name;
        void (*Setup)(Rail::Network&);
    };
    const Scaled scaled[] = {
        {"game frame: 13 systems", AddGameFrame},
        {"pipelines: 16 x 4 stations", AddPipelineGrid},
        {"heavy: 64 independent stations", AddHeavyStations},
    };

    std::string header = std::format("{:<32}", "threads");
    for (int threads = 1; threads <= hardwareThreads; ++threads)
    {
        header += std::format(" {:>9}", threads);
    }
    std::println("{}", header);
    std::println("{}", std::string(header.size(), '-'));

    bool consistent = std::ranges::all_of(results, [](const Result& result) { return result.Consistent(); });
    for (const Scaled& scenario : scaled)
    {
        std::string times = std::format("{:<32}", scenario.Name);
        std::string speedups = std::format("{:<32}", "");
        double single = 0.0;
        std::uint64_t expected = 0;
        for (int threads = 1; threads <= hardwareThreads; ++threads)
        {
            Timing timing = Time(config, threads, scenario.Setup);
            if (threads == 1)
            {
                single = timing.MedianNs;
                expected = timing.Sums.front();
            }
            consistent = consistent && std::ranges::all_of(timing.Sums, [expected](std::uint64_t sum) { return sum == expected; });
            times += std::format(" {:>9}", FormatTime(timing.MedianNs));
            speedups += std::format(" {:>8.2f}x", single / timing.MedianNs);
        }
        std::println("{}", times);
        std::println("{}", speedups);
    }

    std::println("");
    std::println("{}", consistent ? "All scenarios consumed the same values on every run and thread count."
                                  : "Some scenarios consumed DIFFERENT values between runs; see FAIL above.");

    return consistent ? 0 : 1;
}
