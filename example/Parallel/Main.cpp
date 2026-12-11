// Rail parallel example
//
// Runs station layouts with real CPU work in each station, and reports how much of that work overlapped.
// Each station times its own OnTick; the sum of those times divided by the wall time of the tick gives
// the achieved parallelism. 1.0x means stations ran one after another, Nx means N ran at once on average.
//
// - independent: W pipelines (source -> worker -> sink) that share no event types. Ideal: Wx
// - fan-out:     one source read by W observers, which only read. Ideal: Wx
// - chain:       W workers, each reading the previous one. Must stay sequential. Ideal: 1.0x
//
// Every layout also checks its results against a plain loop, so a scheduling bug that drops, duplicates
// or reorders work shows up as a FAILED check rather than just a different number.
//
// Usage: Parallel [ticks] [iterations]
// Build in Release for meaningful numbers.

#include <Rail.h>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// number of pipelines / observers / chain stages
constexpr int Width = 8;

// ---- work ----

namespace
{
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

    std::uint64_t Seed(int lane, std::uint64_t tick, int index)
    {
        return (static_cast<std::uint64_t>(lane) + 1) * 0x9E3779B97F4A7C15ULL ^ tick * 1'000'003ULL ^
               static_cast<std::uint64_t>(index);
    }

    // per-station measurements; each station owns one, so no synchronisation is needed
    struct StationStats
    {
        double BusyNs = 0.0;
        std::uint64_t Checksum = 0;
    };

    using Clock = std::chrono::steady_clock;

    // adds the time from construction to destruction to a station's stats
    class BusyTimer
    {
    public:
        explicit BusyTimer(StationStats* stats) : m_Stats(stats), m_Start(Clock::now())
        {
        }

        ~BusyTimer()
        {
            m_Stats->BusyNs += std::chrono::duration<double, std::nano>(Clock::now() - m_Start).count();
        }

    private:
        StationStats* m_Stats;
        Clock::time_point m_Start;
    };

    struct Params
    {
        int EventsPerTick = 16;
        int Iterations = 10'000;
    };
}

// ---- events ----

template <int N>
struct Job : public Rail::Event
{
    std::uint64_t X = 0;
};

// ---- stations ----

// produces EventsPerTick Job<N> every tick
template <int N>
class JobSource : public Rail::Station
{
public:
    JobSource(Params params, StationStats* stats) : m_Params(params), m_Stats(stats)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        BusyTimer timer(m_Stats);
        for (int i = 0; i < m_Params.EventsPerTick; ++i)
        {
            m_Out.Produce(Rail::CreateTicket(Job<N>{.X = Seed(N, tick.Tick, i)}));
        }
    }

private:
    RAIL_OUTPUT(m_Out, Job<N>);
    Params m_Params;
    StationStats* m_Stats;
};

// does the heavy work: turns every Job<In> into a Job<Out>
template <int In, int Out>
class JobWorker : public Rail::Station
{
public:
    JobWorker(Params params, StationStats* stats) : m_Params(params), m_Stats(stats)
    {
    }

    void OnTick(Rail::TickContext) override
    {
        BusyTimer timer(m_Stats);
        for (auto job : m_In.Dispatch())
        {
            m_Out.Produce(Rail::CreateTicket(Job<Out>{.X = Work(job->X, m_Params.Iterations)}));
            job.Handle();
        }
    }

private:
    RAIL_INOUT(m_In, Job<In>);
    RAIL_OUTPUT(m_Out, Job<Out>);
    Params m_Params;
    StationStats* m_Stats;
};

// sums every Job<N> into its checksum
template <int N>
class JobSink : public Rail::Station
{
public:
    explicit JobSink(StationStats* stats) : m_Stats(stats)
    {
    }

    void OnTick(Rail::TickContext) override
    {
        BusyTimer timer(m_Stats);
        for (const Job<N>& job : m_In.Observe())
        {
            m_Stats->Checksum += job.X;
        }
    }

private:
    RAIL_INPUT(m_In, Job<N>);
    StationStats* m_Stats;
};

// does heavy work on every Job<N> without changing it, so observers never depend on each other
template <int N, int Id>
class JobObserver : public Rail::Station
{
public:
    JobObserver(Params params, StationStats* stats) : m_Params(params), m_Stats(stats)
    {
    }

    void OnTick(Rail::TickContext) override
    {
        BusyTimer timer(m_Stats);
        for (const Job<N>& job : m_In.Observe())
        {
            m_Stats->Checksum += Work(job.X ^ Id, m_Params.Iterations);
        }
    }

private:
    RAIL_INPUT(m_In, Job<N>);
    Params m_Params;
    StationStats* m_Stats;
};

// ---- layouts ----

namespace
{
    // each layout adds its stations, giving each one its own StationStats
    struct Layout
    {
        std::string Name;
        double IdealParallelism;
        int Stations;
        void (*Build)(Rail::Network&, Params, StationStats*);
        std::uint64_t (*Expected)(Params, std::uint64_t ticks);
    };

    // independent: pipeline p uses Job<p * 2> -> Job<p * 2 + 1>
    template <int... Ps>
    void BuildIndependent(Rail::Network& network, Params params, StationStats* stats,
                          std::integer_sequence<int, Ps...>)
    {
        (network.AddStation<JobSource<Ps * 2>>(params, &stats[Ps * 3 + 0]), ...);
        (network.AddStation<JobWorker<Ps * 2, Ps * 2 + 1>>(params, &stats[Ps * 3 + 1]), ...);
        (network.AddStation<JobSink<Ps * 2 + 1>>(&stats[Ps * 3 + 2]), ...);
    }

