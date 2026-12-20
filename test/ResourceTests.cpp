// Tests for resource stations and the Resources<T> port.
//
// A resource station owns every resource of one type and decides how they're stored. Other Stations look resources up
// during any tick, from any thread, and send requests, which are delivered after the tick, in add order, before the
// resource station's OnAfterTick. Resources never order Stations. Taking requests and keeping resources in your own
// storage are both opt in.

#include "Rail.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
#include <format>
#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace RailTest;

namespace ResourceCheck
{
    struct Seen
    {
        // Stations that use resources run in parallel, so they record through a lock
        inline static Recorder<std::string> Calls;
    };

    // ---- textures ----

    struct Texture
    {
        std::string Name;
        int Width = 0;
    };

    struct LoadTexture
    {
        std::string Name;
        int Width = 0;
    };

    struct UnloadTexture
    {
        Rail::Id<Texture> Id;
    };

    struct TextureLoaded
    {
        std::string Name;
    };

    // keeps its textures itself, so it overrides Find; takes loads through a member function and unloads through a
    // lambda
    class Textures : public Rail::ResourceStation<Texture>
    {
    public:
        Textures()
        {
            Requests.Handle(&Textures::Load);
            Requests.Handle(
                [this](const UnloadTexture& unload)
                {
                    Seen::Calls.push_back("unload");
                    m_Textures.erase(unload.Id);
                }
            );
        }

        const Texture* Find(Rail::Id<Texture> id) const override
        {
            auto it = m_Textures.find(id);
            return it == m_Textures.end() ? nullptr : &it->second;
        }

    private:
        void Load(LoadTexture&& load)
        {
            Seen::Calls.push_back("load " + load.Name);
            if (load.Width < 0)
            {
                throw std::runtime_error("bad width");
            }

            m_Textures[Rail::Id<Texture>(load.Name)] = Texture{.Name = load.Name, .Width = load.Width};
            m_Loaded.Emit({.Name = load.Name});
        }

        void OnAfterTick() override
        {
            Seen::Calls.push_back("update textures");
        }

        RAIL_WRITE(m_Loaded, TextureLoaded);
        std::unordered_map<Rail::Id<Texture>, Texture> m_Textures;
    };

    // a second provider of the same type, which must be rejected
    class OtherTextures : public Rail::ResourceStation<Texture>
    {
    };

    // ---- materials, which depend on textures ----

    struct Material
    {
        std::string Name;
        const Texture* Albedo = nullptr; // filled in once the texture exists
    };

    struct MakeMaterial
    {
        std::string Name;
        std::string Texture;
    };

    // uses the built-in storage, so it has no Find of its own
    class Materials : public Rail::ResourceStation<Material>
    {
    public:
        Materials()
        {
            Requests.Handle(&Materials::Make);
        }

    private:
        void Make(MakeMaterial&& make)
        {
            Storage.Set(Rail::Id<Material>(make.Name), Material{.Name = make.Name});
            m_Waiting[Rail::Id<Material>(make.Name)] = make.Texture;
            m_Textures.Request(LoadTexture{.Name = make.Texture, .Width = 64});
        }

        void OnAfterTick() override
        {
            // connect materials to textures that have arrived
            std::erase_if(
                m_Waiting,
                [this](const auto& entry)
                {
                    const Texture* texture = m_Textures.Find(Rail::Id<Texture>(entry.second));
                    if (texture)
                    {
                        Storage.Get(entry.first)->Albedo = texture;
                    }
                    return texture != nullptr;
                }
            );
        }

        RAIL_RESOURCES(m_Textures, Texture);
        std::unordered_map<Rail::Id<Material>, std::string> m_Waiting;
    };

    // ---- users ----

    // requests a texture on the given tick, and reports what it finds every tick
    template <int Width, int RequestTick = 0>
    class TextureUser : public Rail::Station
    {
    public:
        explicit TextureUser(std::string name) : m_Name(std::move(name))
        {
        }

