# HordeNav

Moves hundreds of zombies to several players at once. All of them share one route calculation per
player, so the cost of finding ways hardly depends on how many there are. They take corners and
railings with room to spare, spread over the staircases and doors that lead to a player, pass doorways
without jamming, surround their target instead of stacking, and gather below a player who climbs on
something.

It reads the navigation mesh the level already has and moves characters through their own movement
component.

Not yet run in Unreal: see `python reuse.py list`.

## Use it

1. The level has a **Nav Mesh Bounds Volume** and a built navigation mesh (press `P` in the editor).
2. Add **Horde Nav Agent** to the zombie character, in C++ or in the Blueprint's Components panel.
3. The zombie has an AI controller: `Auto Possess AI` = `Placed in World or Spawned`. The default leaves
   spawned characters without one, and characters do not walk without a controller.
4. Take away whatever moved it before. See the next section.

That is all: it now chases every player. Players are found by themselves, also when they join late or
respawn.

```cpp
// Constructor of the zombie character.
HordeNav = CreateDefaultSubobject<UHordeNavAgentComponent>(TEXT("HordeNav"));
AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;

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
   Keep the AI controller: perception, attacks and focus still work. A `Move To` that begins while the horde
   steers the zombie is stopped, with the warning `was also moved by its AI controller`. A behavior tree
   that keeps trying would fight the horde, so take the task out of it.
3. Turn off other avoidance: `Use RVO Avoidance` on the movement component, and use `AIController`
   as the parent instead of `DetourCrowdAIController`.
4. Turn on `Orient Rotation to Movement` on the movement component, and turn off `Use Controller Rotation Yaw`
   on the character. With a focus set on the controller it would walk sideways otherwise. Next to its target the
   agent turns the zombie by itself (`bFaceTarget`).
5. Where code waited for the move to finish (`OnMoveCompleted`, `On Success`) or compared distances, use
   `OnReachChanged` or `GetState() == EHordeNavState::InReach`.
6. Where code chose a target, use `GetTarget()`. To choose it yourself call `ChaseOnly(Player)`.
7. Call `SetHeld(true)` while the zombie must not walk (attack, stun, climbing out of the ground) and
   `SetHeld(false)` after. Others go round it.
8. When it dies, or returns to a pool, call `SetInHorde(false)` before anything else you do to its movement
   or collision. When it comes back, `SetInHorde(true)`. Destroying it needs nothing.
9. Remove code that frees stuck zombies by teleporting or jumping, or wrap it, see the next section.

Speed is the movement component's own: set `Max Walk Speed` as before, any time.

**Capsule:** the navigation mesh is made for one radius (`Agent Radius`, 35 cm by default). Capsules with up to
10 cm more, such as the 42 cm of Unreal's template character, use every way of the mesh. Larger ones take only ways
that are wide enough for them. The log mentions it once for each kind of zombie.

## When something else moves the zombie

The horde leaves a character alone while it is held, has no target or no route, or is controlled by a player.
`Move To`, root motion and so on then work, for instance to wander.

To move it for a moment although it has a target, such as a lunge or to free it from furniture:
`SetMovedByOthers(true)`, and `false` afterwards. It keeps its target and others go round it.

`GetWantedMove(Velocity, Next, Remaining)` says what the horde wants of a character now. True and yet not
moving means that it is caught on something the navigation mesh does not know. False means that it is where it should be
or waits for others; with a negative `Remaining`, that there is no way. **AntiStuck** on the same
character finds these two functions by itself and frees it. No setup is needed.

## Doors, windows, ledges

**Door or barricade:** add **Horde Nav Door** to the frame, not to the part that swings. Size its box to
fill the opening. On the server call `SetOpen(false)` and `SetOpen(true)` whenever the door does. Zombies
on their way turn round at once and take the next best way, or wait if there is none.
For a barricade that zombies break, leave it open and set `ExtraDistance` to how far they would rather
walk instead.
If the door was closed when the navigation mesh was built, there is a hole in it. The door component
bridges that: zombies walk straight through once it is open. The mesh need not be dynamic.

**Window, vault or drop:** add **Horde Nav Link**. The component marks one end, `End` the other; both on
walkable floor. `MaxUsers`, `Seconds`, `bTwoWay` and `SetOpen` do what they say. For boards: start with
`bOpen` off, or with a large `ExtraDistance`.

Both may be spawned, stream in with a level, be destroyed, or be moved. After a move they count where they rest,
within a second.

The character is carried along an arc, with its movement mode set to None. Play the animation from the agent's
`OnCrossingStarted`, which arrives on the server and on every client and tells kind, both ends and duration:

Blueprint: agent component > `On Crossing Started` > `Switch on Kind` > `Play Montage`.

- Nobody is pushed: during a crossing the capsule ignores other pawns, and afterwards until it touches nobody.
- A zombie lands beside a player who stands at the other end. If there is no room for that, it waits, and is
  `InReach` when the player is close enough to be hit through the window.
- If the game changes its movement mode in the middle (knocked away, possessed), the crossing ends there. The
  same with `SetInHorde(false)`. `LaunchCharacter` does nothing during a crossing: set the mode to `Falling` first.
- To move the character yourself, for instance with root motion, turn off `bMoveDuringCrossing` on the agent
  and call `FinishCrossing` on the server when done.

Point links of existing **Nav Link Proxies** are used too: as drops when they lead down more than a
metre, else as vaults. Smart links are not.

## Players on cars, crates and roofs

A target is `InReach` when it is next to the zombie and at most `ReachHeight` (150 cm) higher or lower. Jumping does
not change that. Zombies stand all round a crate and can attack.

Higher up, where no way leads, or in the middle of something wider than about 180 cm, they come as near as they can and
their state is `OutOfReach`. End that:

```cpp
// Server, once a second for each player.
if (UHordeNavSubsystem::Get(this)->GetSecondsOutOfReach(Player->GetPawn()) > 6) { /* throw something, let one jump, hurt the player */ }
```

It is 0 as soon as one zombie reaches the player. Zombies prefer players they can reach. If the roof has a way up,
give it a **Horde Nav Link** and they use that.

## Players who are down, decoys

```cpp
UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);      // server
Horde->SetTargetEnabled(Player, false);                         // downed; true when revived
Horde->AddTarget(MonkeyBomb, 3000);                             // seems 30 m closer than it is
Horde->RemoveTarget(MonkeyBomb);                                // destroying it is enough
```

Blueprint: `Get HordeNavSubsystem` and the same functions.

Let pawns pass a downed player: `GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore)`, on clients
too. Zombies then walk over them. A body that stays solid is an obstacle, and in a doorway it holds up everyone.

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
| `SurroundDistance`, `PlaceSpacing` | 110 cm, 85 cm | First ring of places, and distance between places. Keep the first within attack range. Targets wider than 35 cm get a wider ring |
| `ReachHeight` | 150 cm | How much higher or lower a target may stand and still be in reach |
| `CellSize` | 50 cm | Resolution. Half the size is four times the work |
| `ReadMsPerTick` | 2 ms | Time for reading a changed navigation mesh |
| `CrossingTimeout` | 30 s | An unfinished crossing is given up |

## Multiplayer

The server owns everything: routes, targets, doors, links, movement. Clients run nothing and may ask
for nothing; a player opens a door through the game's own Server RPC, and the server calls `SetOpen`.
Clients see zombies through the character's normal movement replication. During a crossing they get its
position as often as the character is replicated and Character Movement smooths it, so the animation covers what
is left. `OnCrossingStarted`, `OnCrossingFinished` and the ignored collision come from replicated properties, so
late joiners see crossings under way.
All other functions, `GetState`, `GetTarget` and `OnReachChanged` work on the server only.

## Is it working?

- `Reuse.HordeNav.Debug 1` in the console of the server or listen host draws a line from each zombie to
  where it is heading. Yellow: on its way. Green: next to its target. Orange: as near as it can get. Purple:
  crossing. Red: no route.
  `2` also draws the cells near the first target: blue where walking is free, red where zombies queue,
  orange where a door is closed. The cells must cover stairs and go through doorways.
- The log category `LogHordeNav` says `Surface read: N cells, A square metres in P parts` shortly after play
  begins. Many parts in one building means that doors are missing.
- What was read is checked: shapes, neighbours, and whether the navigation system agrees about it and about where
  players and zombies stand. If not, the log has an error and the mesh is sampled on a grid instead, which
  is coarser. `GetStats().bSampled` is true then.
- The log also names doors that connect nothing, zombies without a controller, and why a zombie has had no
  route for 5 seconds.
- `GetStats()` returns cells, agents, agents without a route or out of reach, targets and milliseconds per tick.
- `IsConnected()` on a door or link is false when it is not close to walkable floor on both sides.

If zombies are red, the navigation mesh does not lead to the player: look at it with `P`, or run MapDoctor.

## How it scales

Measured by the core tests on one core of a busy cloud server, without Unreal, in a two-storey house of 6500
cells with four running players. The movement component costs extra, and far more than this.

| Zombies | Median tick |
|---|---|
| 75 | 0.9 ms |
| 150 | 1.0 ms |
| 300 | 1.3 ms |
| 600 | 2.2 ms |

A crowd of zombies 70 cm wide passes a doorway of 90 to 110 cm at about 2.5 a second, 120 cm at 2.8, 80 cm at 2.1,
and 180 cm at 3.8. Below 80 cm they get through with pauses of some seconds.

Lowered tick rates of the movement component, as **CrowdBudget** sets them, are taken into account: tested down to
5 moves a second. Narrow doors then take longer.

## Limits

- One navigation mesh, the default one. Flyers do not work.
- Navigation areas count as walkable or not. Their costs and query filters are ignored.
- Zombies know walls from the navigation mesh. Something solid that does not affect navigation can block
  them: AntiStuck frees them, MapDoctor finds such places.
- Steps and slopes must suit the character, not only the navigation mesh: `Max Step Height` of the movement component
  at least `Agent Max Step Height` of the mesh. MapDoctor compares them.
- Pieces of navigation mesh smaller than half a metre square that connect to nothing are ignored. A zombie on
  a larger one, such as a roof, stays there with `NoRoute`: teleport or remove it.
- With the default settings the navigation mesh often leaves out doorways below about 110 cm: check with `P`. A smaller
  `Cell Size` of the RecastNavMesh, or a Horde Nav Door in the frame, helps.
- A player in a dead end too narrow to surround is attacked by whoever is in front; the rest queue.
- `InReach` knows walls only from the navigation mesh, so trace before you deal damage.
- A door or link on something that keeps moving, such as a running lift, counts where it last stopped.
- Pawns need a movement component that obeys `RequestDirectMove`, as Character Movement does. Mover does not.
- A procedural world without a navigation mesh can pass its floor to `SetSurface` in C++.
