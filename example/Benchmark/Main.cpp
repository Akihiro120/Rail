// Rail benchmark
//
// Measures how long Network::Tick takes for common station layouts, once on a single thread and once with
// several threads, so it shows both the raw cost of Rail and whether threading helps or hurts each layout.
//
// Each scenario builds a fresh network, ticks it a few times to warm up, then times a fixed number of ticks.
// This is repeated several times; the median time per tick is reported, with the spread between runs.
// Every run also sums what its stations consumed. All runs of a scenario must give the same sum, whatever the
// thread count, so the benchmark doubles as a check that threading didn't drop or duplicate events.
//
// The last section times the parallel loops (ParallelForEach over a RAIL_DATA, a read port and a modify port) over
// cheap and expensive elements, and over several chunk sizes. It runs a quarter of the ticks, since its scenarios
// are heavier.
//
// Usage: Benchmark [ticks] [runs] [threads]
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

struct Payload : public Rail::Event
{
    std::vector<std::uint64_t> Data;
};

template <int N> struct Stage : public Rail::Event
{
    std::uint64_t X = 0;
};

// carries its index, so a parallel observer can write its result into its own slot
struct Item : public Rail::Event
{
    std::uint64_t X = 0;
    std::size_t Index = 0;
};

namespace
{
    // what the stations of the current run consumed, so the compiler can't remove the work
    std::uint64_t g_Sink = 0;

    // stations in the same stage run at the same time, so they must never write to g_Sink directly. each one sums
    // into its own LocalSink, which adds to g_Sink when the station is destroyed, on the thread that owns the network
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

    // a deterministic, CPU-bound mix the compiler can't skip
    std::uint64_t Work(std::uint64_t x, int iterations)
    {
        for (int i = 0; i < iterations; ++i)
        {
            x ^= x >> 33;
            x *= 0xff51afd7ed558ccdULL;
            x ^= x >> 33;
        }
        return x;
    }
}

// ---- stations ----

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

// produces `count` Value events every tick for the next tick
class DeferredValueProducer : public Rail::Station
{
public:
    explicit DeferredValueProducer(int count) : m_Count(count)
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
    RAIL_WRITE_DEFER(m_ValueOut, Value);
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

// reads every Value through Observe, without handling it
template <int N> class ValueObserver : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (const Value& value : m_ValueIn.Observe())
        {
            m_Sink.Add(value.X);
        }
    }

private:
    RAIL_READ(m_ValueIn, Value);
    LocalSink m_Sink;
};

// produces `count` events every tick, each owning a heap buffer of `size` elements
class PayloadProducer : public Rail::Station
{
public:
    PayloadProducer(int count, std::size_t size) : m_Count(count), m_Size(size)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        for (int i = 0; i < m_Count; ++i)
        {
            Payload payload;
            payload.Data.assign(m_Size, tick.Number);
            m_PayloadOut.Emit(std::move(payload));
        }
    }

private:
    RAIL_WRITE(m_PayloadOut, Payload);
    int m_Count;
    std::size_t m_Size;
};

class PayloadConsumer : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto payload : m_PayloadIn.Dispatch())
        {
            m_Sink.Add(payload->Data.front());
            payload.Handle();
        }
    }

private:
    RAIL_MODIFY(m_PayloadIn, Payload);
    LocalSink m_Sink;
};

// first stage of a pipeline: produces `count` Stage<0> events every tick
class StageSource : public Rail::Station
{
public:
    explicit StageSource(int count) : m_Count(count)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        for (int i = 0; i < m_Count; ++i)
        {
            m_StageOut.Emit(Stage<0>{.X = tick.Number + i});
        }
    }

private:
    RAIL_WRITE(m_StageOut, Stage<0>);
    int m_Count;
};

// middle stage: turns every Stage<N - 1> into a Stage<N>
template <int N> class StageRelay : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto event : m_StageIn.Dispatch())
        {
            m_StageOut.Emit(Stage<N>{.X = event->X + 1});
            event.Handle();
        }
    }

private:
    RAIL_MODIFY(m_StageIn, Stage<N - 1>);
    RAIL_WRITE(m_StageOut, Stage<N>);
};

// last stage: consumes Stage<N>
template <int N> class StageSink : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto event : m_StageIn.Dispatch())
        {
            m_Sink.Add(event->X);
            event.Handle();
        }
    }

private:
    RAIL_MODIFY(m_StageIn, Stage<N>);
    LocalSink m_Sink;
};

// does CPU work on its own data and shares nothing, so every HeavyStation can run at the same time
template <int N> class HeavyStation : public Rail::Station
{
public:
    void OnTick(Rail::TickContext tick) override
    {
        for (int i = 0; i < 8; ++i)
        {
            m_Sink.Add(Work(tick.Number * 8 + i + N * 0x9E3779B97F4A7C15ULL, 1'000));
        }
    }

private:
    LocalSink m_Sink;
};

// does nothing; measures the cost of a station on its own. idle stations share nothing, so they share a stage
template <int N> class IdleStation : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
    }
};