        void OnTick(Rail::TickContext tick) override
        {
            const Texture* texture = m_Textures.Find(Rail::Id<Texture>(m_Name));
            Seen::Calls.push_back(
                std::format("tick {} {}: {}", tick.Number, m_Name, texture ? std::to_string(texture->Width) : "missing")
            );

            if (tick.Number == RequestTick)
            {
                m_Textures.Request(LoadTexture{.Name = m_Name, .Width = Width});
            }
        }

    private:
        RAIL_RESOURCES(m_Textures, Texture);
        std::string m_Name;
    };

    // requests several textures in one tick
    class ManyRequests : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Number == 0)
            {
                m_Textures.Request(LoadTexture{.Name = "b1", .Width = 1});
                m_Textures.Request(LoadTexture{.Name = "b2", .Width = 2});
            }
        }

    private:
        RAIL_RESOURCES(m_Textures, Texture);
    };

    class RequestsInAttach : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            m_Textures.Request(LoadTexture{.Name = "from attach", .Width = 9});
        }

    private:
        RAIL_RESOURCES(m_Textures, Texture);
    };

    // requests, then throws on the first tick; on later ticks it only requests
    class RequestsThenThrows : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Number == 0)
            {
                m_Textures.Request(LoadTexture{.Name = "never", .Width = 1});
                throw std::runtime_error("broken");
            }
            m_Textures.Request(LoadTexture{.Name = "later", .Width = 1});
        }

    private:
        RAIL_RESOURCES(m_Textures, Texture);
    };

    class MaterialUser : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Number == 0)
            {
                m_Materials.Request(MakeMaterial{.Name = "stone", .Texture = "rock"});
            }

            const Material* stone = m_Materials.Find(Rail::Id<Material>("stone"));
            Seen::Calls.push_back(
                std::format(
                    "tick {}: {}",
                    tick.Number,
                    !stone ? "no material" : (stone->Albedo ? "stone with " + stone->Albedo->Name : "stone, no texture")
                )
            );
        }

    private:
        RAIL_RESOURCES(m_Materials, Material);
    };

    class LoadedReader : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            for (const TextureLoaded& loaded : m_Loaded)
            {
                Seen::Calls.push_back(std::format("tick {} heard {}", tick.Number, loaded.Name));
            }
        }

    private:
        RAIL_READ(m_Loaded, TextureLoaded);
    };

    // looks up a texture from every element of a parallel loop
    class ParallelFinder : public Rail::Station
    {
    public:
        void OnAttach() override
        {
            for (int i = 0; i < 20'000; ++i)
            {
                m_Items.Add(0);
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Items.ParallelForEach(
                tick,
                64,
                [this](int& item)
                {
                    const Texture* texture = m_Textures.Find(Rail::Id<Texture>("rock"));
                    item = texture ? texture->Width : -1;
                }
            );

            int found = 0;
            for (int item : m_Items)
            {
                found += item == 32;
            }
            Seen::Calls.push_back(std::format("found {}", found));
        }

    private:
        RAIL_RESOURCES(m_Textures, Texture);
        RAIL_DATA(m_Items, int);
    };

    // ---- move-only ----

    struct Blob
    {
        std::unique_ptr<int> Bytes;
    };

    struct StoreBlob
    {
        std::string Name;
        std::unique_ptr<int> Bytes;
    };

    // takes its requests by value
    class Blobs : public Rail::ResourceStation<Blob>
    {
    public:
        Blobs()
        {
            Requests.Handle([this](StoreBlob store) { Storage.Set(Rail::Id<Blob>(store.Name), Blob{.Bytes = std::move(store.Bytes)}); });
        }
    };

    class BlobUser : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Number == 0)
            {
                m_Blobs.Request(StoreBlob{.Name = "data", .Bytes = std::make_unique<int>(42)});
            }
            else if (const Blob* blob = m_Blobs.Find(Rail::Id<Blob>("data")))
            {
                Seen::Calls.push_back("blob " + std::to_string(*blob->Bytes));
            }
        }

    private:
        RAIL_RESOURCES(m_Blobs, Blob);
    };

    // ---- the smallest resource station, and other ways to accept requests ----

    struct Colour
    {
        int Rgb = 0;
    };

    // no requests and no Find: it fills the built-in storage once
    class Palette : public Rail::ResourceStation<Colour>
    {
        void OnAttach() override
        {
            Storage.Set(Rail::Id<Colour>("red"), Colour{0xFF0000});
            Storage.Set(Rail::Id<Colour>("blue"), Colour{0x0000FF});
        }
    };

    class PaletteUser : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            const Colour* red = m_Colours.Find(Rail::Id<Colour>("red"));
            Seen::Calls.push_back(
                std::format(
                    "provided {}, red {}, green {}",
                    m_Colours.IsProvided(),
                    red ? red->Rgb : -1,
                    m_Colours.Contains(Rail::Id<Colour>("green"))
                )
            );
        }

    private:
        RAIL_RESOURCES(m_Colours, Colour);
    };

    struct Shout
    {
        std::string Text;
    };

    struct Whisper
    {
        std::string Text;
    };

    // a const member function, and a generic lambda with its type written out
    class Echoes : public Rail::ResourceStation<Colour>
    {
    public:
        Echoes()
        {
            Requests.Handle(&Echoes::Hear);
            Requests.Handle<Whisper>([](const auto& whisper) { Seen::Calls.push_back("whisper " + whisper.Text); });
        }

    private:
        void Hear(const Shout& shout) const
        {
            Seen::Calls.push_back("shout " + shout.Text);
        }
    };

    class Talker : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext) override
        {
            m_Colours.Request(Shout{"hey"});
            m_Colours.Request(Whisper{"psst"});
        }

    private:
        RAIL_RESOURCES(m_Colours, Colour);
    };

    class ResourceTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Seen::Calls.clear();
        }

        void TickTimes(int ticks)
        {
            for (int i = 0; i < ticks; ++i)
            {
                network.Tick(0.0);
            }
        }

        int Logged(Rail::LogType type, const std::string& text) const
        {
            int count = 0;
            for (const LogEntry& entry : logs.Entries())
            {
                count += entry.Type == type && entry.Message.find(text) != std::string::npos;
            }
            return count;
        }

        LogCapture logs;
        Rail::Network network;
    };
}

