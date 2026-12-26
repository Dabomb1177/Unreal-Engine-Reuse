# TacticalAI

Add one component to an AI character with an AI controller. It then sees, hears, plans, takes cover, flanks,
suppresses, falls back and fights together with its squad, on any map with a navmesh and without markers placed by
hand. It knows only what it saw, heard or was told. The component walks and turns the character; your game carries out
the shots and blows. Meant for bosses, special enemies and human enemies, up to about fifty at a time, not for a horde.

## Use it

In the character's Blueprint: Components panel, **Add**, **Tactical AI**. Set *Preset*: `Soldier` (gun), `Brute` (melee,
fearless, comes straight) or `Stalker` (melee, fast, comes from the side). Bind **On Order** and switch on
*Order > Verb*. In C++:

```cpp
// Boss.h: UPROPERTY(VisibleAnywhere) TObjectPtr<class UTacticalAIComponent> Tactics;
//         UFUNCTION() void HandleOrder(UTacticalAIComponent* Component, const FTacticalOrder& Order);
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
- **When the character dies, call `Leave(true)`**, or set `Status.Health` to 0. Otherwise the corpse keeps walking until it
  is destroyed. For characters from a pool, call `Join()` when they return.
- Set `Status.Ammo` (0 to 1) while shooting, or the agent never reloads. Set `Status.Health` if it should fall back.

Tell it about the players, on the server, through `UTacticalAISubsystem::Get(World)`:

```cpp
Subsystem->ReportShot(PlayerPawn, MuzzleLocation, HitLocation); // once for each shot: heard by all, frightens those close by
Subsystem->RemoveTarget(PlayerPawn, true);  // dead or downed. Without it they go on attacking the body
Subsystem->AddTarget(PlayerPawn);           // revived. New pawns of players are targets by themselves
```

Found without your help: pawns of players, their steps (louder when faster), `Make Noise` calls, damage through
`Apply Damage`, walls on the Visibility channel, the navmesh and its changes. When a door opens or a barricade breaks,
agents look and walk through at once, but go on planning with the old cover there for up to some minutes. Call
`Subsystem->MarkChanged(Location, 200.f)` to have them think again at once.

To aim while walking sideways, turn off *Orient Rotation to Movement* and turn on *Use Controller Desired Rotation* in the
movement component. To duck, turn on *Can Crouch*.

## The component

| Property | Default | |
|---|---|---|
| `Preset`, `Archetype` | Soldier, none | the kind of enemy. An `Archetype` asset replaces the preset |
| `Squad` | 0 | same number: fight together. -1: alone |
| `bAutoJoin` | true | joins at BeginPlay |
| `bMoveCharacter` | true | false: follow `Order.bMove`, `Destination` and `bCrouch` yourself |
| `bPauseBehaviorTree` | true | stops the behavior tree while `Order.bActive`, restarts it afterwards |
| `HealthPoints` | 100 | damage that kills a healthy agent. Set it for bosses |

Functions beside those above: `TellAbout` (an alarm tells an agent where a target is), `SetFact` (see below), `ReportHit`
(only for games without `Apply Damage`).

## Project Settings > Game > Tactical AI

| Setting | Default | |
|---|---|---|
| `ShootersPerTarget`, `StrikersPerTarget` | 2, 2 | how many may really hit one target at a time; 0 = no limit. The main dial for difficulty |
| `bAdapt`, `AdaptationStrength` | true, 0.6 | shifts tactics slowly to how each player fights: far or close, camping, rushing, flanking, favourite passages |
| `StepNoise` | 2.5 | cm that steps carry for each cm/s of speed |
| `MakeNoiseRange` | 3000 cm | for `Make Noise` without a range |
| `StepInterval` | 0.05 s | |
| `SightTracesPerStep`, `MapTracesPerStep` | 60, 80 | line traces for the whole world |
| `NavQueriesPerStep` | 150 | navmesh queries; four times as many while there is new ground |
| `MapRadius`, `MapSpacing`, `MaxMapPoints` | 5000 cm, 150 cm, 8000 | ground around agents and targets that is kept in mind |
| `MapSightRange` | 4000 cm | raise it for archetypes that shoot farther |

Set them before a map starts.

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

- `TacticalAI.Explain 3` in the server's console writes why the closest three agents do what they do, with a log of their last
  decisions. `Explain()` gives the same text for one agent. The first line shows agents, targets and map points.
- `TacticalAI.Debug 1` draws goals, destinations and where each agent believes its targets to be; `2` adds known cover. It
  draws in the server's world, so use it in standalone or on a listen server.
- `0 targets`: is it a player's pawn, or did `RemoveTarget` name it? `0 map points`: there is no navmesh, and agents only go
  straight for their target. Idle: read the log category `LogTacticalAI`. Does not walk: is an `AAIController` possessing
  it (*Auto Possess AI*: Placed in World or Spawned)? Walks but never strikes: nobody answers `OnOrder`.
- `python3 reuse.py core-test TacticalAI` plays hundreds of battles on random maps against simpler enemies.
  `Reuse.TacticalAI.*` are the tests inside Unreal.

## Limits

- One side in a world: agents fight targets, not each other.
- Working together pays off against enemies who move and attack. Against two entrenched defenders with three times the health,
  simulated squads did no better than the same agents on their own.
- Only the default navmesh is read, and moving characters are no cover.
- Off the navmesh an agent goes straight for its target, but path following needs a navmesh to walk on.
- With agents spread over a large map, `MaxMapPoints` runs out. Raise it, or let far agents `Leave(false)`.
- While `bHearMakeNoise` is on, the plugin replaces the engine's handler for `Make Noise` in the whole process. It passes
  the noise on to AI Perception and Pawn Sensing, but another plugin that does the same would lose out.
