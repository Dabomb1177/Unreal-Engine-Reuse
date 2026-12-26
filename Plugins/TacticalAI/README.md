# TacticalAI

Add one component to an AI character with an AI controller. It then sees, hears, plans, takes cover, flanks,
suppresses, falls back and fights together with its squad, on any map with a navmesh and without markers placed by
hand. It knows only what it saw, heard or was told. The component walks and turns the character; your game carries out
the shots and blows. Meant for bosses, special enemies and human enemies, up to about fifty at a time, not for a horde.

**Three things to know first:**

1. **Your game has to answer `OnOrder`.** The component moves the character; shooting, striking, reloading, throwing and
   reviving are yours. If nothing is bound, or `FinishAction` never comes, the log says so as an error, once per agent.
2. **Death.** An agent counts as dead when its actor is destroyed, when its controller is gone (`UnPossess`, or
   `DetachFromControllerPendingDestroy`), or when `Status.Health` is 0. If your dead keep their controller, as ragdolls
   often do, call `Leave(true)`, or the corpse goes on walking and giving orders. A warning in the log says when an agent
   took more damage than `HealthPoints` and still fights in full health.
3. **One side per world.** All agents are allies and fight targets: the players, and what you name with `AddTarget`. They
   cannot fight each other, and `AddTarget` refuses an agent.

## Use it

In the character's Blueprint: Components panel, **Add**, **Tactical AI**. Set *Preset*: `Soldier` (gun), `Brute` (melee,
fearless, comes straight) or `Stalker` (melee, fast, comes from the side). Bind **On Order** and switch on
*Order > Verb*. In C++:

```cpp
// Boss.h: UPROPERTY(VisibleAnywhere) TObjectPtr<class UTacticalAIComponent> Tactics;
//         UFUNCTION() void HandleOrder(UTacticalAIComponent* Component, const FTacticalOrder& Order);
//         int32 LastSerial = -1;
// Boss.cpp. #include "TacticalAIComponent.h", and add "TacticalAI" to the dependencies in the game module's Build.cs.
ABoss::ABoss()
{
	Tactics = CreateDefaultSubobject<UTacticalAIComponent>(TEXT("Tactics"));
	Tactics->Preset = ETacticalPreset::Brute;
}
void ABoss::BeginPlay()
{
	Super::BeginPlay();
	Tactics->OnOrder.AddDynamic(this, &ABoss::HandleOrder);
}
void ABoss::HandleOrder(UTacticalAIComponent* Component, const FTacticalOrder& Order)
{
	SetFiring(Order.bMayFire); // yours, for agents with guns: shoot until the next call says otherwise
	if (Order.Serial != LastSerial && Order.Verb == ETacticalVerb::Melee)
	{
		LastSerial = Order.Serial;
		PlayStrike(); // yours. When the blow is over: Tactics->FinishAction(LastSerial, true);
	}
}
```

`OnOrder` runs on the server whenever something about the order changes. A new `Serial` means a new action.

| Verb | The game does | then |
|---|---|---|
| `Fire`, `Suppress` | nothing special: shoot while `bMayFire` is true, whatever the verb | nothing |
| `Melee` | strikes `Target` | `FinishAction` |
| `Reload` | reloads | `Status.Ammo = 1`, `FinishAction` |
| `Throw` | throws a grenade at `AimAt` | `Status.Throwables -= 1`, `FinishAction` |
| `Revive` | helps `Ally` up | the ally's `Status.bDowned = false`, `FinishAction` |
| `Custom` | whatever your own action `Order.Action` means | `FinishAction` |

- Aim at `GetOrder().AimAt`, read at the moment of the shot. It is where the agent believes the target to be, so it also
  works for suppressing somebody out of sight. With `bAimToHit` false, miss on purpose: others are hitting already.
- `FinishAction(Serial, false)` when it was not possible; the agent plans something else. Without an answer the action
  counts as failed after a few seconds.
- For characters from a pool, call `Join()` when they return, and also when an agent got its controller back.
- Set `Status.Ammo` (0 to 1) while shooting, or the agent never reloads. Set `Status.Health` if it should fall back.

