# AntiStuck

Add one component to an AI character that walks with ordinary Unreal pathfinding. When it gets stuck on
a wall, a railing, a stair edge, a ledge or other characters, it notices within about a second, works out
why, and frees itself. What helped is remembered per place and shared, so the next character that gets
stuck there acts after 0.3 s and does the right thing first. Every place is written to a file, so that
the map can be repaired.

## Use it

Add **Anti Stuck** to the character, in C++ or in the Blueprint's Components panel. Nothing else has to
change: `MoveToActor`, `AI MoveTo`, behavior trees and StateTree go on as before.

```cpp
// Constructor of the zombie character. #include "AntiStuckComponent.h", and add "AntiStuck" to the
// game module's dependencies.
AntiStuck = CreateDefaultSubobject<UAntiStuckComponent>(TEXT("AntiStuck"));
```

Call `SetPaused(true)` while the game itself holds or moves the character with path following still
running (a grab, a scripted climb), and when a corpse keeps its movement component. Not needed for
attacks after arriving, root motion montages, smart links, falling, swimming, flying, or a maximum speed
of 0: these are recognized.

Optional: when nothing helps, respawn it instead of waiting.

```cpp
AntiStuck->OnGaveUp.AddDynamic(this, &AZombie::HandleGaveUp);
// UFUNCTION() void HandleGaveUp(UAntiStuckComponent* Component, EAntiStuckCause Cause, EAntiStuckAction Action);
```

## Repair the map

The server writes `Saved/AntiStuck/<Map>.json` every ten seconds when something changed, and when the
world ends; not in shipping builds. An empty `spots` list means that nobody got stuck. The worst place
comes first:

```json
{"location": [1500, -20, 0], "cause": "LowObstacle", "heading_degrees": 90, "times_stuck": 12,
 "times_freed": 12, "times_given_up": 0, "first_seen_s": 60, "last_seen_s": 412.5,
 "obstacle_height_cm": 95, "character_step_height_cm": 45, "obstacle": "SM_Railing_4",
 "actions": {"SteerClear": {"tried": 12, "worked": 12}},
 "advice": "The path crosses a low obstacle. Make it affect navigation, or place a nav link over it."}
```

Fix the map there rather than relying on recovery: each time still costs the character a moment.
`UAntiStuckSubsystem::WriteReport()` writes at once and returns the path.

## What it does

| Cause | First choices |
|---|---|
| `WallCorner` | slide to the opening beside the corner |
| `LowObstacle` (railing, low wall) | walk around it, hop over it |
| `StepTooHigh` | raise the step height for a moment, walk around, hop |
| `Wall`, `NarrowGap`, `Unexplained` | walk around, detour by another route |
| `CrowdJam` | the one with the shortest way left passes through the others |
| `TargetAbove`, `TargetBelow` | detour; walk off or hop down |
| `OffNavmesh`, `Embedded`, `Orbiting` | walk back; back out; go straight to the path point at 40 % speed |
| `GoalUnreachable` | nothing: it waits, and raises `OnGaveUp` |

Each action has a time limit and counts only if the character really got past the place. Otherwise the
next one follows, including backing off to come from another angle. When it keeps being sent back to the
same place, it stops trying the same things. The last action is relocation to a place further along, only
while no player is near or can see either place. After giving up it waits 5 s, then
longer each time, up to 60 s. A queue, a slow walk along a wall, a knockback and a moving platform are not
mistaken for being stuck.

## Settings

| Property | Default | |
|---|---|---|
| `ConfirmTime` | 1 s | time without progress before it acts |
| `MaxAssistedStep` | 65 cm | highest ledge to step onto; 0 = never |
| `MaxHopHeight` | 110 cm | highest obstacle to hop; 0 = never |
| `MaxLocalWalk` | 450 cm | longest way around that it finds without the navmesh |
| `MaxDrop` | 150 cm | deepest drop it may walk off |
| `bMaySqueeze` | true | pass through other AI characters in a jam |
| `bMayRelocate` | true | allow relocation |
| `RelocatePlayerDistance` | 800 cm | never relocate closer to a player |
| `bReturnToNavmesh` | true | walk back after 3 s idle off the navmesh, if it followed a path before |

They are read at BeginPlay. Set `MaxHopHeight` to 0 if low walls are meant to keep the character out.

## Multiplayer

Server only. Nothing is replicated and clients ask for nothing: they see the result through normal
character movement. On clients the component does not tick, and its events and getters stay silent.

## Is it working?

- Log category `LogAntiStuck`: `BP_Zombie_C_3 at ...: stuck, cause LowObstacle, action None`, then
  `acts`, then `free` or `gave up`.
- Events `OnStuck`, `OnRecoveryStarted`, `OnFreed`, `OnGaveUp`; `GetMotion()` for what it sees now.
- `python3 reuse.py core-test AntiStuck` prints arrivals with and without help. `Reuse.AntiStuck.*` are
  the tests inside Unreal.

A character that is doing well costs one check every 0.1 s without any trace. Traces begin when it slows
down; at most two characters per frame may search for a way, with up to a few hundred traces each.

## Limits

- Only `ACharacter` with `UCharacterMovementComponent`, upright, gravity along -Z.
- Not for characters whose walking itself is root motion: they are left alone.
- Characters moved with `AddMovementInput` are helped too, but without knowledge of their goal there are
  no detours. Player-controlled characters are never touched.
- Hop plays no animation. Use `OnRecoveryStarted` with `EAntiStuckAction::Hop`.
- Line of sight for relocation uses the Visibility channel. Glass that blocks this channel hides.
- What was learned lasts as long as the world, and is not read back from the file.
