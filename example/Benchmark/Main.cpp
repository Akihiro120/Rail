// Rail benchmark
//
// Measures how long Network::Tick takes for common station layouts.
// Each scenario builds a fresh network, ticks it a few times to warm up, then
// times a fixed number of ticks. This is repeated several times; the best and
// median times per tick are reported.
//
// Usage: Benchmark [ticks] [runs]
// Build in Release for meaningful numbers: Debug builds keep every RAIL_ASSERT.

#include <Rail.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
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

template <int N>
struct Stage : public Rail::Event
{
    std::uint64_t X = 0;
};

namespace
{
    // everything consumed is added here, so the compiler can't remove the work
    std::uint64_t g_Sink = 0;
}

// ---- stations ----

// produces `count` Value events every tick
class ValueProducer : public Rail::Station
{
public:
    explicit ValueProducer(int count, Rail::EventOrder order = Rail::EventOrder::Continue)
        : m_Count(count), m_Order(order)
    {
    }

    void OnTick(Rail::TickContext tick) override
    {
        for (int i = 0; i < m_Count; ++i)
        {
            m_ValueOut.Produce(Rail::CreateTicket(Value{.X = tick.Tick + i}), m_Order);
        }
    }

private:
    Rail::Output<Value> m_ValueOut{this};
    int m_Count;
    Rail::EventOrder m_Order;
};

// reads every Value through Dispatch and handles it
class ValueConsumer : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto value : m_ValueIn.Dispatch())
        {
            g_Sink += value->X;
            value.Handle();
        }
    }

private:
    Rail::Input<Value> m_ValueIn{this};
};

// reads every Value through Observe, without handling it
template <int N>
class ValueObserver : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (const Value* value : m_ValueIn.Observe())
        {
            g_Sink += value->X;
        }
    }

private:
    Rail::Input<Value> m_ValueIn{this};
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
            payload.Data.assign(m_Size, tick.Tick);
            m_PayloadOut.Produce(Rail::CreateTicket(std::move(payload)));
        }
    }

private:
    Rail::Output<Payload> m_PayloadOut{this};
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
            g_Sink += payload->Data.front();
            payload.Handle();
        }
    }

private:
    Rail::Input<Payload> m_PayloadIn{this};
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
            m_StageOut.Produce(Rail::CreateTicket(Stage<0>{.X = tick.Tick + i}));
        }
    }

private:
    Rail::Output<Stage<0>> m_StageOut{this};
    int m_Count;
};

// middle stage: turns every Stage<N - 1> into a Stage<N>
template <int N>
class StageRelay : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto event : m_StageIn.Dispatch())
        {
            m_StageOut.Produce(Rail::CreateTicket(Stage<N>{.X = event->X + 1}));
            event.Handle();
        }
    }

private:
    Rail::Input<Stage<N - 1>> m_StageIn{this};
    Rail::Output<Stage<N>> m_StageOut{this};
};

// last stage: consumes Stage<N>
template <int N>
class StageSink : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
        for (auto event : m_StageIn.Dispatch())
        {
            g_Sink += event->X;
            event.Handle();
        }
    }

private:
    Rail::Input<Stage<N>> m_StageIn{this};
};

