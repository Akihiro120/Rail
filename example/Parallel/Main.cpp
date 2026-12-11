// Rail parallel example
//
// Runs station layouts with real CPU work in each station, and reports how much of that work overlapped.
// Each station times its own OnTick; the sum of those times divided by the wall time of the tick gives
// the achieved parallelism. 1.0x means stations ran one after another, Nx means N ran at once on average.
//
// - independent: W pipelines (source -> worker -> sink) that share no event types. W heavy stations at once
// - fan-out:     one source read by W observers, which only read. W heavy stations at once
// - chain:       W workers, each reading the previous one. Must stay sequential
//
// The best possible parallelism depends on the thread count: W heavy stations on T threads take
// ceil(W / T) rounds, so at best W / ceil(W / T) run at once. Each station also records the threads it ran
// on, so the output shows how many threads were actually used.
//
// Every layout also checks its results against a plain loop, so a scheduling bug that drops, duplicates
// or reorders work shows up as a FAILED check rather than just a different number.
//
// Usage: Parallel [ticks] [iterations] [threads]
// threads is passed to SetNumberOfWorkers and counts the thread calling Tick. Default: Rail's default,
// half the hardware threads. Build in Release for meaningful numbers.

#include <Rail.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <print>
#include <set>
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

    // per-station measurements; each station owns one and never runs on two threads at once,
    // so no synchronisation is needed
    struct StationStats
    {
        double BusyNs = 0.0;
        std::uint64_t Checksum = 0;
        std::set<std::thread::id> Threads;
    };

    using Clock = std::chrono::steady_clock;

    // adds the time from construction to destruction to a station's stats
    class BusyTimer
    {
    public:
        explicit BusyTimer(StationStats* stats) : m_Stats(stats), m_Start(Clock::now())
        {
            m_Stats->Threads.insert(std::this_thread::get_id());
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
            m_Out.Emit(Job<N>{.X = Seed(N, tick.Tick, i)});
        }
    }

private:
    RAIL_WRITE(m_Out, Job<N>);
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
            m_Out.Emit(Job<Out>{.X = Work(job->X, m_Params.Iterations)});
            job.Handle();
        }
    }