using namespace ResourceCheck;

// ---- ids ----

// an id only works with the resource type it names
template <typename Port, typename Id>
concept CanFind = requires(const Port& port, Id id) { port.Find(id); };

TEST(ResourceId, IsTypedByTheResource)
{
    static_assert(CanFind<Rail::Resources<Texture>, Rail::Id<Texture>>);
    static_assert(!CanFind<Rail::Resources<Texture>, Rail::Id<Material>>);
    static_assert(!std::is_convertible_v<Rail::Id<Texture>, Rail::Id<Material>>);
}

TEST(ResourceId, IsAHashOfTheName)
{
    using TextureId = Rail::Id<Texture>;
    static_assert(TextureId("rock") == TextureId("rock"));
    static_assert(TextureId("rock") != TextureId("rocks"));
    static_assert(TextureId().Value == 0);

    std::unordered_map<TextureId, int> map;
    map[TextureId("rock")] = 1;
    EXPECT_EQ(map.at(TextureId("rock")), 1);
}

TEST(ResourceId, PrintsItsNameInDebugBuildsAndItsHashInRelease)
{
    Rail::Id<Texture> runtime(std::string("textures/") + "rock.png");
    static constexpr Rail::Id<Texture> compileTime("textures/grass.png");
    Rail::Id<Texture> unnamed;
    unnamed.Value = 12345;

#ifndef NDEBUG
    EXPECT_EQ(runtime.Name(), "textures/rock.png");
    EXPECT_EQ(compileTime.Name(), "textures/grass.png");
    EXPECT_EQ(std::format("missing {}", runtime), "missing textures/rock.png");
#else
    EXPECT_EQ(runtime.Name(), "");
    EXPECT_EQ(std::format("{}", runtime), std::format("#{:016x}", runtime.Value));
#endif

    // an id that was never given a name prints its hash in every build
    EXPECT_EQ(unnamed.Name(), "");
    EXPECT_EQ(std::format("{}", unnamed), "#0000000000003039");
}

