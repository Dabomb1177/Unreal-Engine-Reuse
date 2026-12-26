# AntiStuck

Add one component to an AI character that walks by its movement component. When it gets stuck on
a wall, a railing, a stair edge, a ledge or other characters, it notices within about a second, works out
why, and frees itself. What helped is remembered per place and shared, so the next character that gets
stuck there acts after 0.3 s and does the right thing first. Every place is written to a file, so that
the map can be repaired.

## Use it

In the character's Blueprint: Components panel, **Add**, **Anti Stuck**. In C++:

```cpp
// Zombie.h: UPROPERTY(VisibleAnywhere) TObjectPtr<class UAntiStuckComponent> AntiStuck;
// Zombie.cpp, in the constructor. #include "AntiStuckComponent.h", and add "AntiStuck" to the
// dependencies in the game module's Build.cs.
AntiStuck = CreateDefaultSubobject<UAntiStuckComponent>(TEXT("AntiStuck"));
```

Nothing else has to change, however the AI asks for its moves: `AI MoveTo`, behavior trees, StateTree,
`MoveToActor` on a timer or every frame, a Detour crowd, RVO avoidance (off while it frees itself),
`AddMovementInput` straight towards the player, or HordeNav's **Horde Nav Agent** on the same character.

**A mover of your own.** Code that moves characters by itself, with `RequestDirectMove` or by setting their
velocity, tells nobody where it wants them to go. AntiStuck then warns once per class and does not help. Give
one component of the character these two functions, in C++ or Blueprint. They are found by their names:

```cpp
/** False while it is meant to stand: it waits, attacks or has nowhere to go. Velocity in cm/s, Next is the
 *  floor point it heads for, Remaining the way left in cm, negative when it answers false because it has no way. */
UFUNCTION(BlueprintPure)
bool GetWantedMove(FVector& OutVelocity, FVector& OutNext, float& OutRemaining) const;
/** While true, leave the character alone and go on answering GetWantedMove. */
UFUNCTION(BlueprintCallable)
void SetMovedByOthers(bool bOthers);
```

With `AActor* GetTarget() const` as well (`BlueprintPure`), it also finds detours and may relocate, because it
knows the goal.

**Root motion.** Many zombie packs walk by root motion, and nothing can steer them. They are left alone,
`IsMovedByRootMotion()` turns true, and the log warns once per class. To get help: in the Animation
Blueprint's Class Defaults set *Root Motion Mode* to *Root Motion from Montages Only*, turn on *Force
Root Lock* in the walk and run animations, and set *Max Walk Speed* to the speed they were made for.

**Barricades.** A character that attacks something in its way while its move request goes on looks stuck,
and would be led away. Montages up to 5 s are recognized. For anything else, stop the move, or call
`SetPaused(true)` until it is done. The same goes for a grab, a scripted climb, and a corpse that keeps
its movement component. Not needed after arriving, on smart links, or with a maximum speed of 0.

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
same place, it stops trying the same things. After giving up it waits 5 s, then longer each time, up to
60 s. A queue, a slow walk along a wall, a knockback and a moving platform are not mistaken for being stuck.

The last action is relocation to a place further along. Conditions: no player is within
`RelocatePlayerDistance` of either place or has a free line of sight to it, in whatever direction they
look; the body fits there; the navmesh connects both places; and the way between them is open above
`MaxHopHeight`, so a closed door or a wall is never passed, even when the navmesh goes through it.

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
| `RelocatePlayerDistance` | 800 cm | never relocate from or to a place closer to a player |
| `bReturnToNavmesh` | true | walk back after 3 s idle off the navmesh, if it followed a path before |

They are read at BeginPlay. Set `MaxHopHeight` to 0 if low walls or open windows are meant to keep it out.

## Multiplayer

Server only. Nothing is replicated and clients ask for nothing: they see the result through normal
character movement. On clients the component does not tick, and its events and getters stay silent.

## Is it working?

- Log category `LogAntiStuck`: `BP_Zombie_C_3 at ...: stuck, cause LowObstacle, action None`, then
  `acts`, then `free` or `gave up`.
- Events `OnStuck`, `OnRecoveryStarted`, `OnFreed`, `OnGaveUp`; `GetMotion()` for what it sees now.
- Nothing in the log although it is stuck? Look for a warning about root motion or about a mover that says
  nothing, then at `IsPaused()`. The component must be on the server's character, which must be possessed by an
  AI controller unless HordeNav or another mover steers it.
- `python3 reuse.py core-test AntiStuck` prints arrivals with and without help, in a simulation of the
  movement component. `Reuse.AntiStuck.*` are the tests inside Unreal.

A character that is doing well costs one check every 0.1 s without any trace. Traces begin when it slows
down. All characters of a world share 400 of them per frame (a path query counts as 20); a search that has
begun may exceed that by up to 250. A large horde that is stuck all at once frees itself more slowly, but
costs no more.

## Limits

- Only `ACharacter` with `UCharacterMovementComponent`, upright, gravity along -Z.
- Without path following or a mover, a goal is only known when it walks straight towards a player's pawn. Then it is
  led along the navmesh until the way is free. Otherwise there are no detours, and relocation
  only leads back to the navmesh.
- Player-controlled characters are never touched.
- Hop plays no animation. Use `OnRecoveryStarted` with `EAntiStuckAction::Hop`.
- Sight is tested with a grid of lines on the Visibility channel. Only visible, fully opaque things hide a
  character; a very thin gap between two lines is missed.
- What was learned lasts as long as the world, and is not read back from the file.