    std::uint64_t ExpectedIndependent(Params params, std::uint64_t ticks)
    {
        std::uint64_t sum = 0;
        for (int p = 0; p < Width; ++p)
            for (std::uint64_t t = 0; t < ticks; ++t)
                for (int i = 0; i < params.EventsPerTick; ++i)
                    sum += Work(Seed(p * 2, t, i), params.Iterations);
        return sum;
    }

    template <int... Ids>
    void BuildFanOut(Rail::Network& network, Params params, StationStats* stats,
                     std::integer_sequence<int, Ids...>)
    {
        network.AddStation<JobSource<0>>(params, &stats[0]);
        (network.AddStation<JobObserver<0, Ids>>(params, &stats[Ids + 1]), ...);
    }

    std::uint64_t ExpectedFanOut(Params params, std::uint64_t ticks)
    {
        std::uint64_t sum = 0;
        for (int id = 0; id < Width; ++id)
            for (std::uint64_t t = 0; t < ticks; ++t)
                for (int i = 0; i < params.EventsPerTick; ++i)
                    sum += Work(Seed(0, t, i) ^ static_cast<std::uint64_t>(id), params.Iterations);
        return sum;
    }

    // chain: Job<0> -> Job<1> -> ... -> Job<Width>
    template <int... Ns>
    void BuildChain(Rail::Network& network, Params params, StationStats* stats,
                    std::integer_sequence<int, Ns...>)
    {
        network.AddStation<JobSource<0>>(params, &stats[0]);
        (network.AddStation<JobWorker<Ns, Ns + 1>>(params, &stats[Ns + 1]), ...);
        network.AddStation<JobSink<Width>>(&stats[Width + 1]);
    }

    std::uint64_t ExpectedChain(Params params, std::uint64_t ticks)
    {
        std::uint64_t sum = 0;
        for (std::uint64_t t = 0; t < ticks; ++t)
        {
            for (int i = 0; i < params.EventsPerTick; ++i)
            {
                std::uint64_t x = Seed(0, t, i);
                for (int n = 0; n < Width; ++n)
                {
                    x = Work(x, params.Iterations);
                }
                sum += x;
            }
        }
        return sum;
    }

    const Layout Layouts[] = {
        {
            .Name = std::format("independent: {} pipelines", Width),
            .IdealParallelism = Width,
            .Stations = Width * 3,
            .Build = [](Rail::Network& r, Params p, StationStats* s)
            { BuildIndependent(r, p, s, std::make_integer_sequence<int, Width>{}); },
            .Expected = ExpectedIndependent,
        },
        {
            .Name = std::format("fan-out: 1 source -> {} observers", Width),
            .IdealParallelism = Width,
            .Stations = Width + 1,
            .Build = [](Rail::Network& r, Params p, StationStats* s)
            { BuildFanOut(r, p, s, std::make_integer_sequence<int, Width>{}); },
            .Expected = ExpectedFanOut,
        },
        {
            .Name = std::format("chain: {} dependent workers", Width),
            .IdealParallelism = 1.0,
            .Stations = Width + 2,
            .Build = [](Rail::Network& r, Params p, StationStats* s)
            { BuildChain(r, p, s, std::make_integer_sequence<int, Width>{}); },
            .Expected = ExpectedChain,
        },
    };

    struct Result
    {
        double WallNs = 0.0; // wall time per tick
        double BusyNs = 0.0; // summed station time per tick
        bool Correct = false;
    };

    Result Run(const Layout& layout, Params params, int ticks)
    {
        std::vector<StationStats> stats(layout.Stations);

        Rail::Network network;
        layout.Build(network, params, stats.data());

        auto start = Clock::now();
        for (int i = 0; i < ticks; ++i)
        {
            network.Tick(0.0);
        }
        double wallNs = std::chrono::duration<double, std::nano>(Clock::now() - start).count();

        double busyNs = 0.0;
        std::uint64_t checksum = 0;
        for (const StationStats& s : stats)
        {
            busyNs += s.BusyNs;
            checksum += s.Checksum;
        }

        return Result{
            .WallNs = wallNs / ticks,
            .BusyNs = busyNs / ticks,
            .Correct = checksum == layout.Expected(params, static_cast<std::uint64_t>(ticks)),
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

    int ParseOr(std::string_view text, int fallback)
    {
        int value = 0;
        auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        return (ec == std::errc{} && ptr == text.data() + text.size() && value > 0) ? value : fallback;
    }
}

int main(int argc, char** argv)
{
    int ticks = argc > 1 ? ParseOr(argv[1], 100) : 100;
    Params params;
    if (argc > 2)
    {
        params.Iterations = ParseOr(argv[2], params.Iterations);
    }

#ifndef NDEBUG
    std::println("warning: this is a Debug build; times include every RAIL_ASSERT and no optimisation\n");
#endif
    std::println("Rail parallel example: {} ticks, {} events per tick, {} iterations per event, {} hardware threads\n",
                 ticks, params.EventsPerTick, params.Iterations, std::thread::hardware_concurrency());

    std::println("{:<36} {:>12} {:>12} {:>12} {:>8} {:>8}",
                 "layout", "wall/tick", "work/tick", "parallelism", "ideal", "check");
    std::println("{}", std::string(93, '-'));

    bool allCorrect = true;
    for (const Layout& layout : Layouts)
    {
        Result result = Run(layout, params, ticks);
        allCorrect &= result.Correct;

        std::println("{:<36} {:>12} {:>12} {:>11.2f}x {:>7.1f}x {:>8}",
                     layout.Name, FormatTime(result.WallNs), FormatTime(result.BusyNs),
                     result.BusyNs / result.WallNs, layout.IdealParallelism, result.Correct ? "ok" : "FAILED");
    }

    std::println("\nparallelism = total station time / wall time. 1.0x means the stations ran one after another.");
    return allCorrect ? 0 : 1;
}