// does nothing, but modifies Value, so every ChainedIdleStation conflicts and gets a stage of its own
template <int N> class ChainedIdleStation : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
    }

private:
    RAIL_MODIFY(m_ValueIn, Value);
};

// ---- parallel loops ----

namespace
{
    // how much work each element costs
    enum class Cost
    {
        Light, // a single multiply and add, a few nanoseconds
        Heavy, // 40 rounds of a multiply-xorshift mix, tens of nanoseconds
    };

    // a chain of 40 dependent multiplies. Adding the round number stops neighbouring xorshifts from cancelling, which
    // would let the optimiser fold the whole loop into a couple of instructions (Work has that problem at -O3)
    std::uint64_t HeavyMix(std::uint64_t x)
    {
        for (std::uint64_t round = 0; round < 40; ++round)
        {
            x = (x ^ (x >> 31)) * 0xbf58476d1ce4e5b9ULL + round;
        }
        return x;
    }

    std::uint64_t Apply(Cost cost, std::uint64_t x)
    {
        return cost == Cost::Light ? x * 6364136223846793005ULL + 1442695040888963407ULL : HeavyMix(x);
    }
}

// owns `count` numbers and updates every one of them each tick with ParallelForEach
class DataLoop : public Rail::Station
{
public:
    DataLoop(int count, Cost cost, std::size_t chunkSize) : m_Cost(cost), m_ChunkSize(chunkSize)
    {
        m_Values.Reserve(count);
        for (int i = 0; i < count; ++i)
        {
            m_Values.Add(static_cast<std::uint64_t>(i) * 0x9E3779B97F4A7C15ULL);
        }
    }

    ~DataLoop() override
    {
        // the data is kept between ticks, so the final values depend on every tick that ran
        for (std::uint64_t value : m_Values)
        {
            m_Sink.Add(value);
        }
    }

    void OnTick(Rail::TickContext tick) override
    {
        Cost cost = m_Cost;
        m_Values.ParallelForEach(tick, m_ChunkSize, [cost](std::uint64_t& value) { value = Apply(cost, value); });
    }

private:
    RAIL_DATA(m_Values, std::uint64_t);
    Cost m_Cost;
    std::size_t m_ChunkSize;
    LocalSink m_Sink;
};

// the same work as DataLoop, in a plain for loop, as the baseline
class SerialLoop : public Rail::Station
{
public:
    SerialLoop(int count, Cost cost) : m_Cost(cost)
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
            value = Apply(m_Cost, value);
        }
    }

private:
    std::vector<std::uint64_t> m_Values;
    Cost m_Cost;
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
    ObserveLoop(int count, Cost cost) : m_Results(count), m_Cost(cost)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        m_In.ParallelForEach(
            tick, 0, [this](const Item& item) { m_Results[item.Index] = Apply(m_Cost, item.X); }
        );

        // summed on the station's own thread, after the loop
        for (std::uint64_t result : m_Results)
        {
            m_Sink.Add(result);
        }
    }

private:
    RAIL_READ(m_In, Item);
    std::vector<std::uint64_t> m_Results;
    Cost m_Cost;
    LocalSink m_Sink;
};

// changes every Item in place with ParallelForEach
class DispatchLoop : public Rail::Station
{
public:
    explicit DispatchLoop(Cost cost) : m_Cost(cost)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        m_In.ParallelForEach(
            tick, 0, [this](Rail::EventRef<Item> item) { item.Mutable().X = Apply(m_Cost, item->X); }
        );
    }

private:
    RAIL_MODIFY(m_In, Item);
    Cost m_Cost;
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

// ---- harness ----

namespace
{
    using Clock = std::chrono::steady_clock;

    struct Config
    {
        int Ticks = 2000;
        int WarmupTicks = 100;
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
        std::uint64_t EventsPerTick = 0; // events produced per tick, across all stations
        Timing Single;
        Timing Threaded;