// does nothing; measures the cost of a station on its own
template <int N>
class IdleStation : public Rail::Station
{
public:
    void OnTick(Rail::TickContext) override
    {
    }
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
    };

    struct Result
    {
        std::string Name;
        std::uint64_t EventsPerTick = 0; // events produced per tick, across all stations
        double BestNs = 0.0;             // best time per tick
        double MedianNs = 0.0;           // median time per tick
    };

    // adds S<Offset + 0>, S<Offset + 1>, ... so each station has its own type
    template <template <int> class S, int Offset, int... Ns>
    void AddEach(Rail::NetworkRailing& railing, std::integer_sequence<int, Ns...>)
    {
        (railing.AddStation<S<Offset + Ns>>(), ...);
    }

    template <typename Setup>
    Result Measure(std::string name, std::uint64_t eventsPerTick, const Config& config, Setup setup)
    {
        std::vector<double> samples;
        samples.reserve(config.Runs);

        for (int run = 0; run < config.Runs; ++run)
        {
            Rail::Network network;
            network.CreateRailing(setup);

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

        std::ranges::sort(samples);
        return Result{
            .Name = std::move(name),
            .EventsPerTick = eventsPerTick,
            .BestNs = samples.front(),
            .MedianNs = samples[samples.size() / 2],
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

    void PrintHeader()
    {
        std::println("{:<44} {:>10} {:>12} {:>12} {:>12} {:>12}",
                     "scenario", "events", "best/tick", "median/tick", "per event", "events/s");
        std::println("{}", std::string(107, '-'));
    }

    void PrintResult(const Result& result)
    {
        std::string perEvent = "-";
        std::string rate = "-";
        if (result.EventsPerTick > 0)
        {
            double nsPerEvent = result.BestNs / static_cast<double>(result.EventsPerTick);
            perEvent = FormatTime(nsPerEvent);
            rate = std::format("{:.2f} M", 1'000.0 / nsPerEvent);
        }

        std::println("{:<44} {:>10} {:>12} {:>12} {:>12} {:>12}",
                     result.Name, result.EventsPerTick, FormatTime(result.BestNs), FormatTime(result.MedianNs),
                     perEvent, rate);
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
    Config config;
    if (argc > 1)
    {
        config.Ticks = ParseOr(argv[1], config.Ticks);
    }
    if (argc > 2)
    {
        config.Runs = ParseOr(argv[2], config.Runs);
    }

#ifndef NDEBUG
    std::println("warning: this is a Debug build; numbers include every RAIL_ASSERT and no optimisation\n");
#endif
    std::println("Rail benchmark: {} ticks per run, {} warm-up ticks, best and median of {} runs\n",
                 config.Ticks, config.WarmupTicks, config.Runs);

    PrintHeader();

    // throughput: one producer, one consumer that handles everything
    for (int count : {1, 100, 10'000})
    {
        PrintResult(Measure(std::format("throughput: 1 producer -> 1 consumer"), count, config,
                            [count](Rail::NetworkRailing& railing)
                            {
                                railing.AddStation<ValueProducer>(count);
                                railing.AddStation<ValueConsumer>();
                            }));
    }

    // fan-out: every observer reads every event
    constexpr int Observers = 16;
    PrintResult(Measure(std::format("fan-out: 1 producer -> {} observers", Observers), 1'000, config,
                        [](Rail::NetworkRailing& railing)
                        {
                            railing.AddStation<ValueProducer>(1'000);
                            AddEach<ValueObserver, 0>(railing, std::make_integer_sequence<int, Observers>{});
                        }));

    // pipeline: each relay reads the previous stage and produces the next one
    constexpr int Relays = 8;
    PrintResult(Measure(std::format("pipeline: source -> {} relays -> sink", Relays), 1'000 * (Relays + 1), config,
                        [](Rail::NetworkRailing& railing)
                        {
                            railing.AddStation<StageSource>(1'000);
                            AddEach<StageRelay, 1>(railing, std::make_integer_sequence<int, Relays>{});
                            railing.AddStation<StageSink<Relays>>();
                        }));

    // deferred: events are produced for the next tick
    PrintResult(Measure("deferred: produce for next tick -> consumer", 1'000, config,
                        [](Rail::NetworkRailing& railing)
                        {
                            railing.AddStation<ValueProducer>(1'000, Rail::EventOrder::Defer);
                            railing.AddStation<ValueConsumer>();
                        }));

    // payload: move-only events owning a 1 KiB heap buffer each
    PrintResult(Measure("payload: 1 KiB move-only events", 1'000, config,
                        [](Rail::NetworkRailing& railing)
                        {
                            railing.AddStation<PayloadProducer>(1'000, 128);
                            railing.AddStation<PayloadConsumer>();
                        }));

    // idle: cost of ticking stations that do nothing
    constexpr int IdleStations = 64;
    Result idle = Measure(std::format("idle: {} empty stations", IdleStations), 0, config,
                          [](Rail::NetworkRailing& railing)
                          {
                              AddEach<IdleStation, 0>(railing, std::make_integer_sequence<int, IdleStations>{});
                          });
    PrintResult(idle);
    std::println("\n{} per idle station per tick", FormatTime(idle.BestNs / IdleStations));

    // printed so the consumed values are observable
    std::println("(checksum {})", g_Sink);
}
