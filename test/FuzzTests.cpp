// Randomized tests: build random networks, run them through Rail on several thread counts, and compare every
// station's result with a small reference model that runs the same network one station at a time, in the order the
// stations were added. The model is written from the rules in the README, not from Rail's code, so any difference is
// either a bug in Rail or a rule the README gets wrong.
//
// Each network mixes everything a station can do: reading, modifying, handling, writing, share-writing and deferring
// events, looking up and requesting resources, parallel loops over events and over RAIL_DATA, main-threaded stations, stations that throw and get deactivated, stations
// toggled between ticks and stations added or removed while the network is running.
//
// Environment variables, for longer runs than the default:
//   RAIL_FUZZ_ITERATIONS  random networks to try (default 200)
//   RAIL_FUZZ_SEED        first seed (default 1); a failure prints the seed that reproduces it
//   RAIL_SOAK_TICKS       ticks for the long-running test (default 3,000)

#include "Rail.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <format>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
    constexpr std::size_t Types = 4;

    template <std::size_t N> struct FuzzEvent : public Rail::Event
    {
        std::uint64_t Value = 0;
    };

    // splitmix64: every bit of the input affects every bit of the output, so any difference shows
    std::uint64_t Mix(std::uint64_t x)
    {
        x += 0x9E3779B97F4A7C15ULL;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return x ^ (x >> 31);
    }

    std::uint64_t EmitValue(std::uint64_t sum, std::uint64_t tick, std::uint64_t id, std::size_t type, int index,
                            bool deferred)
    {
        return Mix(sum ^ (tick * 1'315'423'911ULL) ^ (id << 20) ^ (type << 40) ^ static_cast<std::uint64_t>(index) ^
                   (deferred ? 0xD00DULL << 48 : 0));
    }

    std::uint64_t AttachValue(std::uint64_t id, std::size_t type, int index)
    {
        return Mix(id * 77 + type * 1'000 + static_cast<std::uint64_t>(index));
    }

    // what a station takes from an event. stations that loop one at a time also mix in the event's position, so events
    // in the wrong order show; parallel loops visit events in any order, so they only use the value
    std::uint64_t SeenValue(std::uint64_t value, std::size_t position, bool ordered)
    {
        return ordered ? Mix(value ^ Mix(position + 1)) : Mix(value);
    }

    // every network has one resource station holding numbers under a few keys. stations that use it add what they find
    // to their sum, and request a new number under one key each tick
    constexpr std::uint64_t ResourceKeys = 4;

    std::uint64_t ResourceKey(std::uint64_t sum)
    {
        return sum % ResourceKeys;
    }

    std::uint64_t ResourceValue(std::uint64_t sum, std::uint64_t tick, std::uint64_t id)
    {
        return Mix(sum ^ (tick << 8) ^ (id << 32) ^ 0x5EEDULL);
    }

    std::uint64_t FoundValue(std::uint64_t key, std::uint64_t value)
    {
        return Mix(value ^ Mix(key + 1));
    }

    std::uint64_t DataStart(std::uint64_t id, int index)
    {
        return Mix(id * 1'000 + static_cast<std::uint64_t>(index));
    }

    enum class Mode : std::uint8_t
    {
        None,
        Read,
        Modify,
        Write,
        Defer,
        Shared,
    };

    enum class Fail : std::uint8_t
    {
        Never,
        AtStart, // throws before doing anything
        AtEnd,   // throws after changing events and data, but before its emits and handles are committed
    };

    // everything a random station does
    struct StationPlan
    {
        std::array<Mode, Types> Modes{};
        bool MainThreaded = false;
        bool ParallelLoops = false; // ParallelObserve and ParallelDispatch instead of Observe and Dispatch
        int Emits = 0;              // per written type, per tick
        int AttachEmits = 0;        // per written type, in OnAttach
        int DataSize = 0;           // elements in its RAIL_DATA, updated with Parallel every tick
        bool UsesResources = false; // looks up every key, then requests one, every tick
        Fail FailMode = Fail::Never;
        int FailPeriod = 0;
        std::uint64_t Id = 0;

        bool FailsOn(std::uint64_t tick) const
        {
            return FailMode != Fail::Never && (tick + Id) % static_cast<std::uint64_t>(FailPeriod) == 0;
        }

        std::string Describe() const
        {
            static constexpr const char* names[] = {"-", "read", "modify", "write", "defer", "shared"};
            std::string text = std::format("station {}:", Id);
            for (std::size_t t = 0; t < Types; t++)
            {
                text += std::format(" E{}={}", t, names[static_cast<int>(Modes[t])]);
            }
            text += std::format(" main={} parallel={} emits={} attach={} data={} resources={} fail={}/{}", MainThreaded,
                                ParallelLoops, Emits, AttachEmits, DataSize, UsesResources, static_cast<int>(FailMode),
                                FailPeriod);
            return text;
        }
    };

    // what one station ended with; compared between Rail and the model
    struct Outcome
    {
        std::uint64_t Sum = 0;     // everything it saw, folded tick by tick
        std::uint64_t DataSum = 0; // its RAIL_DATA at the end
        bool Active = true;

        bool operator==(const Outcome&) const = default;
    };

    // something the test does between two ticks
    struct Action
    {
        enum class Kind
        {
            Toggle,
            Add,
            Remove,
        };

        int Tick = 0; // happens before this tick
        Kind What = Kind::Toggle;
        std::size_t Station = 0;
        StationPlan Plan;
    };

    struct Script
    {
        std::uint64_t Seed = 0;
        int Ticks = 0;
        std::vector<StationPlan> Initial;
        std::vector<Action> Actions;
        std::size_t StationCount = 0; // initial and added

        std::string Describe() const
        {
            std::string text = std::format("seed {}, {} ticks, {} actions\n", Seed, Ticks, Actions.size());
            for (const StationPlan& plan : Initial)
            {
                text += "  " + plan.Describe() + "\n";
            }
            for (const Action& action : Actions)
            {
                if (action.What == Action::Kind::Add)
                {
                    text += std::format("  before tick {} add {}\n", action.Tick, action.Plan.Describe());
                }
                else
                {
                    text += std::format("  before tick {} toggle station {}\n", action.Tick, action.Station);
                }
            }
            return text;
        }
    };

    // ---- generating ----

    StationPlan RandomPlan(std::mt19937_64& rng, std::uint64_t id)
    {
        auto chance = [&rng](int percent) { return static_cast<int>(rng() % 100) < percent; };

        StationPlan plan;
        plan.Id = id;
        for (Mode& mode : plan.Modes)
        {
            int roll = static_cast<int>(rng() % 100);
            mode = roll < 45 ? Mode::None
                 : roll < 62 ? Mode::Read
                 : roll < 78 ? Mode::Modify
                 : roll < 87 ? Mode::Write
                 : roll < 95 ? Mode::Shared
                             : Mode::Defer;
        }
        plan.MainThreaded = chance(15);
        plan.ParallelLoops = chance(50);
        plan.Emits = static_cast<int>(rng() % 9);
        plan.AttachEmits = chance(30) ? static_cast<int>(rng() % 4) : 0;
        plan.DataSize = chance(30) ? static_cast<int>(rng() % 300) : 0;
        plan.UsesResources = chance(30);
        if (chance(12))
        {
            plan.FailMode = chance(50) ? Fail::AtStart : Fail::AtEnd;
            plan.FailPeriod = 3 + static_cast<int>(rng() % 15);
        }
        return plan;
    }

    Script Generate(std::uint64_t seed, int ticks)
    {
        std::mt19937_64 rng(seed);
        Script script;
        script.Seed = seed;
        script.Ticks = ticks;

        std::size_t initial = 1 + rng() % 24;
        for (std::size_t i = 0; i < initial; i++)
        {
            script.Initial.push_back(RandomPlan(rng, script.StationCount++));
        }

        for (int tick = 1; tick < ticks; tick++)
        {
            if (rng() % 100 < 15)
            {
                script.Actions.push_back(
                    Action{.Tick = tick, .What = Action::Kind::Toggle, .Station = rng() % script.StationCount}
                );
            }
            if (rng() % 100 < 4)
            {
                script.Actions.push_back(
                    Action{.Tick = tick, .What = Action::Kind::Remove, .Station = rng() % script.StationCount}
                );
            }
            if (rng() % 100 < 5 && script.StationCount < 40)
            {
                script.Actions.push_back(Action{
                    .Tick = tick,
                    .What = Action::Kind::Add,
                    .Plan = RandomPlan(rng, script.StationCount++),
                });
            }
        }
        return script;
    }

    // ---- the reference model ----

    class Model
    {
    public:
        void Add(const StationPlan& plan)
        {
            Entry entry{.Plan = plan};
            for (int i = 0; i < plan.DataSize; i++)
            {
                entry.Data.push_back(DataStart(plan.Id, i));
            }

            // events emitted in OnAttach are committed straight away, so they are seen on the next tick
            for (std::size_t t = 0; t < Types; t++)
            {
                if (plan.Modes[t] == Mode::Write || plan.Modes[t] == Mode::Shared)
                {
                    for (int i = 0; i < plan.AttachEmits; i++)
                    {
                        m_Current[t].push_back(Slot{.Value = AttachValue(plan.Id, t, i)});
                    }
                }
            }
            m_Stations.push_back(std::move(entry));
        }

        void Toggle(std::size_t station)
        {
            if (!m_Stations[station].Removed)
            {
                m_Stations[station].Out.Active = !m_Stations[station].Out.Active;
            }
        }

        // a removed station stops running and keeps what it had; the rest keep their order
        void Remove(std::size_t station)
        {
            m_Stations[station].Removed = true;
        }

        void Tick(std::uint64_t tick)
        {
            // stations run one at a time, in the order they were added
            for (Entry& station : m_Stations)
            {
                if (station.Out.Active && !station.Removed)
                {
                    Run(station, tick);
                }
            }

            // resource requests are applied after the tick, in the order the stations were added
            for (auto [key, value] : m_Requests)
            {
                m_Resources[key] = value;
            }
            m_Requests.clear();

            // events last one tick; deferred events arrive for the next
            for (std::size_t t = 0; t < Types; t++)
            {
                m_Current[t] = std::move(m_Next[t]);
                m_Next[t].clear();
            }
        }

        std::vector<Outcome> Outcomes() const
        {
            std::vector<Outcome> outcomes;
            for (const Entry& station : m_Stations)
            {
                Outcome out = station.Out;
                for (std::uint64_t value : station.Data)
                {
                    out.DataSum += value;
                }
                outcomes.push_back(out);
            }
            return outcomes;
        }

    private:
        struct Slot
        {
            std::uint64_t Value = 0;
            bool Handled = false;
        };

        struct Entry
        {
            StationPlan Plan;
            Outcome Out;
            std::vector<std::uint64_t> Data;
            bool Removed = false;
        };

        void Run(Entry& station, std::uint64_t tick)
        {
            const StationPlan& plan = station.Plan;
            bool failing = plan.FailsOn(tick);
            if (failing && plan.FailMode == Fail::AtStart)
            {
                station.Out.Active = false;
                return;
            }

            std::uint64_t sum = 0;
            std::vector<std::pair<std::size_t, std::size_t>> handles;
            bool ordered = !plan.ParallelLoops;
            for (std::size_t t = 0; t < Types; t++)
            {
                std::size_t position = 0;
                for (std::size_t i = 0; i < m_Current[t].size(); i++)
                {
                    Slot& slot = m_Current[t][i];
                    if (slot.Handled)
                    {
                        continue;
                    }
                    if (plan.Modes[t] == Mode::Read)
                    {
                        sum += SeenValue(slot.Value, position++, ordered);
                    }
                    else if (plan.Modes[t] == Mode::Modify)
                    {
                        sum += SeenValue(slot.Value, position++, ordered);
                        slot.Value = Mix(slot.Value ^ plan.Id);
                        if (slot.Value % 4 == 0)
                        {
                            handles.emplace_back(t, i);
                        }
                    }
                }
            }

            if (plan.UsesResources)
            {
                for (std::uint64_t key = 0; key < ResourceKeys; key++)
                {
                    if (auto it = m_Resources.find(key); it != m_Resources.end())
                    {
                        sum += FoundValue(key, it->second);
                    }
                }
            }

            for (std::uint64_t& value : station.Data)
            {
                value = Mix(value + sum);
            }
            station.Out.Sum = Mix(station.Out.Sum ^ sum);

            // a station that throws keeps its changes to events and data, but loses its emits and handles
            if (failing && plan.FailMode == Fail::AtEnd)
            {
                station.Out.Active = false;
                return;
            }

            for (auto [t, i] : handles)
            {
                m_Current[t][i].Handled = true;
            }
            if (plan.UsesResources)
            {
                m_Requests.emplace_back(ResourceKey(sum), ResourceValue(sum, tick, plan.Id));
            }
            for (std::size_t t = 0; t < Types; t++)
            {
                for (int i = 0; i < plan.Emits; i++)
                {
                    if (plan.Modes[t] == Mode::Write || plan.Modes[t] == Mode::Shared)
                    {
                        m_Current[t].push_back(Slot{.Value = EmitValue(sum, tick, plan.Id, t, i, false)});
                    }
                    else if (plan.Modes[t] == Mode::Defer)
                    {
                        m_Next[t].push_back(Slot{.Value = EmitValue(sum, tick, plan.Id, t, i, true)});
                    }
                }
            }
        }

        std::array<std::vector<Slot>, Types> m_Current;
        std::array<std::vector<Slot>, Types> m_Next;
        std::vector<Entry> m_Stations;
        std::unordered_map<std::uint64_t, std::uint64_t> m_Resources;
        std::vector<std::pair<std::uint64_t, std::uint64_t>> m_Requests;
    };

    std::vector<Outcome> RunModel(const Script& script)
    {
        Model model;
        for (const StationPlan& plan : script.Initial)
        {
            model.Add(plan);
        }

        std::size_t next = 0;
        for (int tick = 0; tick < script.Ticks; tick++)
        {
            for (; next < script.Actions.size() && script.Actions[next].Tick == tick; next++)
            {
                const Action& action = script.Actions[next];
                if (action.What == Action::Kind::Add)
                {
                    model.Add(action.Plan);
                }
                else if (action.What == Action::Kind::Remove)
                {
                    model.Remove(action.Station);
                }
                else
                {
                    model.Toggle(action.Station);
                }
            }
            model.Tick(static_cast<std::uint64_t>(tick));
        }
        return model.Outcomes();
    }

    // ---- the same network in Rail ----

    template <typename T> struct TypePorts
    {
        std::optional<Rail::Read<T>> Read;
        std::optional<Rail::Modify<T>> Modify;
        std::optional<Rail::Write<T>> Write;
        std::optional<Rail::WriteDefer<T>> Defer;
        std::optional<Rail::WriteShared<T>> Shared;
    };

    template <std::size_t... Ns> auto MakePorts(std::index_sequence<Ns...>)
    {
        return std::tuple<TypePorts<FuzzEvent<Ns>>...>{};
    }

    using AllPorts = decltype(MakePorts(std::make_index_sequence<Types>{}));

    struct FuzzResource
    {
        std::uint64_t Value = 0;
    };

    struct StoreResource
    {
        std::uint64_t Key = 0;
        std::uint64_t Value = 0;
    };

    Rail::Id ResourceId(std::uint64_t key)
    {
        Rail::Id id;
        id.Value = key + 1;
        return id;
    }

    // the resource station every network has
    class FuzzResources : public Rail::ResourceStation<FuzzResource, StoreResource>
    {
    public:
        const FuzzResource* Find(Rail::Id id) const override
        {
            auto it = m_Values.find(id);
            return it == m_Values.end() ? nullptr : &it->second;
        }

    private:
        void OnRequest(StoreResource&& store) override
        {
            m_Values[ResourceId(store.Key)] = FuzzResource{store.Value};
        }

        std::unordered_map<Rail::Id, FuzzResource> m_Values;
    };

    class FuzzStation : public Rail::Station
    {
    public:
        FuzzStation(const StationPlan& plan, Outcome* out, std::vector<Rail::Station*>* registry)
            : m_Plan(plan), m_Out(out)
        {
            registry->push_back(this);
            CreatePorts(std::make_index_sequence<Types>{});
            if (plan.UsesResources)
            {
                m_Resources.emplace(this);
            }

            m_Data.Reserve(plan.DataSize);
            for (int i = 0; i < plan.DataSize; i++)
            {
                m_Data.Add(DataStart(plan.Id, i));
            }
        }

        void OnAttach() override
        {
            AttachEmits(std::make_index_sequence<Types>{});
        }

        void OnTick(Rail::TickContext tick) override
        {
            bool failing = m_Plan.FailsOn(tick.Tick);
            if (failing && m_Plan.FailMode == Fail::AtStart)
            {
                throw std::runtime_error("fuzz station failed at the start of its tick");
            }

            std::uint64_t sum = Consume(tick, std::make_index_sequence<Types>{});

            if (m_Resources)
            {
                for (std::uint64_t key = 0; key < ResourceKeys; key++)
                {
                    if (const FuzzResource* found = m_Resources->Find(ResourceId(key)))
                    {
                        sum += FoundValue(key, found->Value);
                    }
                }
            }

            m_Data.Parallel(tick, 8, [sum](std::uint64_t& value) { value = Mix(value + sum); });
            m_Out->Sum = Mix(m_Out->Sum ^ sum);

            EmitAll(tick.Tick, sum, std::make_index_sequence<Types>{});
            if (m_Resources)
            {
                m_Resources->Request(
                    StoreResource{.Key = ResourceKey(sum), .Value = ResourceValue(sum, tick.Tick, m_Plan.Id)}
                );
            }

            if (failing && m_Plan.FailMode == Fail::AtEnd)
            {
                throw std::runtime_error("fuzz station failed at the end of its tick");
            }
        }

        void OnDetach() override
        {
            for (std::uint64_t value : m_Data)
            {
                m_Out->DataSum += value;
            }
        }

    private:
        template <std::size_t... Ns> void CreatePorts(std::index_sequence<Ns...>)
        {
            (CreatePortsFor<Ns>(), ...);
        }

        template <std::size_t N> void CreatePortsFor()
        {
            auto& ports = std::get<N>(m_Ports);
            switch (m_Plan.Modes[N])
            {
            case Mode::Read:
                ports.Read.emplace(this);
                break;
            case Mode::Modify:
                ports.Modify.emplace(this);
                break;
            case Mode::Write:
                ports.Write.emplace(this);
                break;
            case Mode::Defer:
                ports.Defer.emplace(this);
                break;
            case Mode::Shared:
                ports.Shared.emplace(this);
                break;
            case Mode::None:
                break;
            }
        }

        template <std::size_t... Ns> void AttachEmits(std::index_sequence<Ns...>)
        {
            (AttachEmitsFor<Ns>(), ...);
        }

        template <std::size_t N> void AttachEmitsFor()
        {
            auto& ports = std::get<N>(m_Ports);
            for (int i = 0; i < m_Plan.AttachEmits; i++)
            {
                if (ports.Write)
                {
                    ports.Write->Emit(FuzzEvent<N>{.Value = AttachValue(m_Plan.Id, N, i)});
                }
                else if (ports.Shared)
                {
                    ports.Shared->Emit(FuzzEvent<N>{.Value = AttachValue(m_Plan.Id, N, i)});
                }
            }
        }

        template <std::size_t... Ns> std::uint64_t Consume(const Rail::TickContext& tick, std::index_sequence<Ns...>)
        {
            return (ConsumeFor<Ns>(tick) + ...);
        }

        template <std::size_t N> std::uint64_t ConsumeFor(const Rail::TickContext& tick)
        {
            auto& ports = std::get<N>(m_Ports);
            std::uint64_t id = m_Plan.Id;

            if (ports.Read)
            {
                if (m_Plan.ParallelLoops)
                {
                    std::atomic<std::uint64_t> sum{0};
                    ports.Read->ParallelObserve(
                        tick, 2, [&sum](const FuzzEvent<N>& event) { sum.fetch_add(Mix(event.Value), std::memory_order_relaxed); }
                    );
                    return sum.load();
                }

                std::uint64_t sum = 0;
                std::size_t position = 0;
                for (const FuzzEvent<N>& event : ports.Read->Observe())
                {
                    sum += SeenValue(event.Value, position++, true);
                }
                return sum;
            }

            if (ports.Modify)
            {
                auto change = [id](Rail::EventRef<FuzzEvent<N>> event, std::uint64_t seen) -> std::uint64_t
                {
                    event.Mutable().Value = Mix(event->Value ^ id);
                    if (event->Value % 4 == 0)
                    {
                        event.Handle();
                    }
                    return seen;
                };

                if (m_Plan.ParallelLoops)
                {
                    std::atomic<std::uint64_t> sum{0};
                    ports.Modify->ParallelDispatch(
                        tick, 2, [&sum, &change](Rail::EventRef<FuzzEvent<N>> event)
                        { sum.fetch_add(change(event, SeenValue(event->Value, 0, false)), std::memory_order_relaxed); }
                    );
                    return sum.load();
                }

                std::uint64_t sum = 0;
                std::size_t position = 0;
                for (auto event : ports.Modify->Dispatch())
                {
                    sum += change(event, SeenValue(event->Value, position++, true));
                }
                return sum;
            }

            return 0;
        }

        template <std::size_t... Ns> void EmitAll(std::uint64_t tick, std::uint64_t sum, std::index_sequence<Ns...>)
        {
            (EmitFor<Ns>(tick, sum), ...);
        }

        template <std::size_t N> void EmitFor(std::uint64_t tick, std::uint64_t sum)
        {
            auto& ports = std::get<N>(m_Ports);
            for (int i = 0; i < m_Plan.Emits; i++)
            {
                if (ports.Write)
                {
                    ports.Write->Emit(FuzzEvent<N>{.Value = EmitValue(sum, tick, m_Plan.Id, N, i, false)});
                }
                else if (ports.Defer)
                {
                    ports.Defer->Emit(FuzzEvent<N>{.Value = EmitValue(sum, tick, m_Plan.Id, N, i, true)});
                }
                else if (ports.Shared)
                {
                    ports.Shared->Emit(FuzzEvent<N>{.Value = EmitValue(sum, tick, m_Plan.Id, N, i, false)});
                }
            }
        }

        StationPlan m_Plan;
        Outcome* m_Out;
        AllPorts m_Ports;
        std::optional<Rail::Resources<FuzzResource>> m_Resources;
        RAIL_DATA(m_Data, std::uint64_t);
    };

    class MainThreadedFuzzStation : public FuzzStation
    {
    public:
        RAIL_MAIN_THREADED();
        using FuzzStation::FuzzStation;
    };

    void AddToNetwork(Rail::Network& network, const StationPlan& plan, std::deque<Outcome>& outcomes,
                      std::vector<Rail::Station*>& registry)
    {
        Outcome* out = &outcomes.emplace_back();
        if (plan.MainThreaded)
        {
            network.AddStation<MainThreadedFuzzStation>(plan, out, &registry);
        }
        else
        {
            network.AddStation<FuzzStation>(plan, out, &registry);
        }
    }

    std::vector<Outcome> RunRail(const Script& script, std::size_t threads)
    {
        std::deque<Outcome> outcomes;
        std::vector<Rail::Station*> registry;
        std::vector<bool> active;
        std::vector<int> removedActive; // -1 while a station is in the network, else whether it was active
        {
            Rail::Network network;
            network.SetNumberOfWorkers(threads);
            network.AddStation<FuzzResources>();
            for (const StationPlan& plan : script.Initial)
            {
                AddToNetwork(network, plan, outcomes, registry);
            }

            std::size_t next = 0;
            for (int tick = 0; tick < script.Ticks; tick++)
            {
                for (; next < script.Actions.size() && script.Actions[next].Tick == tick; next++)
                {
                    const Action& action = script.Actions[next];
                    removedActive.resize(registry.size(), -1);
                    Rail::Station* station = action.What == Action::Kind::Add ? nullptr : registry[action.Station];
                    if (action.What == Action::Kind::Add)
                    {
                        AddToNetwork(network, action.Plan, outcomes, registry);
                    }
                    else if (station == nullptr)
                    {
                        // already removed
                    }
                    else if (action.What == Action::Kind::Remove)
                    {
                        removedActive[action.Station] = station->IsActive();
                        network.RemoveStation(station);
                        registry[action.Station] = nullptr;
                    }
                    else
                    {
                        station->Toggle();
                    }
                }
                network.Tick(0.0);
            }

            removedActive.resize(registry.size(), -1);
            for (std::size_t i = 0; i < registry.size(); i++)
            {
                active.push_back(registry[i] ? registry[i]->IsActive() : removedActive[i] == 1);
            }
        }
        // the network is destroyed, so every station has written its data in OnDetach

        std::vector<Outcome> result(outcomes.begin(), outcomes.end());
        for (std::size_t i = 0; i < result.size(); i++)
        {
            result[i].Active = active[i];
        }
        return result;
    }

    // ---- running ----

    std::uint64_t EnvOr(const char* name, std::uint64_t fallback)
    {
        const char* text = std::getenv(name);
        if (text == nullptr)
        {
            return fallback;
        }
        char* end = nullptr;
        std::uint64_t value = std::strtoull(text, &end, 10);
        return (end != text && *end == '\0') ? value : fallback;
    }

    std::vector<std::size_t> ThreadCounts()
    {
        std::size_t hardware = std::max(1u, std::thread::hardware_concurrency());
        std::vector<std::size_t> counts;
        for (std::size_t count : {std::size_t{1}, std::size_t{2}, std::size_t{4}, hardware})
        {
            if (count <= hardware && !std::ranges::contains(counts, count))
            {
                counts.push_back(count);
            }
        }
        return counts;
    }

    // runs the script on every thread count; returns an empty string when Rail matches the model everywhere
    std::string Check(const Script& script)
    {
        std::vector<Outcome> expected = RunModel(script);
        for (std::size_t threads : ThreadCounts())
        {
            std::vector<Outcome> actual = RunRail(script, threads);
            if (actual.size() != expected.size())
            {
                return std::format("{} threads: {} stations in Rail, {} in the model\n{}", threads, actual.size(),
                                   expected.size(), script.Describe());
            }
            for (std::size_t i = 0; i < actual.size(); i++)
            {
                if (actual[i] != expected[i])
                {
                    return std::format(
                        "{} threads: station {} differs (sum {:#x} vs {:#x}, data {:#x} vs {:#x}, active {} vs {})\n{}",
                        threads, i, actual[i].Sum, expected[i].Sum, actual[i].DataSum, expected[i].DataSum,
                        actual[i].Active, expected[i].Active, script.Describe()
                    );
                }
            }
        }
        return {};
    }
}

TEST(Fuzz, RandomNetworksMatchTheReferenceModel)
{
    std::uint64_t iterations = EnvOr("RAIL_FUZZ_ITERATIONS", 200);
    std::uint64_t firstSeed = EnvOr("RAIL_FUZZ_SEED", 1);

    for (std::uint64_t seed = firstSeed; seed < firstSeed + iterations; seed++)
    {
        Script script = Generate(seed, 10 + static_cast<int>(seed % 30));
        std::string failure = Check(script);
        ASSERT_TRUE(failure.empty()) << "reproduce with RAIL_FUZZ_SEED=" << seed << " RAIL_FUZZ_ITERATIONS=1\n"
                                     << failure;
    }
}

TEST(Fuzz, LongRunningNetworkMatchesTheReferenceModel)
{
    int ticks = static_cast<int>(EnvOr("RAIL_SOAK_TICKS", 3'000));

    // a fixed, busy network: many stations, every feature, thousands of ticks
    Script script = Generate(0xC0FFEE, ticks);
    std::string failure = Check(script);
    ASSERT_TRUE(failure.empty()) << failure;
}

TEST(Fuzz, NetworksCanBeCreatedAndDestroyedRepeatedly)
{
    // one at a time, as the rule requires. every network owns a thread pool, and destroying it must never hang, crash
    // or leak threads; a program only does it once, at exit, so this repeats it to catch rare shutdown races
    for (std::uint64_t seed = 0; seed < 1'000; seed++)
    {
        Script script = Generate(seed + 10'000, 1 + static_cast<int>(seed % 3));
        RunRail(script, ThreadCounts().back());
    }
}
