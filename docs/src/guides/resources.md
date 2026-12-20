# Resources

Events are messages that last one tick. Resources are the long-lived things a program loads once and uses everywhere:
shaders, textures, meshes, sounds, item definitions, dialogue. Rail gives them their own category, with rules made for
long-lived data:

| | Events | Resources |
| --- | --- | --- |
| Lifetime | one tick | until the resource station removes them |
| Who changes them | the Station that emits them | only their **resource station**, between ticks |
| Reading | after the Stations that wrote them | any Station, any time during a tick, from any thread |
| Order between Stations | by add order and conflicts | **none**: resources never make a Station wait |

## A resource station

A resource station owns every resource of one type. It decides how they're stored, loaded and freed; Rail decides when
it's safe to change them.

```cpp
struct Texture
{
    VkImage Image;
    VkImageView View;
};

// what other Stations can ask for
struct LoadTexture
{
    std::string Path;
};

struct UnloadTexture
{
    Rail::Id Id;
};

class Textures : public Rail::ResourceStation<Texture, LoadTexture, UnloadTexture>
{
public:
    // how other Stations look a texture up: any storage you like
    const Texture* Find(Rail::Id id) const override
    {
        auto it = m_Textures.find(id);
        return it == m_Textures.end() ? nullptr : &it->second;
    }

private:
    // one OnRequest per request type; the compiler makes you handle each
    void OnRequest(LoadTexture&& load) override
    {
        m_Loader.Queue(load.Path);
    }

    void OnRequest(UnloadTexture&& unload) override
    {
        m_Retired.push_back(std::move(m_Textures.at(unload.Id)));
        m_Textures.erase(unload.Id);
    }

    // after every tick, alone: finish loads, free what's no longer used
    void OnUpdate() override
    {
        for (LoadedImage& image : m_Loader.TakeFinished())
        {
            m_Textures[Rail::Id(image.Path)] = Upload(image);
        }
        FreeRetiredOnceTheGpuIsDone(m_Retired);
    }

    std::unordered_map<Rail::Id, Texture> m_Textures;
    std::vector<Texture> m_Retired;
    TextureLoader m_Loader;
};
```

```cpp
network.AddStation<Textures>();
```

A resource station doesn't tick with the others; its work happens in `OnRequest` and `OnUpdate`, after each tick.

## Using resources

Any Station declares access to a resource type, then looks resources up and sends requests:

```cpp
class Hud : public Rail::Station
{
    RAIL_RESOURCES(m_Textures, Texture);

    void OnAttach() override
    {
        m_Textures.Request(LoadTexture{"ui/health.png"});
    }

    void OnTick(Rail::TickContext tick) override
    {
        if (const Texture* health = m_Textures.Find(Rail::Id("ui/health.png")))
        {
            // draw it; until it's loaded, Find returns nullptr
        }
    }
};
```

| Member | Does |
| --- | --- |
| `Find(id)` | the resource, or `nullptr` if it doesn't exist (yet) |
| `Contains(id)` | whether it exists |
| `Request(request)` | queues a request for the resource station, delivered after this tick |
| `Available()` | whether a resource station provides this type |

### Ids

`Rail::Id("ui/health.png")` hashes the name, so every Station computes the same id for the same name without asking
anyone, and looking it up compares integers. Name resources by their path, or by any name you like; a resource made at
runtime can be named the same way, such as `Rail::Id(std::format("shadowmap/{}", light))`.

## When things happen

```
tick N:     every Station runs; Find sees a fixed set of resources; Request queues requests
after it:   each resource station in add order: its requests (in the order the requesting Stations were added,
            each Station's in the order it made them), then its OnUpdate
tick N+1:   every Station sees the changes
```

- **During a tick nothing changes**, so `Find` is safe from any thread, including inside parallel loops, with no locks.
- **A resource requested in tick N** can be found from tick N+1, if the resource station stores it right away.
- **A Station that throws** has its requests from that tick thrown away, like its events.
- **Requests from `OnAttach`** are delivered after the next tick.

## Resources that depend on other resources

A resource station can use other resources too. A material that needs a texture asks for it from its own update:

```cpp
class Materials : public Rail::ResourceStation<Material, MakeMaterial>
{
    // ...
    void OnRequest(MakeMaterial&& make) override
    {
        m_Materials[Rail::Id(make.Name)] = Material{};
        m_Textures.Request(LoadTexture{make.TexturePath}); // delivered after the next tick
    }

    void OnUpdate() override
    {
        // connect materials to textures that have arrived
        for (auto& [id, material] : m_Materials)
        {
            material.Albedo = m_Textures.Find(material.TextureId);
        }
    }

    RAIL_RESOURCES(m_Textures, Texture);
};
```

Requests a resource station makes in its update are delivered after the following tick, so a chain of resources fills
in over a few ticks, and nothing waits.

## Rules

- **One resource station per resource type.** Adding a second for the same type is rejected: `AddStation` returns
  `nullptr` and logs why.
- **Only the resource station changes its resources,** in `OnAttach`, `OnRequest`, `OnUpdate` and `OnDetach`. Everything
  else gets `const` pointers.
- **Don't keep a pointer from `Find` for a later tick.** The resource station may replace or free it between ticks;
  look it up again, or keep the `Rail::Id`.
- **A resource station that throws** is logged and deactivated. Its resources can still be found; requests to it are
  dropped until it's activated again.
- **Removing the resource station** leaves its users finding nothing; adding a new one for the type reconnects them.
- **Using a type nothing provides** is reported on the first tick, and its requests are dropped with a warning.
- **Requesting a type the resource station doesn't take** asserts in debug builds; in release builds it's dropped with
  an error.

A resource station can also have write ports, to announce things such as `TextureLoaded`. Events it emits from
`OnRequest` or `OnUpdate` arrive in the next tick.
