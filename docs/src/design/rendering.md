# Rendering with any graphics API

Rail doesn't include a renderer and isn't tied to a graphics API. This page shows a structure that works with OpenGL,
Vulkan, Direct3D 12 or Metal, using the same [patterns](patterns.md) as the rest of the program.

## The rule

**Gameplay names things; render Stations own the GPU.** Gameplay Stations hold IDs (`AssetId` for meshes and
materials) and describe what to draw. Render Stations own every buffer, texture, pipeline and command buffer, and turn
those descriptions into GPU work. Gameplay code never includes a graphics header, so you can replace the renderer, or
run the game headless, without touching it.

## Naming assets

An asset ID is the hash of its path, so every Station computes the same ID for the same name, with no lookup:

```cpp
struct AssetId
{
    std::uint64_t Value = 0;
};

constexpr AssetId Asset(std::string_view path)
{
    std::uint64_t hash = 14695981039346656037ull; // FNV-1a
    for (char c : path)
    {
        hash = (hash ^ static_cast<std::uint8_t>(c)) * 1099511628211ull;
    }
    return {hash};
}

static constexpr AssetId DoorMesh = Asset("meshes/door.mesh");
```

## The Stations

```
Gameplay Stations   -> Draws (shared write), LoadAsset requests
Frame               waits on the GPU fence, acquires the image -> FrameContext
Resources           owns meshes, textures, materials, pipelines; uploads -> ResourceView, Recorded<Upload>
ScenePass           reads Draws, ResourceView, FrameContext; records -> Recorded<Scene>
SkyPass, UIPass ... the same, each with its own Recorded<...> type
Submit              the only Station that touches the queue: submits in a fixed order, presents
```

| GPU object | Owner |
| --- | --- |
| device, queue, instance | created before the network, destroyed after it; only `Submit` uses the queue |
| swapchain, per-frame fences and semaphores | `Frame` |
| meshes, textures, materials, shared pipelines | `Resources` |
| pipelines and buffers used by one pass | that pass |
| command pools and command buffers | the Station that records into them, one per frame in flight |
| anything the CPU writes every frame (uniforms, instance data) | the Station that writes it, one copy per frame in flight |

## Why this is safe

- **Resources is the only Station that changes the resource table,** inside its own tick. Passes read it through a
  `const` view emitted after its changes, so they never see it half updated.
- **Passes write different `Recorded<...>` types,** so they don't conflict and Rail records them in parallel: that's
  multithreaded command recording with no extra code.
- **Submit reads every `Recorded<...>`,** so it runs after all of them, and it's the only user of the queue, which the
  graphics APIs require to be used from one thread at a time.
- **Frame waits on the GPU fence,** but gameplay Stations don't read `FrameContext`, so they keep running while it
  waits.

With OpenGL, mark the Stations that make GL calls `RAIL_MAIN_THREADED()`, since a GL context belongs to one thread.

## Things to get right

- **Resources outlive their last use on the GPU.** Keep a deletion queue: when something is removed, destroy it only
  after the GPU has finished the frames that might still use it.
- **Don't wait on the disk inside a tick.** Load and decode files on your own thread; `Resources` uploads the finished
  results each tick.
- **Finish what you start in the same Station when you can.** If one Station acquires a swapchain image and another
  presents it, a failure in the second leaves the first waiting. Reset fences right before you submit, use timeouts,
  and let `Submit` record the image layout transitions so a missing pass gives an empty frame, not a hang.
- **Record one big pass on several threads** with the [chunk index](../guides/parallel-loops.md#the-chunk-index) of
  `ParallelObserve`: give each chunk its own command buffer or encoder.

## Special objects

Ordinary objects are a mesh, a material and a transform in a `DrawItem`, and a material picks the shader. Something
drawn in a genuinely different way (water, sky, particles, UI) gets its own event type and its own pass Station:

| What | Event | Drawn by |
| --- | --- | --- |
| ordinary meshes | `Draws` | ScenePass, ShadowPass |
| water | `WaterSurface` | WaterPass |
| sky | `Environment` | SkyPass |
| UI | `UiDraws` | UIPass |

Adding a new kind of drawing adds a type and a pass; nothing that exists changes.