Tell it about the players, on the server, through `UTacticalAISubsystem::Get(World)`:

```cpp
Subsystem->ReportShot(PlayerPawn, MuzzleLocation, HitLocation); // once for each shot: heard by all, frightens those close by
Subsystem->RemoveTarget(PlayerPawn, true);  // dead or downed. Without it they go on attacking the body
Subsystem->AddTarget(PlayerPawn);           // revived. New pawns of players are targets by themselves
Subsystem->SetTargetHidden(PlayerPawn, true); // cloaked or in disguise, until you say false
```

Found without your help: pawns of players, their steps (louder when faster), damage through `Apply Damage`, walls on the
Visibility channel, the navmesh and its changes. Spectators are no targets, a player whose pawn is gone is dead, and an
actor hidden with *Set Actor Hidden In Game* is cloaked. `Make Noise` calls are heard only with `bHearMakeNoise`, see
below. When a door opens or a barricade breaks, agents look and walk through at once, but go on planning with the old
cover there for up to some minutes. `Subsystem->MarkChanged(Location, 200.f)` has them think again within a quarter of a
second.

To aim while walking sideways, turn off *Orient Rotation to Movement* and turn on *Use Controller Desired Rotation* in the
movement component. To duck, turn on *Can Crouch*.

## Into an AI controller or behavior tree you already have

Nothing has to be rewritten. The component needs an `AAIController`, of any class, and uses its `Move To`, focus and
`BrainComponent`.

- **Behavior tree for peace, tactics for the fight** (the default). While `Order.bActive`, the tree is stopped and the
  component moves the character. Afterwards the tree starts again from its root. Patrols, idling and conversations stay
  where they are.
- **The tree stays in charge.** Turn off `bPauseBehaviorTree` and `bMoveCharacter`. In a service or task, on the server,
  read `GetOrder()`: write `bActive`, `Target`, `Destination` (while `bMove`), `bCrouch`, `AimAt` (also the focus), `bMayFire`
  and `Verb` to the blackboard and let your own tasks do it. Move with an acceptance radius of at most 30 cm, or agents
  never step out of their cover. When a blow, reload or the like is over, call `FinishAction(Order.Serial, bSuccess)`.
  Binding `OnOrder` is then not necessary.
- **AI Perception, State Trees and your own senses** can stay. What they find goes in with
  `TellAbout(Target, Location, Error)`, which does not look through walls for you: it believes what it is told.

## The component

| Property | Default | |
|---|---|---|
| `Preset`, `Archetype` | Soldier, none | the kind of enemy. An `Archetype` asset replaces the preset |
| `Squad` | 0 | same number: fight together. -1: alone |
| `bAutoJoin` | true | joins at BeginPlay |
| `bMoveCharacter` | true | false: follow `Order.bMove`, `Destination` and `bCrouch` yourself |
| `bPauseBehaviorTree` | true | stops the behavior tree while `Order.bActive`, restarts it afterwards |
| `HealthPoints` | 100 | damage that kills a healthy agent, so that it knows how bad a hit is. Set it for bosses; it kills nobody |

Functions beside those above: `TellAbout` (an alarm tells an agent where a target is), `SetFact` (see below), `ReportHit`
(only for games without `Apply Damage`).

**With AntiStuck and RoundDirector** there is nothing to connect: they find `GetWantedMove` and `SetMovedByOthers` by their
names, as any code of yours can. An agent that holds a position, waits or acts is not taken for stuck, and one that is being
freed keeps its plan. RoundDirector still replaces one that nobody fights: after three minutes in one place, or after one
minute far from all players without coming closer. So give soldiers in a round a `HintEvery`. AntiStuck steers agents past
what is in their way or lets them hop over it, but looks for no detour and does not relocate them, because they do not say
where their way ends. After three seconds without getting closer they choose another place or way themselves.

## Project Settings > Game > Tactical AI