TEST(ResourceId, TheNameDoesntAffectComparison)
{
    static constexpr Rail::Id<Texture> compileTime("textures/rock.png");
    Rail::Id<Texture> runtime(std::string("textures/rock.png"));
    Rail::Id<Texture> byValue;
    byValue.Value = runtime.Value;

    EXPECT_EQ(compileTime, runtime);
    EXPECT_EQ(runtime, byValue);
    EXPECT_FALSE(runtime < byValue || byValue < runtime);
}

TEST(ResourceId, CanBeNamedFromManyThreadsAtOnce)
{
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
    {
        threads.emplace_back(
            [t]
            {
                for (int i = 0; i < 200; ++i)
                {
                    Rail::Id<Texture> id(std::format("thread {} texture {}", t, i));
                    (void)id.Name();
                }
            }
        );
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }

#ifndef NDEBUG
    EXPECT_EQ(Rail::Id<Texture>(std::string("thread 3 texture 7")).Name(), "thread 3 texture 7");
#endif
}

// ---- opting in ----

TEST_F(ResourceTest, AResourceStationNeedsNoRequestsOrFind)
{
    network.AddStation<Palette>();
    network.AddStation<PaletteUser>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{std::format("provided true, red {}, green false", 0xFF0000)}));
}

TEST_F(ResourceTest, RequestHandlersCanBeConstMembersOrGenericLambdas)
{
    network.AddStation<Echoes>();
    network.AddStation<Talker>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"shout hey", "whisper psst"}));
}

TEST_F(ResourceTest, WithoutAResourceStationNothingIsProvided)
{
    network.AddStation<PaletteUser>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"provided false, red -1, green false"}));
}

#ifdef NDEBUG
TEST_F(ResourceTest, ARequestWithNoHandlerIsDroppedInReleaseBuilds)
{
    // debug builds assert at the Request instead
    network.AddStation<Palette>();
    network.AddStation<Talker>();

    network.Tick(0.0);
    EXPECT_EQ(Logged(Rail::LogType::Error, "has no request handler for"), 2);
}
#endif

// ---- requests and lookups ----

TEST_F(ResourceTest, RequestedResourcesAppearOnTheNextTick)
{
    network.AddStation<Textures>();
    network.AddStation<TextureUser<32>>("rock");

    TickTimes(2);
    EXPECT_EQ(
        Seen::Calls,
        (std::vector<std::string>{"tick 0 rock: missing", "load rock", "update textures", "tick 1 rock: 32",
                                  "update textures"})
    );
}

TEST_F(ResourceTest, RequestsArriveInAddOrderAndBeforeTheUpdate)
{
    // the requesting Stations are added after the resource station, and it still gets every request after the tick
    network.AddStation<Textures>();
    network.AddStation<TextureUser<1>>("a");
    network.AddStation<ManyRequests>();

    network.Tick(0.0);
    EXPECT_EQ(
        Seen::Calls, (std::vector<std::string>{"tick 0 a: missing", "load a", "load b1", "load b2", "update textures"})
    );
}

TEST_F(ResourceTest, StationsAddedBeforeTheResourceStationFindItsResources)
{
    network.AddStation<TextureUser<5>>("early");
    network.AddStation<Textures>();

    TickTimes(2);
    EXPECT_EQ(Seen::Calls[3], "tick 1 early: 5");
}

TEST_F(ResourceTest, ResourcesDontOrderStations)
{
    network.AddStation<TextureUser<1>>("a");
    network.AddStation<Textures>();
    network.AddStation<TextureUser<2>>("b");

    // no Station waits for another because of resources
    EXPECT_EQ(network.DumpGraph().find("-->"), std::string::npos);
}

