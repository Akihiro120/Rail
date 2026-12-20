// Tests for resource stations and the Resources<T> port.
//
// A resource station owns every resource of one type and decides how they're stored. Other Stations look resources up
// during any tick, from any thread, and send requests, which are delivered after the tick, in add order, before the
// resource station's OnUpdate. Resources never order Stations.

#include "Rail.h"
#include "TestHelpers.h"
#include <cstdio>
#include <cstdlib>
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
        Rail::Id Id;
    };

    struct TextureLoaded
    {
        std::string Name;
    };

    class Textures : public Rail::ResourceStation<Texture, LoadTexture, UnloadTexture>
    {
    public:
        const Texture* Find(Rail::Id id) const override
        {
            auto it = m_Textures.find(id);
            return it == m_Textures.end() ? nullptr : &it->second;
        }

    private:
        void OnRequest(LoadTexture&& load) override
        {
            Seen::Calls.push_back("load " + load.Name);
            if (load.Width < 0)
            {
                throw std::runtime_error("bad width");
            }

            m_Textures[Rail::Id(load.Name)] = Texture{.Name = load.Name, .Width = load.Width};
            m_Loaded.Emit({.Name = load.Name});
        }

        void OnRequest(UnloadTexture&& unload) override
        {
            Seen::Calls.push_back("unload");
            m_Textures.erase(unload.Id);
        }

        void OnUpdate() override
        {
            Seen::Calls.push_back("update textures");
        }

        RAIL_WRITE(m_Loaded, TextureLoaded);
        std::unordered_map<Rail::Id, Texture> m_Textures;
    };

    // a second provider of the same type, which must be rejected
    class OtherTextures : public Rail::ResourceStation<Texture>
    {
    public:
        const Texture* Find(Rail::Id) const override
        {
            return nullptr;
        }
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

    class Materials : public Rail::ResourceStation<Material, MakeMaterial>
    {
    public:
        const Material* Find(Rail::Id id) const override
        {
            auto it = m_Materials.find(id);
            return it == m_Materials.end() ? nullptr : &it->second;
        }

    private:
        void OnRequest(MakeMaterial&& make) override
        {
            m_Materials[Rail::Id(make.Name)] = Material{.Name = make.Name};
            m_Waiting[Rail::Id(make.Name)] = make.Texture;
            m_Textures.Request(LoadTexture{.Name = make.Texture, .Width = 64});
        }

        void OnUpdate() override
        {
            // connect materials to textures that have arrived
            std::erase_if(
                m_Waiting,
                [this](const auto& entry)
                {
                    const Texture* texture = m_Textures.Find(Rail::Id(entry.second));
                    if (texture)
                    {
                        m_Materials[entry.first].Albedo = texture;
                    }
                    return texture != nullptr;
                }
            );
        }

        RAIL_RESOURCES(m_Textures, Texture);
        std::unordered_map<Rail::Id, Material> m_Materials;
        std::unordered_map<Rail::Id, std::string> m_Waiting;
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
            const Texture* texture = m_Textures.Find(Rail::Id(m_Name));
            Seen::Calls.push_back(
                std::format("tick {} {}: {}", tick.Tick, m_Name, texture ? std::to_string(texture->Width) : "missing")
            );

            if (tick.Tick == RequestTick)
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
            if (tick.Tick == 0)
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
            if (tick.Tick == 0)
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
            if (tick.Tick == 0)
            {
                m_Materials.Request(MakeMaterial{.Name = "stone", .Texture = "rock"});
            }

            const Material* stone = m_Materials.Find(Rail::Id("stone"));
            Seen::Calls.push_back(
                std::format(
                    "tick {}: {}",
                    tick.Tick,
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
                Seen::Calls.push_back(std::format("tick {} heard {}", tick.Tick, loaded.Name));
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
            m_Items.Parallel(
                tick,
                64,
                [this](int& item)
                {
                    const Texture* texture = m_Textures.Find(Rail::Id("rock"));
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

    class Blobs : public Rail::ResourceStation<Blob, StoreBlob>
    {
    public:
        const Blob* Find(Rail::Id id) const override
        {
            auto it = m_Blobs.find(id);
            return it == m_Blobs.end() ? nullptr : &it->second;
        }

    private:
        void OnRequest(StoreBlob&& store) override
        {
            m_Blobs[Rail::Id(store.Name)] = Blob{.Bytes = std::move(store.Bytes)};
        }

        std::unordered_map<Rail::Id, Blob> m_Blobs;
    };

    class BlobUser : public Rail::Station
    {
    public:
        void OnTick(Rail::TickContext tick) override
        {
            if (tick.Tick == 0)
            {
                m_Blobs.Request(StoreBlob{.Name = "data", .Bytes = std::make_unique<int>(42)});
            }
            else if (const Blob* blob = m_Blobs.Find(Rail::Id("data")))
            {
                Seen::Calls.push_back("blob " + std::to_string(*blob->Bytes));
            }
        }

    private:
        RAIL_RESOURCES(m_Blobs, Blob);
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

TEST(ResourceId, IsAHashOfTheName)
{
    static_assert(Rail::Id("rock") == Rail::Id("rock"));
    static_assert(Rail::Id("rock") != Rail::Id("rocks"));
    static_assert(Rail::Id().Value == 0);

    std::unordered_map<Rail::Id, int> map;
    map[Rail::Id("rock")] = 1;
    EXPECT_EQ(map.at(Rail::Id("rock")), 1);
}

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
    station->Activate();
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
    textures->Deactivate();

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
            m_Items.Parallel(tick, 0, [this](int&) { m_Textures.Request(LoadTexture{.Name = "x"}); });
        }

        RAIL_RESOURCES(m_Textures, Texture);
        RAIL_DATA(m_Items, int);
    };

    template <typename T>
    void RunWithTextures()
    {
        // route log messages to stderr so the death test can match them
        Rail::Internal::SetLogCallback(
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

TEST(ResourceDeathTest, RequestingATypeTheResourceStationDoesntTakeExits)
{
    EXPECT_EXIT(
        RunWithTextures<WrongRequest>(),
        ::testing::ExitedWithCode(EXIT_FAILURE),
        "resources don't take requests of type"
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