| Setting | Default | |
|---|---|---|
| `ShootersPerTarget`, `StrikersPerTarget` | 2, 2 | how many may really hit one target at a time; 0 = no limit. The main dial for difficulty |
| `bPlayersAreTargets` | true | false: only what `AddTarget` names |
| `SightChannel` | Visibility | what blocks it blocks sight and bullets. Pawns, physics bodies and what agents and targets carry are ignored |
| `bAdapt`, `AdaptationStrength` | true, 0.6 | shifts tactics slowly to how each player fights: far or close, camping, rushing, flanking, favourite passages |
| `StepNoise` | 2.5 | cm that steps carry for each cm/s of speed |
| `bHearMakeNoise` | false | hears `Make Noise` calls of targets as well. Replaces the engine's one handler for them in the whole process (all PIE worlds) until it ends; AI Perception and Pawn Sensing still get them, another plugin that does the same does not |
| `MakeNoiseRange` | 3000 cm | for `Make Noise` without a range |
| `StepInterval` | 0.05 s | |
| `DecisionsPerStep` | 8 | how many agents may think in one step; the others wait for the next |
| `SightTracesPerStep`, `MapTracesPerStep` | 60, 80 | line traces for the whole world |
| `NavQueriesPerStep` | 150 | navmesh queries; four times as many while there is new ground |
| `MapRadius`, `MapSpacing`, `MaxMapPoints` | 5000 cm, 150 cm, 8000 | ground around agents and targets that is kept in mind |
| `MapSightRange` | 4000 cm | raise it for archetypes that shoot farther |

Set them before a map starts.

**Easier or harder.** `ShootersPerTarget` 1 for easy, 3 for hard: the others then miss on purpose (`bAimToHit` false), so the
fight looks the same and hurts less. In an archetype, `ReactionTime` is how long somebody has to be in plain view close by
to be noticed: Soldier 0.35 s, Brute 0.6 s, Stalker 0.25 s; it takes longer far away, at the edge of view and behind cover.
Below 0.2 s it is likely to feel unfair. `Bravery`, `HintError` and `VoiceDelay` are softer dials. How well a shot is aimed is
your weapon's.

## Your own kind of enemy

Content Browser > Miscellaneous > Data Asset > `TacticalArchetype`, `TacticalBrute` or `TacticalStalker`. It starts out as
that preset. Every property says what it does and in which unit. The most useful ones: `BestRange`, `ReactionTime`,
`Bravery`, `VoiceDelay` (kill the messenger before it passes and nobody hears of you), and `HintEvery`: every so many
seconds the agent is told roughly where the closest target is. Brute and Stalker have 8 s, so that they always come;
Soldier has 0 and stays put until it notices somebody.

New behaviour without code: add to `Actions` what the agent can do and to `Goals` what it wants. The planner combines them
with the standard ones. An entry with a standard name replaces that one; `Without` removes it.

```
Action  Name RaiseShield, Needs [TargetVisible, !ShieldBroken], Gives [ShieldUp], Cost 0.5, Verb Custom, Timeout 3
Goal    Name Protect, Wants [ShieldUp], Weight 0.9, Considerations [Danger from 0.3 to 0.7], Rest 8
```

`ShieldBroken` and `ShieldUp` are new names and so become facts of your game: `SetFact("ShieldBroken", true)`. Gives is what
the planner expects; set the fact as well if it should stay true.

- Facts: TargetKnown, TargetRecent, TargetVisible, InRange, Close, InMelee, InCover, OnFlank, Loaded, ToppedUp, HasReserve,
  HasGun, HasMelee, HasThrowable, Safe, AllyDown, AtAlly, AtPost, WithSquad. Aims that are never simply true: TargetDown,
  TargetPinned, AreaSearched, AllyHelped, PostHeld, Recovered.
- Inputs, 0 to 1: Health, Ammo, Morale, Suppression, Danger, Confidence, Recency, TargetDistance, TargetVisible, Engaged,
  Exposed, Allies, Outnumbered, AllyDown, Strayed, Camping, Rushing, SuppressRole, FlankRole, RushRole, RescueRole, PostRole.
