# HordeNav

Moves hundreds of zombies to several players at once. All of them share one route calculation per
player, so the cost of finding ways hardly depends on how many there are. They take corners and
railings with room to spare, spread over the staircases and doors that lead to a player, pass doorways
without jamming and surround their target instead of stacking.

It reads the navigation mesh the level already has and moves characters through their own movement
component.

## Use it

1. The level has a **Nav Mesh Bounds Volume** and a built navigation mesh (press `P` in the editor).
2. Add **Horde Nav Agent** to the zombie character, in C++ or in the Blueprint's Components panel.
3. Take away whatever moved it before. See the next section.

That is all: it now chases every player. Players are found by themselves, also when they join late or
respawn.

```cpp
// Constructor of the zombie character.
HordeNav = CreateDefaultSubobject<UHordeNavAgentComponent>(TEXT("HordeNav"));

// BeginPlay on the server: attack when next to a player.
HordeNav->OnReachChanged.AddDynamic(this, &AZombie::HandleReach); // UFUNCTION void HandleReach(bool bInReach)
```

Blueprint: select the component, then `On Reach Changed` > `Branch` > `Attack`, where `Attack` is
`Set Held (true)` > `Play Montage` > on completed `Set Held (false)` > if `Get State` is still `In Reach`,
`Attack` again.

`#include "HordeNavAgentComponent.h"` and add `"HordeNav"` to the game module's dependencies.

## Switch an existing zombie from MoveToActor

1. Add **Horde Nav Agent** to the character.
2. Delete `MoveToActor`, `AI MoveTo` or the behavior tree's `Move To`, and the timer that repeats it.
   Keep the AI controller: characters do not move without one, and perception, attacks and focus still
   work. If something is left over, the plugin stops it and logs
   `was also moved by its AI controller`.
3. Turn off other avoidance: `Use RVO Avoidance` on the movement component, and use `AIController`
   as the parent instead of `DetourCrowdAIController`.
4. Where code waited for the move to finish or compared distances, use `OnReachChanged` or
   `GetState() == EHordeNavState::InReach`.
5. Where code chose a target, use `GetTarget()`. To choose it yourself call `ChaseOnly(Player)`.
6. Call `SetHeld(true)` while the zombie must not walk (attack, stun, climbing out of the ground) and
   `SetHeld(false)` after. Others go round it.
7. When it dies, or returns to a pool, call `SetInHorde(false)` before anything else you do to its movement.
   When it comes back, `SetInHorde(true)`. Destroying it needs nothing.

