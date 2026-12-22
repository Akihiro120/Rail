# Resources

Events are messages that last one tick. Resources are the long-lived things a program loads once and uses everywhere:
shaders, textures, meshes, sounds, item definitions, dialogue. Rail gives them their own category, with rules made for
long-lived data:

| | Events | Resources |
| --- | --- | --- |
| Lifetime | one tick | until their resource station removes them |
| Who changes them | the Station that emits them | only their **resource station**, between ticks |
| Reading | after the Stations that wrote them | any Station, any time during a tick, from any thread |
| Order between Stations | by add order and conflicts | **none**: resources never make a Station wait |

## The smallest resource station

A resource station owns every resource of one type. In its simplest form it just fills Rail's built-in storage:

```cpp
struct Colour
{
    float R, G, B;
};

class Palette : public Rail::ResourceStation<Colour>
{
    void OnAttach() override
    {
        Storage.Set(Rail::Id<Colour>("red"), Colour{1, 0, 0});
        Storage.Set(Rail::Id<Colour>("sky"), Colour{0.4f, 0.6f, 1});
    }
};
```

```cpp
network.AddStation<Palette>();
```

Every other Station can now look colours up. Everything beyond this is opt in.

## What a resource station can override

Every hook is optional. A resource station **can't** override `OnTick`: it doesn't tick.

| Hook | When it runs |
| --- | --- |
| constructor | when you call `AddStation`; the place to add request handlers |
| `OnAttach()` | once, right after it's added: create what others need straight away |
| your request handlers | after a tick, once per request, if added with `Requests.Handle` |
| `OnAfterTick()` | after every tick, once its requests are handled, while nothing else runs |
| `const T* Find(Rail::Id<T>) const` | whenever another Station looks a resource up, from any thread, during a tick; by default it looks in `Storage` |
| `OnDetach()` | once, when it's removed or the network is destroyed: free what it owns |

It may change its resources only in `OnAttach`, its request handlers, `OnAfterTick` and `OnDetach`. `Find` must only
read.

## What Rail gives a resource station

| Built-in | What it is |
| --- | --- |
| `Self` | its name and whether it's active, as in every Station |
| `Storage` | the built-in storage: `Set`, `Remove`, `Get`, `Find`, `Contains`, `Size`, `Empty`, `All` |
| `Requests` | opting in to requests: `Handle(handler)`, `Handle<R>(handler)`, `Handles<R>()` |
| `RAIL_WRITE` ports | events it emits between ticks, seen by every Station at the start of the next tick |
| `RAIL_RESOURCES` | other resource stations' resources, such as a device for a shader station |

Use `RAIL_WRITE` rather than `RAIL_WRITE_DEFER` for its events (deferring would delay them a further tick), and don't
give it read ports: its code runs after the tick's events are cleared, so what it needs to be told comes in as a
request. Don't name your own members `Self`, `Storage` or `Requests`.

[Stations and resource stations](../concepts/stations-and-resources.md) puts both kinds side by side.

## Using resources

A Station declares access to a resource type, then looks resources up:

```cpp
class Sky : public Rail::Station
{
    RAIL_RESOURCES(m_Colours, Colour);

    void OnTick(Rail::TickContext tick) override
    {
        if (const Colour* sky = m_Colours.Find(Rail::Id<Colour>("sky")))
        {
            // use it
        }
    }
};
```

| Member | Does |
| --- | --- |
| `Find(id)` | the resource, or `nullptr` if it doesn't exist (yet) |
| `Contains(id)` | whether it exists |
| `Request(request)` | sends the resource station a request, handled after this tick |
| `IsProvided()` | whether a resource station provides this type at all |

`Rail::Id<Colour>("sky")` hashes the name, so every Station computes the same id for the same name without asking
anyone, and lookups compare integers. The resource type is part of the id, so a colour's id can't be used to look up
a texture: that's a compile error. A
resource made at runtime can be named the same way: `Rail::Id<Texture>(std::format("shadowmap/{}", light))`.

An id is only a number, but in debug builds it also remembers its name, so it can be printed:

```cpp
Rail::Id<Texture> rock("textures/rock.png");
RAIL_WARN("missing {}", rock);   // debug: "missing textures/rock.png"   release: "missing #1f3a9c0b5e7d2a46"
rock.Name();                     // debug: "textures/rock.png"           release: ""
```

Debug builds also stop with a clear message if two different names ever hash to the same id, instead of letting them
silently share a resource. Release builds keep none of this, so an id there is exactly one integer.

### Choosing names

Paths make easy names, as long as every Station spells them the same way: hash them through one helper that makes them
relative to your assets folder, with forward slashes and in lower case. A file used two ways (an image as colour and as
data) or a resource with no file (a shadow map) needs a name of its own, such as `"textures/rock.png#linear"` or
`"shadowmap/sun"`. As content grows, short logical names (`"rock"`) with a manifest that maps them to files let files
move without touching code.

## Opt in: requests

To let other Stations ask for things (load this, unload that, build this), add a **request handler** for each kind of
request. A handler is any member function or callable that takes one request:

```cpp
struct LoadTexture
{
    std::string Path;
};

struct UnloadTexture
{
    Rail::Id<Texture> Id;
};

class Textures : public Rail::ResourceStation<Texture>
{
public:
    Textures()
    {
        Requests.Handle(&Textures::Load);
        Requests.Handle(&Textures::Unload);
    }

private:
    void Load(LoadTexture&& request)
    {
        m_Loader.Queue(request.Path);
    }

    void Unload(const UnloadTexture& request)
    {
        Storage.Remove(request.Id);
    }

    TextureLoader m_Loader;
};
```

```cpp
// in any Station with RAIL_RESOURCES(m_Textures, Texture)
m_Textures.Request(LoadTexture{"rock.png"});
```

- The request type comes from the handler's parameter, which can be taken by value, by `const&` or by `&&`.
- Lambdas work too: `Requests.Handle([this](const UnloadTexture& request) { Storage.Remove(request.Id); });`.
- A generic lambda has no type to read, so name it: `Requests.Handle<UnloadTexture>([](const auto& request) {...});`.
- Add handlers in the constructor or `OnAttach`, one per request type.
- A resource station with no handlers takes no requests; sending it one asserts in debug builds, and is dropped with an
  error in release builds.

## Opt in: work after every tick

Override `OnAfterTick` for work that isn't triggered by one request: finishing loads, freeing what nobody needs.

```cpp
void OnAfterTick() override
{
    for (LoadedImage& image : m_Loader.TakeFinished())
    {
        Storage.Set(Rail::Id<Texture>(image.Path), Upload(image));
    }
}
```

## Opt in: your own storage

The built-in storage is `Storage`: `Storage.Set(id, resource)`, `Storage.Remove(id)`, `Storage.Get(id)` (to change one),
`Storage.Find(id)`, `Storage.Contains(id)`, `Storage.Size()`, `Storage.Empty()` and `Storage.All()`. To
keep resources your own way (an array, a pool, a cache that evicts), override `Find` and store them however you like:

```cpp
class Meshes : public Rail::ResourceStation<Mesh>
{
public:
    const Mesh* Find(Rail::Id<Mesh> id) const override
    {
        auto slot = m_Slots.find(id);
        return slot == m_Slots.end() ? nullptr : &m_Pool[slot->second];
    }

private:
    std::unordered_map<Rail::Id<Mesh>, std::size_t> m_Slots;
    std::vector<Mesh> m_Pool;
};
```

`Find` is called from any thread during a tick, so it must only read.

## When things happen

```
tick N:     every Station runs; Find sees a fixed set of resources; Request queues requests
after it:   each resource station in add order: its requests (from Stations in the order they were added, each
            Station's in the order it made them), then its OnAfterTick
tick N+1:   every Station sees the changes
```

- **During a tick nothing changes**, so `Find` is safe from any thread, including inside parallel loops, with no locks.
- **A resource requested in tick N** can be found from tick N+1, if the handler stores it right away.
- **A Station that throws** has its requests from that tick thrown away, like its events.
- **Requests from `OnAttach`** are handled after the next tick.

## Resources that depend on other resources

A resource station can use other resources too. A material that needs a texture asks for it from its handler, and
connects it once it exists:

```cpp
class Materials : public Rail::ResourceStation<Material>
{
public:
    Materials()
    {
        Requests.Handle(&Materials::Make);
    }

private:
    void Make(MakeMaterial&& request)
    {
        Storage.Set(Rail::Id<Material>(request.Name), Material{});
        m_Waiting[Rail::Id<Material>(request.Name)] = Rail::Id<Texture>(request.TexturePath);
        m_Textures.Request(LoadTexture{request.TexturePath});
    }

    void OnAfterTick() override
    {
        std::erase_if(m_Waiting, [this](const auto& waiting) {
            const Texture* texture = m_Textures.Find(waiting.second);
            if (texture)
            {
                Storage.Get(waiting.first)->Albedo = texture;
            }
            return texture != nullptr;
        });
    }

    RAIL_RESOURCES(m_Textures, Texture);
    std::unordered_map<Rail::Id<Material>, Rail::Id<Texture>> m_Waiting;
};
```

Requests a resource station makes are handled after the following tick, so a chain of resources fills in over a few
ticks, and nothing waits.

## Rules

- **One resource station per resource type.** Adding a second for the same type is rejected: `AddStation` returns
  `nullptr` and logs why.
- **Only the resource station changes its resources,** in `OnAttach`, its request handlers, `OnAfterTick` and
  `OnDetach`. Everything else gets `const` pointers.
- **Resource stations don't tick with the others;** their `OnTick` can't be overridden.
- **Don't keep a pointer from `Find` for a later tick.** The resource station may replace or free it between ticks;
  look it up again, or keep its id.
- **A resource station that throws** is logged and deactivated. Its resources can still be found; requests to it are
  dropped until it's activated again.
- **Removing the resource station** leaves its users finding nothing; adding a new one for the type reconnects them.
- **Using a type nothing provides** is reported on the first tick, and requests for it are dropped with a warning.

A resource station can also have write ports, to announce things such as `TextureLoaded`. Events it emits from its
handlers or `OnAfterTick` arrive in the next tick.