- Actions: FireFromCover, FireFromFlank, FireInOpen, TakeCover, Approach, CloseIn, Flank, Reload, ReloadInOpen,
  SuppressTarget, SuppressInOpen, Throw, Charge, Strike, StrikeFromFlank, Search, FallBack, Recover, ReachAlly, Revive,
  Regroup, TakePost, StandWatch. Goals: Eliminate, CloseIn, Suppress, HoldPost, Survive, Search, Rescue, Rearm, Regroup.

A mistake in an asset is written to the log as an error, and agents of that kind stay idle.

## Multiplayer

- The server owns everything: what agents know, plan and do. Clients ask for nothing; every function refuses there.
- Every client sees normal character movement, `GetState()` (fighting, role, verb; replicated, so late joiners have it) with
  `OnStateChanged`, and hears `OnCallout`: "flanking left", "reloading", "man down". Callouts are unreliable and not repeated
  for late joiners. Play voices there, so that players can react.
- Shots, blows and their effects are your game's to replicate.

## Is it working?

- The log category `LogTacticalAI` names everything the game forgot: nobody bound to `OnOrder`, no `FinishAction`, no navmesh,
  a mistake in an archetype, a dead agent that was not reported.
- `TacticalAI.Explain 3` in the server's console writes why the closest three agents do what they do, with a log of their last
  decisions. `Explain()` gives the same text for one agent. The first line shows agents, targets and map points.
- `TacticalAI.Debug 1` draws goals, destinations and where each agent believes its targets to be; `2` adds known cover. It
  draws in the server's world, so use it in standalone or on a listen server.
- `0 targets`: is it a player's pawn, or did `RemoveTarget` name it? `0 map points`: there is no navmesh, and agents only go
  straight for their target. Does not walk: is an `AAIController` possessing it (*Auto Possess AI*: Placed in World or
  Spawned)? Blind: something in front of its eyes blocks `SightChannel`.
- `python3 reuse.py core-test TacticalAI` plays hundreds of battles on random maps against simpler enemies.
  `Reuse.TacticalAI.*` are the tests inside Unreal.

## What was measured

In the plugin's own simulation, not in Unreal: 1800 battles for each number (error ±1), on maps that played no part in the
tuning, a sixth each of mixed ground, open field, corridors, rooms, one entrance and several storeys. *Alone* means the
same agents with the same senses and guns, but without a squad.

| | Won by squads | Alone |
|---|---|---|
| 5 against 2 who are dug in with three times the health | 59% | 45% |
| 5 against 2 who also move and fight back, three times the health | 68% | 55% |
| 4 against 1 with four times the health | 97% | 87% |
| 5 against 3 who are dug in, twice the health | 25% | 22% |
| 6 against 4 who move, twice the health | 23% | 21% |
| 4 against 4 who are dug in | 5% | 9% |
| 5 against 5 who charge | 58% | 52% |
| 5 against 5 who know where everybody is | 52% | 28% |

Squads directly against as many of the same agents alone: 2 on each side 59%, 3: 60%, 5: 55%, 8: 48%.

Of 187 attacks from the side by two or more, 160 (86%) struck within 2.5 s of each other. When a flanker was killed,
blocked or held up, nobody waited longer than 8 s for the signal; 14 s when it was out of earshot.

50 agents and 4 enemies take about 0.7 ms per step on one core of a cloud server (20 steps a second), 2 ms in the slowest
hundredth of steps and 3.5 ms at worst, without the engine's own line traces and navmesh queries.

## Limits

- **Working together pays off in superior numbers and in open or mixed ground, not always.** Against as many who are dug in
  it loses a little. With five or more on each side it gains nothing in corridors, rooms and maps with one entrance (46 to
  54%), and squads of eight lose there (40 to 47%): whoever knows where the enemy is goes there, and in a corridor whoever
  waits wins. So make squads of three to five. Eight as two squads of four won 55% instead of 47%.
- Only the default navmesh is read, and moving characters are no cover.
- Off the navmesh an agent goes straight for its target, but path following needs a navmesh to walk on.
- With agents spread over a large map, `MaxMapPoints` runs out. Raise it, or let far agents `Leave(false)`.
- What a player's habits are is learned from what any agent sees, and all squads act on it. Positions are never shared
  that way: they travel by voice, or by radio, and take time.
