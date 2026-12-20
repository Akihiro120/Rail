# Parallel loops

Stations that don't conflict already run at the same time. A parallel loop goes further: it splits **one Station's**
work over the thread pool, for when a single system has a lot to do (particles, bodies, AI agents).

## `RAIL_DATA`: a Station's own storage

`RAIL_DATA(name, T)` holds data that isn't an event and lasts between ticks. It works like a `std::vector` that only
its Station uses, and it isn't a port, so it never affects scheduling.

```cpp
struct Body
{
    glm::vec3 Position;
    glm::vec3 Velocity;
};

class Physics : public Rail::Station
{
    RAIL_DATA(m_Bodies, Body);

    void OnAttach() override
    {
        m_Bodies.Reserve(100'000);
        for (int i = 0; i < 100'000; ++i)
        {
            m_Bodies.Add(Body{});
        }
    }

    void OnTick(Rail::TickContext tick) override
    {
        float dt = static_cast<float>(tick.DeltaTime);
        m_Bodies.ParallelForEach(tick, 0, [dt](Body& body) { body.Position += body.Velocity * dt; });
    }
};
```

It has `Add`, `Emplace`, `Remove(index)`, `RemoveIf(predicate)`, `Clear`, `Reserve`, `Size`, `Empty`, `[]` and
range-`for`.

## The three loops

| Loop | Calls `fn` with | Over |
| --- | --- | --- |
| `m_Data.ParallelForEach(tick, chunkSize, fn)` | `T&` | every element of a `RAIL_DATA` |
| `m_In.ParallelForEach(tick, chunkSize, fn)` | `const T&` | every unhandled event of a read port |
| `m_In.ParallelForEach(tick, chunkSize, fn)` | `Rail::EventRef<T>` | every unhandled event of a modify port |

Pass the `tick` your `OnTick` received; it tells the loop which thread pool to use.

## Chunk size

The loop is split into chunks, and each chunk runs on one thread.

- **`0` lets Rail choose** (64 elements per chunk). That's a good default.
- **Cheap elements** (a few additions each) want bigger chunks, such as 4,096, so the threads spend their time on work
  rather than on picking up chunks.
- **Expensive elements** (path-finding, collision) want smaller chunks, so the work spreads evenly.
- A loop never has more than 64 chunks (`Rail::MaxChunks`); Rail makes the chunks bigger when needed.
- A loop that fits in one chunk runs straight on the calling thread, so small loops don't pay for the thread pool.

## The chunk index

Give `fn` a second parameter and it receives the chunk number. No two threads work on the same chunk at once, so you
can keep one resource per chunk and use it without locks:

```cpp
std::array<std::vector<Contact>, Rail::MaxChunks> contacts;

m_Bodies.ParallelForEach(tick, 0, [&contacts](Body& body, std::size_t chunk) {
    if (Touching(body))
    {
        contacts[chunk].push_back(Contact{&body});
    }
});

// back on the Station's thread: merge
for (auto& list : contacts)
{
    for (const Contact& contact : list) { /* ... */ }
}
```

This is how you give each thread its own command buffer when recording GPU commands in parallel.

## Rules

- **`fn` only changes the element it's given.** Anything else it writes to must be safe to share, such as an atomic or
  a per-chunk slot.
- **Don't emit inside a loop.** Collect what you need, then emit after the loop. Debug builds assert.
- **Don't add or remove elements of a `RAIL_DATA` while it's looping over itself.** Debug builds assert.
- `Handle()` inside `ParallelForEach` on a modify port hides the event from later Stations, not from the rest of the same loop.
- Loops in a [main-threaded Station](../concepts/stations.md#running-on-the-main-thread) run on the calling thread.
- If `fn` throws, the loop still finishes, and the first exception is rethrown on the Station's thread.

## When it helps

On one thread a parallel loop costs about the same as a plain `for` loop, so you lose nothing by writing it this way.
With 5 threads, 1,000,000 heavy elements ran 3.6 times faster. Very cheap elements over a lot of memory are limited by
memory bandwidth, so they speed up less. See [Performance](../reference/performance.md).