        // every run, at every thread count, must have consumed exactly the same values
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
    template <template <int> class S, int Offset, int... Ns>
    void AddEach(Rail::Network& network, std::integer_sequence<int, Ns...>)
    {
        (network.AddStation<S<Offset + Ns>>(), ...);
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
    Result Measure(std::string name, std::string note, std::uint64_t eventsPerTick, const Config& config, Setup setup)
    {
        return Result{
            .Name = std::move(name),
            .Note = std::move(note),
            .EventsPerTick = eventsPerTick,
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
            "{:<40} {:>7} {:>11} {:>11} {:>8} {:>11} {:>7} {:>6}",
            "scenario",
            "events",
            "1 thread",
            threaded,
            "speedup",
            "per event",
            "spread",
            "check"
        );
        std::println("{}", std::string(108, '-'));
    }

    void PrintResult(const Result& result)
    {
        // per event cost at the threaded setting, which is what a user gets by default
        std::string perEvent = "-";
        if (result.EventsPerTick > 0)
        {
            perEvent = FormatTime(result.Threaded.MedianNs / static_cast<double>(result.EventsPerTick));
        }

        std::println(
            "{:<40} {:>7} {:>11} {:>11} {:>7.2f}x {:>11} {:>6.0f}% {:>6}",
            result.Name,
            result.EventsPerTick,
            FormatTime(result.Single.MedianNs),
            FormatTime(result.Threaded.MedianNs),
            result.Speedup(),
            perEvent,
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
    std::println("Rail benchmark");
    std::println("==============");
    std::println("{} ticks per run after {} warm-up ticks, median of {} runs", config.Ticks, config.WarmupTicks,
                 config.Runs);
    std::println("Each scenario runs on 1 thread, then on {} threads (the thread calling Tick + {} workers), out of {}",
                 config.Threads, config.Threads - 1, hardwareThreads);
    std::println("hardware threads. Times are per tick.");
    std::println("  speedup    1 thread time / {} thread time; below 1.0x, threading costs more than it saves",
                 config.Threads);
    std::println("  per event  {} thread time / events per tick", config.Threads);
    std::println("  spread     (slowest - fastest) / median across runs; above ~10% the numbers are noisy");
    std::println("  check      every run consumed exactly the same values, on any number of threads\n");

    PrintHeader(config);
    std::vector<Result> results;
    auto report = [&results](Result result)
    {
        PrintResult(result);
        results.push_back(std::move(result));
    };

    // throughput: one producer, one consumer that handles everything
    for (int count : {1, 100, 10'000})
    {
        report(Measure(
            std::format("throughput: {} event{}", count, count == 1 ? "" : "s"),
            "1 producer -> 1 consumer; one station per stage, so both run on the ticking thread",
            count,
            config,
            [count](Rail::Network& network)
            {
                network.AddStation<ValueProducer>(count);
                network.AddStation<ValueConsumer>();
            }
        ));
    }

    // fan-out: every observer reads every event
    constexpr int Observers = 16;
    report(Measure(
        std::format("fan-out: {} observers", Observers),
        std::format("1 producer -> {} observers that only read, so the observers share one stage", Observers),
        1'000,
        config,
        [](Rail::Network& network)
        {
            network.AddStation<ValueProducer>(1'000);
            AddEach<ValueObserver, 0>(network, std::make_integer_sequence<int, Observers>{});
        }
    ));

    // pipeline: each relay reads the previous stage and produces the next one
    constexpr int Relays = 8;
    report(Measure(
        std::format("pipeline: {} relays", Relays),
        std::format("source -> {} relays -> sink, each depending on the one before; no parallelism possible", Relays),
        1'000 * (Relays + 1),
        config,
        [](Rail::Network& network)
        {
            network.AddStation<StageSource>(1'000);
            AddEach<StageRelay, 1>(network, std::make_integer_sequence<int, Relays>{});
            network.AddStation<StageSink<Relays>>();
        }
    ));

    // deferred: events are produced for the next tick
    report(Measure(
        "deferred: 1,000 events",
        "RAIL_WRITE_DEFER producer -> consumer; the consumer sees each tick's events on the next tick",
        1'000,
        config,
        [](Rail::Network& network)
        {
            network.AddStation<DeferredValueProducer>(1'000);
            network.AddStation<ValueConsumer>();
        }
    ));

    // payload: move-only events owning a 1 KiB heap buffer each
    report(Measure(
        "payload: 1 KiB events",
        "1,000 events each owning a heap buffer, moved through the network",
        1'000,
        config,
        [](Rail::Network& network)
        {
            network.AddStation<PayloadProducer>(1'000, 128);
            network.AddStation<PayloadConsumer>();
        }
    ));

    // heavy: real work in stations that share nothing, the case threading is for
    constexpr int HeavyStations = 8;
    report(Measure(
        std::format("heavy: {} independent stations", HeavyStations),
        std::format("{} stations doing CPU work and sharing nothing; should speed up with more threads",
                    HeavyStations),
        0,
        config,
        [](Rail::Network& network)
        {
            AddEach<HeavyStation, 0>(network, std::make_integer_sequence<int, HeavyStations>{});
        }
    ));

    // idle: cost of ticking stations that do nothing
    constexpr int IdleStations = 64;
    report(Measure(
        std::format("idle: {} stations, 1 stage", IdleStations),
        "empty stations sharing nothing: one stage, handed to the thread pool",
        0,
        config,
        [](Rail::Network& network)
        {
            AddEach<IdleStation, 0>(network, std::make_integer_sequence<int, IdleStations>{});
        }
    ));
    report(Measure(
        std::format("idle: {} stations, {} stages", IdleStations, IdleStations),
        "empty stations that all modify the same event: one stage each, run on the ticking thread",
        0,
        config,
        [](Rail::Network& network)
        {
            AddEach<ChainedIdleStation, 0>(network, std::make_integer_sequence<int, IdleStations>{});
        }
    ));

    const Result& oneStage = results[results.size() - 2];
    const Result& manyStages = results.back();
    std::println("");
    std::println("Overhead per idle station per tick:");
    std::println("  sharing one stage   {} on 1 thread, {} on {} threads", FormatTime(oneStage.Single.MedianNs / IdleStations),
                 FormatTime(oneStage.Threaded.MedianNs / IdleStations), config.Threads);
    std::println("  one stage each      {} on 1 thread, {} on {} threads",
                 FormatTime(manyStages.Single.MedianNs / IdleStations),
                 FormatTime(manyStages.Threaded.MedianNs / IdleStations), config.Threads);

    // ---- parallel loops ----

    Config loops = config;
    loops.Ticks = std::max(1, config.Ticks / 4);
    loops.WarmupTicks = std::max(1, config.WarmupTicks / 4);

    std::println("");
    std::println("Parallel loops ({} ticks per run). One station loops over its elements; compare the 1 thread column", loops.Ticks);
    std::println("with the plain loop to see the cost of the loop itself, and the speedup to see what the workers add.");
    std::println("Light elements cost a few ns, heavy ones tens of ns.\n");
    PrintHeader(config);

    static constexpr int Elements = 100'000;
    static constexpr int HeavyElements = 20'000;
    static constexpr int Events = 20'000;

    report(Measure(
        std::format("plain loop: {} light", Elements),
        "a std::vector updated in a for loop, no parallel loop; the baseline",
        Elements,
        loops,
        [](Rail::Network& network) { network.AddStation<SerialLoop>(Elements, Cost::Light); }
    ));
    report(Measure(
        std::format("ParallelForEach, data: {} light", Elements),
        "the same work with ParallelForEach and the default chunk size",
        Elements,
        loops,
        [](Rail::Network& network) { network.AddStation<DataLoop>(Elements, Cost::Light, 0); }
    ));
    report(Measure(
        std::format("plain loop: {} heavy", HeavyElements),
        "a std::vector updated in a for loop; the baseline",
        HeavyElements,
        loops,
        [](Rail::Network& network) { network.AddStation<SerialLoop>(HeavyElements, Cost::Heavy); }
    ));
    report(Measure(
        std::format("ParallelForEach, data: {} heavy", HeavyElements),
        "the same work with ParallelForEach; this is where the workers should pay off",
        HeavyElements,
        loops,
        [](Rail::Network& network) { network.AddStation<DataLoop>(HeavyElements, Cost::Heavy, 0); }
    ));
    report(Measure(
        "ParallelForEach, data: 64 light",
        "fits in one chunk, so it runs inline; shows the cost of a loop too small to split",
        64,
        loops,
        [](Rail::Network& network) { network.AddStation<DataLoop>(64, Cost::Light, 0); }
    ));

    for (std::size_t chunkSize : {std::size_t{16}, std::size_t{256}, std::size_t{4'096}})
    {
        report(Measure(
            std::format("ParallelForEach, data: {} light, chunk {}", Elements, chunkSize),
            "the light loop with a fixed chunk size; too small and handing out chunks dominates",
            Elements,
            loops,
            [chunkSize](Rail::Network& network) { network.AddStation<DataLoop>(Elements, Cost::Light, chunkSize); }
        ));
    }

    report(Measure(
        std::format("ParallelForEach, read: {} heavy events", Events),
        "a producer, then a reader that does heavy work per event with ParallelForEach",
        Events,
        loops,
        [](Rail::Network& network)
        {
            network.AddStation<ItemProducer>(Events);
            network.AddStation<ObserveLoop>(Events, Cost::Heavy);
        }
    ));
    report(Measure(
        std::format("ParallelForEach, modify: {} heavy events", Events),
        "a producer, a modifier changing every event with ParallelForEach, then a consumer",
        Events,
        loops,
        [](Rail::Network& network)
        {
            network.AddStation<ItemProducer>(Events);
            network.AddStation<DispatchLoop>(Cost::Heavy);
            network.AddStation<ItemConsumer>();
        }
    ));

    bool consistent = std::ranges::all_of(results, [](const Result& result) { return result.Consistent(); });
    std::println("");
    std::println("{}", consistent ? "All scenarios consumed the same values on every run and thread count."
                                  : "Some scenarios consumed DIFFERENT values between runs; see FAIL above.");

    return consistent ? 0 : 1;
}