private:
    RAIL_MODIFY(m_In, Job<In>);
    RAIL_WRITE(m_Out, Job<Out>);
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
    RAIL_READ(m_In, Job<N>);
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
    RAIL_READ(m_In, Job<N>);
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
        std::string Shape;       // what the stations look like
        std::string Expectation; // what should happen when it runs
        int HeavyAtOnce; // how many heavy stations may run at the same time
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
            .Shape = std::format("{} x (source -> worker -> sink), each pipeline with its own event types", Width),
            .Expectation = "nothing is shared, so the pipelines run side by side",
            .HeavyAtOnce = Width,
            .Stations = Width * 3,
            .Build = [](Rail::Network& r, Params p, StationStats* s)
            { BuildIndependent(r, p, s, std::make_integer_sequence<int, Width>{}); },
            .Expected = ExpectedIndependent,
        },
        {
            .Name = std::format("fan-out: 1 source -> {} observers", Width),
            .Shape = std::format("1 source writes, then {} observers only read the same events", Width),
            .Expectation = "readers never conflict, so the observers run side by side",
            .HeavyAtOnce = Width,
            .Stations = Width + 1,
            .Build = [](Rail::Network& r, Params p, StationStats* s)
            { BuildFanOut(r, p, s, std::make_integer_sequence<int, Width>{}); },
            .Expected = ExpectedFanOut,
        },
        {
            .Name = std::format("chain: {} dependent workers", Width),
            .Shape = std::format("source -> worker 1 -> ... -> worker {} -> sink, each reading the one before", Width),
            .Expectation = "every worker needs the previous one's output, so they must run one at a time",
            .HeavyAtOnce = 1,
            .Stations = Width + 2,
            .Build = [](Rail::Network& r, Params p, StationStats* s)
            { BuildChain(r, p, s, std::make_integer_sequence<int, Width>{}); },
            .Expected = ExpectedChain,
        },
    };

    // the stations run in ceil(HeavyAtOnce / threads) rounds, so at best this many run at once on average
    double BestParallelism(const Layout& layout, int threads)
    {
        int rounds = (layout.HeavyAtOnce + threads - 1) / threads;
        return static_cast<double>(layout.HeavyAtOnce) / rounds;
    }

    struct Result
    {
        double WallNs = 0.0; // wall time per tick
        double BusyNs = 0.0; // summed station time per tick
        std::uint64_t Checksum = 0;
        std::uint64_t ExpectedChecksum = 0;
        std::size_t ThreadsUsed = 0;
        bool UsedTickingThread = false;

        bool Correct() const
        {
            return Checksum == ExpectedChecksum;
        }

        double Parallelism() const
        {
            return BusyNs / WallNs;
        }
    };

    Result Run(const Layout& layout, Params params, int ticks, int threads)
    {
        std::vector<StationStats> stats(layout.Stations);

        Rail::Network network;
        network.SetNumberOfWorkers(threads);
        layout.Build(network, params, stats.data());

        auto start = Clock::now();
        for (int i = 0; i < ticks; ++i)
        {
            network.Tick(0.0);
        }
        double wallNs = std::chrono::duration<double, std::nano>(Clock::now() - start).count();

        double busyNs = 0.0;
        std::uint64_t checksum = 0;
        std::set<std::thread::id> used;
        for (const StationStats& s : stats)
        {
            busyNs += s.BusyNs;
            checksum += s.Checksum;
            used.insert(s.Threads.begin(), s.Threads.end());
        }

        return Result{
            .WallNs = wallNs / ticks,
            .BusyNs = busyNs / ticks,
            .Checksum = checksum,
            .ExpectedChecksum = layout.Expected(params, static_cast<std::uint64_t>(ticks)),
            .ThreadsUsed = used.size(),
            .UsedTickingThread = used.contains(std::this_thread::get_id()),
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

// one-line verdict comparing the parallelism achieved with the best this layout can get on these threads
std::string ParallelismVerdict(const Layout& layout, double parallelism, double best)
{
    if (layout.HeavyAtOnce <= 1)
    {
        if (parallelism <= 1.15)
            return "no, the workers stayed in order, as required";
        return "WARNING: dependent workers overlapped; they should never run at the same time";
    }

    if (best <= 1.0)
        return "no, there is only 1 thread, so stations can't overlap";

    // stations don't take exactly the same time, so a share slightly over 100% is measurement noise
    double share = parallelism / best;
    if (share >= 0.95)
        return "yes, as much as these threads allow";
    if (share >= 0.85)
        return std::format("yes, {:.0f}% of the best possible", share * 100.0);
    if (parallelism >= 1.5)
        return std::format("yes, but only {:.0f}% of the best possible; scheduling overhead or busy cores", share * 100.0);
    if (parallelism >= 1.1)
        return "only slightly; thread overhead dominates (try more iterations, or a Release build)";
    return "NO, stations ran one at a time";
}

int main(int argc, char** argv)
{
    int ticks = argc > 1 ? ParseOr(argv[1], 100) : 100;
    Params params;
    if (argc > 2)
    {
        params.Iterations = ParseOr(argv[2], params.Iterations);
    }

    // Rail's default is half the hardware threads; set it explicitly so the output knows the count
    int hardwareThreads = static_cast<int>(std::thread::hardware_concurrency());
    int threads = std::max(1, hardwareThreads / 2);
    if (argc > 3)
    {
        threads = std::min(ParseOr(argv[3], threads), std::max(1, hardwareThreads));
    }

    std::println("Rail parallel example");
    std::println("=====================");
    std::println("Settings: {} ticks per layout, {} events per tick, {} iterations of work per event",
                 ticks, params.EventsPerTick, params.Iterations);
    std::println("Threads:  {} (the thread calling Tick + {} worker{}), out of {} hardware threads",
                 threads, threads - 1, threads - 1 == 1 ? "" : "s", hardwareThreads);
#ifndef NDEBUG
    std::println("Note:     Debug build. Correctness checks are valid, but timings are slow and only rough;");
    std::println("          build in Release for meaningful parallelism numbers.");
#endif
    std::println("");
    std::println("Each layout runs for {} ticks. Every station does CPU work and times its own OnTick. Two checks:", ticks);
    std::println("  Correctness  every value the last stations received is added up and compared with the same");
    std::println("               computation done in a plain loop without Rail. A dropped, duplicated or");
    std::println("               corrupted event makes this FAIL.");
    std::println("  Parallelism  time spent inside stations / wall-clock time of the tick.");
    std::println("               1.0x = one station at a time, 4.0x = four stations at once on average.");
    std::println("               With {} threads, N heavy stations need ceil(N / {}) rounds, so the best", threads, threads);
    std::println("               possible is N / rounds.");

    struct Row
    {
        const Layout* Definition;
        Result Outcome;
    };
    std::vector<Row> rows;

    int index = 1;
    for (const Layout& layout : Layouts)
    {
        Result result = Run(layout, params, ticks, threads);
        rows.push_back({&layout, result});

        double best = BestParallelism(layout, threads);
        int rounds = (layout.HeavyAtOnce + threads - 1) / threads;

        std::println("");
        std::println("[{}/{}] {}", index++, std::size(Layouts), layout.Name);
        std::println("  Layout       {} ({} stations)", layout.Shape, layout.Stations);
        std::println("  Expected     {}", layout.Expectation);
        std::println("  Time         {} per tick, of which {} was spent inside stations",
                     FormatTime(result.WallNs), FormatTime(result.BusyNs));
        std::println("  Threads      {} of {} used{}", result.ThreadsUsed, threads,
                     result.UsedTickingThread ? ", including the thread calling Tick" : "");
        if (layout.HeavyAtOnce > 1)
        {
            std::println("  Parallelism  {:.2f}x, best possible {:.1f}x ({} heavy stations on {} thread{} take {} round{})",
                         result.Parallelism(), best, layout.HeavyAtOnce, threads, threads == 1 ? "" : "s", rounds,
                         rounds == 1 ? "" : "s");
        }
        else
        {
            std::println("  Parallelism  {:.2f}x, best possible 1.0x (the workers depend on each other)",
                         result.Parallelism());
        }
        std::println("  Overlapped?  {}", ParallelismVerdict(layout, result.Parallelism(), best));
        if (result.Correct())
        {
            std::println("  Correctness  PASS, checksum {:#018x} matches the plain loop", result.Checksum);
        }
        else
        {
            std::println("  Correctness  FAIL, got {:#018x} but the plain loop gives {:#018x}", result.Checksum,
                         result.ExpectedChecksum);
            std::println("               events were lost, duplicated or corrupted while the stations ran");
        }
    }

    bool allCorrect = std::ranges::all_of(rows, [](const Row& row) { return row.Outcome.Correct(); });

    std::println("");
    std::println("Summary");
    std::println("=======");
    std::println("  {} threads", threads);
    std::println("  {:<36} {:>12} {:>8} {:>8} {:>13}", "layout", "parallelism", "best", "threads", "correctness");
    for (const Row& row : rows)
    {
        std::println("  {:<36} {:>11.2f}x {:>7.1f}x {:>8} {:>13}", row.Definition->Name, row.Outcome.Parallelism(),
                     BestParallelism(*row.Definition, threads), std::format("{}/{}", row.Outcome.ThreadsUsed, threads),
                     row.Outcome.Correct() ? "PASS" : "FAIL");
    }
    std::println("");
    std::println("{}", allCorrect ? "All layouts produced correct results."
                                  : "Some layouts produced WRONG results; see FAIL above.");

    return allCorrect ? 0 : 1;
}
