# Structuring a game

This page lays out a small game, a player, doors, enemies and items you can pick up, to show how the
[patterns](patterns.md) fit together. Rail isn't an entity-component system: an entity is just an ID, and each Station
owns one part of what an entity is.

## Who owns what

| Station | Owns | Others see it through |
| --- | --- | --- |
| `Window` (main thread) | the OS window, input | `InputState`, `WindowSize` events |
| `Physics` | every body: position, shape, velocity | `PhysicsView` (positions, raycasts), `Contact` events |
| `Interaction` | nothing | `Interacted` events |
| `Player` | health, the player's ID | `PlayerState` event |
| `Enemies` | health and AI state of each enemy | `EnemyKilled` events |
| `Doors` | open, closed, locked, which key | `DoorOpened` events |
| `Items` | items lying in the world and their kind | `ItemPickedUp` events |
| `Inventory` | what the player carries | `InventoryView` |
| render Stations | GPU resources and command buffers | nothing; they only read |

Position lives in Physics for everything. `Doors` owns what makes a door a door, not where it is.

## The order of a tick

Physics runs first and steps with last tick's movement requests, so everything after it sees fresh positions and can
raycast:

```
Window          -> InputState
Physics         applies CreateBody / MoveIntent / EntityDestroyed from last tick, steps -> PhysicsView, Contact
Interaction     raycasts from the player -> Interacted
Player          reads input and PhysicsView -> MoveIntent (deferred)
Enemies         raycasts for line of sight -> MoveIntent (deferred), Damage
Items           reacts to Interacted -> ItemPickedUp, EntityDestroyed (deferred)
Inventory       reacts to ItemPickedUp -> InventoryView
Doors           reacts to Interacted, checks InventoryView -> DoorOpened, SetBodyEnabled (deferred)
render Stations draw what everyone described
```

Requests to Physics are deferred because Physics runs earlier in the tick. Movement is one tick behind input, which is
how most engines work anyway.

## Creating things

Any Station can make an ID with an atomic counter, so creation needs no round trip:

```cpp
EntityId id = NewEntityId();
m_Doors[id] = Door{.Key = spawn.Key};
m_CreateBody.Emit({.Id = id, .Shape = Box{1, 2, 0.2f}, .Position = spawn.Position, .Static = true});
```

Things that load at runtime arrive as requests: a `Level` Station reads the level file on a background thread, then
emits `SpawnDoor`, `SpawnEnemy` and `SpawnItem`, and each owner adds its own. Unloading is the same in reverse: `Level`
emits `UnloadArea{3}`, and each owner removes what belongs to area 3.

## Interacting with a door

The player presses E while looking at a locked door, carrying the key:

1. `Window` emits `InputState{Use = true}`.
2. `Physics` steps and emits `PhysicsView`.
3. `Interaction` raycasts from the player's eye, hits ID 7, and emits `Interacted{player, 7}`.
4. `Items` has no ID 7, so it ignores the event.
5. `Inventory` emits its view, which contains the key.
6. `Doors` owns ID 7. The key is in the inventory, so it opens the door, emits `DoorOpened{7}`, and defers
   `SetBodyEnabled{7, false}`.
7. Next tick, `Physics` disables the door's body, and the player walks through.

No Station touched another's data, and Interaction never knew what a door was.

## Destroying things

Whoever decides something is gone removes it from its own data and emits `EntityDestroyed{id}`. Physics drops the body,
and any Station that held the ID (an AI's target, a highlight) forgets it.

## Drawing

Gameplay Stations describe what to draw with plain data, and never touch the graphics API:

```cpp
struct DrawItem
{
    AssetId Mesh;        // a name, such as Asset("meshes/door.mesh")
    AssetId Material;
    glm::mat4 Transform;
};

struct Draws
{
    std::vector<DrawItem> Items;
};

// in Doors, Enemies, Items ...
RAIL_WRITE_SHARED(m_Draws, Draws);
```

The render Stations read every `Draws` and turn them into GPU work. See
[Rendering with any graphics API](rendering.md).

## Pausing

To pause gameplay but keep the menu and rendering running, deactivate the gameplay Stations and activate them again
later. Rendering keeps drawing their last state.