TEST_F(ResourceTest, ResourcesCanBeFoundFromParallelLoops)
{
    network.AddStation<Textures>();
    network.AddStation<TextureUser<32>>("rock");
    network.AddStation<ParallelFinder>();

    TickTimes(3);
    EXPECT_NE(std::ranges::find(Seen::Calls, "found 0"), Seen::Calls.end());
    EXPECT_NE(std::ranges::find(Seen::Calls, "found 20000"), Seen::Calls.end());
}

TEST_F(ResourceTest, RequestsFromOnAttachAreDelivered)
{
    network.AddStation<Textures>();
    network.AddStation<RequestsInAttach>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"load from attach", "update textures"}));
}

TEST_F(ResourceTest, RequestsFromAStationThatThrowsAreDropped)
{
    network.AddStation<Textures>();
    RequestsThenThrows* station = network.AddStation<RequestsThenThrows>();

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"update textures"}));

    // switched back on, it requests again, and the request from the tick it threw is still gone
    station->Self.Activate();
    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"update textures", "load later", "update textures"}));
}

TEST_F(ResourceTest, EventsAResourceStationEmitsArriveNextTick)
{
    network.AddStation<Textures>();
    network.AddStation<TextureUser<3>>("rock");
    network.AddStation<LoadedReader>();

    TickTimes(2);
    EXPECT_NE(std::ranges::find(Seen::Calls, "tick 1 heard rock"), Seen::Calls.end());
}

TEST_F(ResourceTest, MoveOnlyRequestsAndResourcesWork)
{
    network.AddStation<Blobs>();
    network.AddStation<BlobUser>();

    TickTimes(2);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"blob 42"}));
}

// ---- resource stations that use other resources ----

TEST_F(ResourceTest, AResourceStationCanUseAnotherOnesResources)
{
    // materials ask for their texture in their own update, so it's loaded one tick later and connected the tick after
    network.AddStation<Materials>();
    network.AddStation<Textures>();
    network.AddStation<MaterialUser>();

    TickTimes(4);

    std::vector<std::string> ticks;
    for (const std::string& call : Seen::Calls)
    {
        if (call.starts_with("tick"))
        {
            ticks.push_back(call);
        }
    }
    EXPECT_EQ(
        ticks,
        (std::vector<std::string>{"tick 0: no material", "tick 1: stone, no texture", "tick 2: stone, no texture",
                                  "tick 3: stone with rock"})
    );
}

// ---- setup mistakes and failures ----

TEST_F(ResourceTest, UsingResourcesNothingProvidesIsReported)
{
    network.AddStation<TextureUser<1>>("lost");
    network.Tick(0.0);

    EXPECT_EQ(Logged(Rail::LogType::Validation, "uses ResourceCheck::Texture resources, but no resource station"), 1);
    EXPECT_EQ(Logged(Rail::LogType::Warn, "the request was dropped"), 1);
}

TEST_F(ResourceTest, ASecondResourceStationForATypeIsRejected)
{
    EXPECT_NE(network.AddStation<Textures>(), nullptr);
    EXPECT_EQ(network.AddStation<OtherTextures>(), nullptr);
    EXPECT_EQ(Logged(Rail::LogType::Validation, "another resource station already provides"), 1);
}

TEST_F(ResourceTest, RemovingTheResourceStationLeavesNothingToFind)
{
    Textures* textures = network.AddStation<Textures>();
    network.AddStation<TextureUser<7>>("rock");
    TickTimes(2);

    network.RemoveStation(textures);
    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls.back(), "tick 2 rock: missing");

    // a new one takes its place
    network.AddStation<Textures>();
    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls.back(), "update textures");
}