Speed is the movement component's own: set `Max Walk Speed` as before, any time. `Orient Rotation to
Movement` should be on. Its capsule should not be wider than the navigation mesh's agent radius; if it
is, the zombie uses only ways that are wide enough.

## Doors, windows, ledges

**Door or barricade:** add **Horde Nav Door** to the frame, not to the part that swings. Size its box to
fill the opening. On the server call `SetOpen(false)` and `SetOpen(true)` whenever the door does. Zombies
on their way turn round at once and take the next best way, or wait if there is none.
For a barricade that zombies break, leave it open and set `ExtraDistance` to how far they would rather
walk instead.

**Window, vault or drop:** add **Horde Nav Link**. The component marks one end, `End` the other; both on
walkable floor. `MaxUsers`, `Seconds`, `bTwoWay` and `SetOpen` do what they say. For boards: start with
`bOpen` off, or with a large `ExtraDistance`.

The character is carried along an arc. Play the animation from the agent's `OnCrossingStarted`, which
arrives on the server and on every client and tells kind, both ends and duration:

Blueprint: agent component > `On Crossing Started` > `Switch on Kind` > `Play Montage`.

To move the character yourself, for instance with root motion, turn off `bMoveDuringCrossing` on the agent
and call `FinishCrossing` on the server when done.

Point links of existing **Nav Link Proxies** are used too: as drops when they lead down more than a
metre, else as vaults. Smart links are not.

## Players who are down, decoys

```cpp
UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);      // server
Horde->SetTargetEnabled(Player, false);                         // downed; true when revived
Horde->AddTarget(MonkeyBomb, 3000);                             // seems 30 m closer than it is
Horde->RemoveTarget(MonkeyBomb);                                // destroying it is enough
```

Blueprint: `Get HordeNavSubsystem` and the same functions.

## Settings

Project Settings > Game > Horde Nav.

| Setting | Default | |
|---|---|---|
| `bTargetPlayers` | on | Players are targets without calls to `AddTarget` |
| `SwitchAdvantage`, `SwitchDelay` | 400 cm, 2 s | A zombie changes target only for one this much closer, and not more often |
| `Sharing` | 500 cm | How much further away a player with the average number of pursuers seems. 0: always the nearest player |
| `Congestion` | 1 | How strongly queues send zombies another way. 0: always the shortest way |
| `RouteWorkPerTick` | 6000 cells | Upper limit of route work per tick, about 0.1 ms per 1000 |
| `bSharedField` | off | One calculation to the nearest player instead of one per player. For more than about 8 targets. `ChaseOnly` and `Sharing` then do nothing |
| `bUseNavLinkProxies` | on | |
| `WallMargin`, `LaneSpread` | 8 cm, 150 cm | Space to walls, and how far to the side of the best line zombies spread |
| `EngageDistance` | 700 cm | In plain view and this close, a zombie takes a place around its target |
| `SurroundDistance`, `PlaceSpacing` | 110 cm, 85 cm | First ring of places, and distance between places. Keep the first within attack range |
| `CellSize` | 50 cm | Resolution. Half the size is four times the work |
| `ReadMsPerTick` | 2 ms | Time for reading a changed navigation mesh |
| `CrossingTimeout` | 30 s | An unfinished crossing is given up |

## Multiplayer

The server owns everything: routes, targets, doors, links, movement. Clients run nothing and may ask
for nothing; a player opens a door through the game's own Server RPC, and the server calls `SetOpen`.
Clients see zombies through the character's normal movement replication, and get `OnCrossingStarted` and
`OnCrossingFinished` from a replicated property, so late joiners see crossings under way.
`GetState`, `GetTarget` and `OnReachChanged` work on the server only.

## Is it working?

- `Reuse.HordeNav.Debug 1` in the console of the server or listen host draws a line from each zombie to
  where it is heading. Yellow: on its way. Green: next to its target. Purple: crossing. Red: no route.
  `2` also draws the cells near the first target: blue where walking is free, red where zombies queue,
  orange where a door is closed. The cells must cover stairs and go through doorways.
- The log category `LogHordeNav` says `Surface read: N cells` shortly after play begins.
- `GetStats()` returns cells, agents, agents without a route, targets and milliseconds per tick.
- `IsConnected()` on a door or link is false when it is not close to walkable floor on both sides.

If zombies are red, the navigation mesh does not lead to the player: look at it with `P`. The reading of
a real navigation mesh is not covered by an automation test, so check a new map this way once.

## How it scales

Measured by the core tests on one core of a cloud server, without Unreal, in a two-storey house of 6500
cells with four running players. The movement component costs extra, and far more than this.

| Zombies | Median tick |
|---|---|
| 75 | 0.6 ms |
| 150 | 0.7 ms |
| 300 | 1.0 ms |
| 600 | 1.6 ms |

## Limits

- One navigation mesh, the default one. Zombies wider than its agent radius work, flyers do not.
- Navigation areas count as walkable or not. Their costs and query filters are ignored.
- Zombies know walls from the navigation mesh. Something solid that does not affect navigation can block
  them.
- Pieces of navigation mesh smaller than half a metre square that connect to nothing are ignored. A zombie on
  a larger one, such as a roof, stays there with `NoRoute`: teleport or remove it.
- Leave passages at least 1 m wide for zombies 70 cm wide. In narrower ones a crowd can wedge itself for some
  seconds: some zombies then step back, and in the end push. In the simulations everyone got through.
- A player in a dead end too narrow to surround is attacked by whoever is in front; the rest queue.
- `InReach` looks at horizontal distance and walls, not at height: a player on a crate is in reach.
- With navigation data other than Recast the surface is sampled on a grid, which misses passages narrower
  than a cell.
- Doors and links are placed once, when play begins. They cannot sit on something that moves.
- Pawns need a movement component that obeys `RequestDirectMove`, as Character Movement does. Mover does not.
- A procedural world without a navigation mesh can pass its floor to `SetSurface` in C++.
