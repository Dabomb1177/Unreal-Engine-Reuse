# CrowdBudget

Keeps the frame rate steady with hundreds of characters. Animation, AI, movement, network updates, shadows
and mesh detail each get a budget in milliseconds. Every frame the budgets go to the characters where players
would notice the difference, costs are measured while playing, and nobody waits longer than a fixed limit.

Not yet run in Unreal: see `python reuse.py list`.

## Use it

Blueprint: add the component **Crowd Budget** to the zombie or enemy Blueprint. That is all.

C++ (add `"CrowdBudget"` to the module's dependencies):

```cpp
#include "CrowdBudgetComponent.h"

AZombie::AZombie()
{
	Budget = CreateDefaultSubobject<UCrowdBudgetComponent>(TEXT("Budget"));
}
```

It finds the skeletal meshes, the movement component, the AI controller, its behavior tree or state tree and
its path following by itself. Remove other systems that change the same things (Significance Manager,
Animation Budget Allocator), or exclude their channel.

Optional, on the component:

| | |
|---|---|
| `Importance` = 1 | 2 for a boss: worth twice as much |
| `CostWeight` = 1 | 2 for a character that costs twice as much |
| `bGameplayCritical` = false | Turn on while gameplay depends on it, e.g. while it holds a player |
| `ExcludedChannels` | Channels to leave alone |
| `NotifyCombat(Seconds)` | Call it when an attack starts without a montage. Damage (server) and montages do it by themselves |
| `SetChannelOverride`, `ClearChannelOverride` | Fix a level, e.g. for a cutscene. Lost when released |
| `RequestUpdate(Channel)` | Next in line, e.g. AI after hearing a shot |
| `SetManaged(false)` | Gives everything back as it was found |
| `OnLevelChanged` | A level changed on this machine |
| `OnUpdate` | Do the work of a custom channel here, with the given `DeltaSeconds` |

## Channels

| Channel | Runs on | Levels, best first | Budget |
|---|---|---|---|
| Animation | machines that draw | every frame, 30 and 15 per second blended, 0.15 s, 0.4 s | 3 ms |
| AI | server | every frame, 0.05, 0.15, 0.5 s | 2 ms |
| Movement | server | every frame, 0.05, 0.1 s | 4 ms |
| Network | server | the actor's own rate, at most 15, 7, 2.5 per second | 2 ms |
| Cosmetic | machines that draw | all, no shadow, coarsest mesh | 2.5 ms |
| Custom1 to 3 | everywhere | yours | yours |

- In melee range (300 cm) of any player, in combat or while critical: full rate, AI at least every 0.05 s.
- No character waits longer than 1.25 times the interval of its level, or 0.1 s if that is longer.
- AI and movement run one by one under a clock and stop when the budget is used up. Only updates that may
  not wait any longer go over it. If those alone exceed the budget, the summary says `BUDGET TOO SMALL`.
- Network and Cosmetic costs cannot be measured per character. The configured `UpdateMs` is used.

## Settings

Project Settings > Game > Crowd Budget, or in `Config/DefaultGame.ini`:

```ini
[/Script/CrowdBudget.CrowdBudgetSettings]
TargetMs=10
AI=(BudgetMs=1.5)
Movement=(BudgetMs=3)
```

- `TargetMs` = 10 (phones 20): time per frame in which all actors of the world should be updated. When
  everything else in the frame takes too much of it, all budgets shrink at once, down to `MinBudgetShare`
  = 0.25, and come back over a few seconds. 0 turns this off.
- `DedicatedServerTargetMs` = 25, `DedicatedServerBudgetScale` = 2: the same for dedicated servers.
- `MeleeRange` = 300 cm, `NearRange` = 1500 cm, `SightTestsPerFrame` = 16, `bManageShadows` = true.
- Per channel: `bEnabled`, `BudgetMs`, `UpdateMs` (first guess, desktop), `VisualShare` (1: only what is seen
  counts, 0: only closeness), `CombatLevel`, `DwellSeconds`, `Levels`.
- Phones and consoles start with other defaults. Put values for one platform in
  `Config/<Platform>/<Platform>Game.ini`.
- After changing settings while playing: `UCrowdBudgetSubsystem::ApplySettings()`.
- `CustomChannels`: up to three. The first entry is `Custom1`. With `bRunsUpdates`, do the work in `OnUpdate`.

## Multiplayer

- Nothing is replicated. Every machine decides about its own work, and clients ask for nothing.
- The server budgets AI, movement and network rate for what **all** players see and are close to. It finds
  out with line traces on the Visibility channel who is hidden behind walls.
- A client budgets only animation, shadows and mesh detail, for its own camera. Movement of characters that
  the server owns is not touched on clients.
- A listen server does both. A dedicated server has no animation and cosmetic channels.
- Characters of players: only animation and cosmetics, and never for the player's own character.
- `bGameplayCritical` and `NotifyCombat` count on the machine where they are set. For animation on clients,
  set them there too, e.g. in the RepNotify of the attack state.

## Is it working?

- `CrowdBudget.Summary` in the console logs for each channel how many characters are at each level, the
  budget, planned and measured time, and the longest wait. `CrowdBudget.Summary live` shows it on screen.
- In code: `UCrowdBudgetSubsystem::GetChannelReport(Channel)`, `GetSummary()`.
- Compare the frame with and without: set `bEnabled` to false for all channels and call `ApplySettings()`.
- Tests: `Reuse.CrowdBudget.*`.

## How it gets along with other things

- **Root motion**: animation and movement run at full rate while it plays.
- **Hits timed by a montage**: any montage counts as combat, and on the server its animation runs at full
  rate. On a dedicated server animation is not managed, so its settings decide as before. Hits timed by a
  state machine instead of a montage need `bGameplayCritical` or `ExcludedChannels` = Animation.
- **Bone hit boxes**: a pose can be up to 0.4 s old for a character that nobody sees well. If the server
  tests hits against bones of distant characters, exclude Animation there or lower the last levels.
- **Physics**: while any body of the mesh simulates, animation and movement are given back to the engine.
- **Falling, or standing on something movable**: movement at full rate.
- **Behavior trees and state trees** keep their own schedule. An event that wakes one puts it first in line.
- **Ticks**: AI and movement ticks are not registered with the engine while managed. Turning them on or off,
  and tick intervals, still work. They run at the start of the frame, before all other actors, so input
  that an `Event Tick` of the pawn adds is used one frame later.
- **Mesh tick, update frequency, shadow, forced LOD**: if the game changes these while they are managed, the
  change can be overwritten. Exclude the channel or use `SetManaged(false)` first.
- A pawn with `bUseControllerRotationYaw` turns at the rate of its movement.

## Limits

- `Event Tick` of the character itself is not managed. Move heavy work to a custom channel.
- Only `UPawnMovementComponent` (which includes Character Movement) is known, not the Mover plugin.
- Detour crowd simulation runs in one piece in its manager and is not budgeted.
- With Replication Graph or Iris the update frequency of an actor may be used differently or not at all.
- Steps of 0.1 s make characters cut corners by up to their speed times 0.1 s. The engine still splits
  them so that stairs work as usual.
- The time of animation is estimated from the whole frame, because it runs on many threads. The estimate
  needs some seconds after a sudden change.
- A character released by `SetManaged(false)` loses the time since its last update, at most one interval.