TEST_F(ResourceTest, AResourceStationThatThrowsIsDeactivatedButStillFound)
{
    network.AddStation<Textures>();
    network.AddStation<TextureUser<4>>("good");
    network.AddStation<TextureUser<-1, 1>>("bad");

    TickTimes(3);
    EXPECT_EQ(Logged(Rail::LogType::Error, "ResourceCheck::Textures threw and was deactivated: bad width"), 1);

    // what it had is still there; the two users run in parallel, so look for each rather than at an order
    EXPECT_NE(std::ranges::find(Seen::Calls, "tick 2 bad: missing"), Seen::Calls.end());
    EXPECT_NE(std::ranges::find(Seen::Calls, "tick 2 good: 4"), Seen::Calls.end());
}

TEST_F(ResourceTest, RequestsToAnInactiveResourceStationAreDropped)
{
    Textures* textures = network.AddStation<Textures>();
    network.AddStation<TextureUser<1>>("rock");
    textures->Self.Deactivate();

    network.Tick(0.0);
    EXPECT_EQ(Seen::Calls, (std::vector<std::string>{"tick 0 rock: missing"}));
    EXPECT_EQ(Logged(Rail::LogType::Warn, "is inactive, so 1 requests to it were dropped"), 1);
}

#if GTEST_HAS_DEATH_TEST && !defined(NDEBUG)

namespace ResourceCheck
{
    struct NotATextureRequest
    {
    };

    class WrongRequest : public Rail::Station
    {
        void OnTick(Rail::TickContext) override
        {
            m_Textures.Request(NotATextureRequest{});
        }

        RAIL_RESOURCES(m_Textures, Texture);
    };

    class RequestsInParallel : public Rail::Station
    {
        void OnAttach() override
        {
            for (int i = 0; i < 1000; ++i)
            {
                m_Items.Add(0);
            }
        }

        void OnTick(Rail::TickContext tick) override
        {
            m_Items.ParallelForEach(tick, 0, [this](int&) { m_Textures.Request(LoadTexture{.Name = "x"}); });
        }

        RAIL_RESOURCES(m_Textures, Texture);
        RAIL_DATA(m_Items, int);
    };

    // adds two handlers for the same request type
    class TwiceAccepted : public Rail::ResourceStation<Colour>
    {
    public:
        TwiceAccepted()
        {
            Requests.Handle([](const Shout&) {});
            Requests.Handle([](Shout) {});
        }
    };

    template <typename T>
    void RunWithTextures()
    {
        // route log messages to stderr so the death test can match them
        Rail::Detail::SetLogCallback(
            [](Rail::LogType, const char* msg)
            {
                std::fprintf(stderr, "%s\n", msg);
            }
        );

        Rail::Network network;
        network.AddStation<Textures>();
        network.AddStation<T>();
        network.Tick(0.0);
    }
}

TEST(ResourceDeathTest, RequestingATypeWithNoHandlerExits)
{
    EXPECT_EXIT(
        RunWithTextures<WrongRequest>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "has no request handler for"
    );
}

TEST(ResourceDeathTest, AddingTwoHandlersForATypeExits)
{
    EXPECT_EXIT(RunWithTextures<TwiceAccepted>(), ::testing::ExitedWithCode(EXIT_FAILURE), "already has a request handler");
}

TEST(ResourceDeathTest, TwoNamesWithTheSameHashExit)
{
    // real collisions are too rare to find by hand, so this hands the table two names for one hash
    EXPECT_EXIT(
        {
            Rail::Detail::SetLogCallback(
                [](Rail::LogType, const char* msg)
                {
                    std::fprintf(stderr, "%s\n", msg);
                }
            );
            Rail::Detail::RememberIdName(42, "textures/rock.png");
            Rail::Detail::RememberIdName(42, "textures/sand.png");
        },
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "Rail::Id collision: 'textures/rock.png' and 'textures/sand.png'"
    );
}

TEST(ResourceDeathTest, RequestingInsideAParallelLoopExits)
{
    EXPECT_EXIT(
        RunWithTextures<RequestsInParallel>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "Request called inside a parallel loop"
    );
}

#endif
