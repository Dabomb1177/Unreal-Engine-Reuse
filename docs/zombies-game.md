# A co-op zombies game with these plugins

How HordeNav, RoundDirector, HitRewind, ArenaEconomy, AntiStuck, CrowdBudget, QuestGraph, MapDoctor and TacticalAI
make one round-based game for up to four players. No plugin needs another. Some cooperate by themselves, the rest is
the few lines below. Everything here runs on the server unless it says otherwise.

None of this has run in Unreal yet as long as `python reuse.py list` shows the plugins as unverified. What was tried is
at the end.

## In this order

Install with `python reuse.py install <Name> --to <game folder>` (`--allow-unverified` if you must), and get each step to
work before the next one.

| | Plugin | Put it on | It works when |
|---|---|---|---|
| 1 | HordeNav | zombie: `UHordeNavAgentComponent` | zombies chase you up the stairs. `Reuse.HordeNav.Debug 1` draws where each is heading, red ones have no way |
| 2 | RoundDirector | game state: `URoundDirectorComponent`. Level: `ARoundSpawnPoint` | rounds go by. `RoundDirector.Report` lists who is alive and which spawn points are in use |
| 3 | HitRewind | zombie and player: `UHitRewindTargetComponent`. Player: `UHitRewindShooterComponent` | shots hurt. `HitRewind.Report` shows one line per shooter |
| 4 | ArenaEconomy | game state: `UArenaEconomyComponent`. Doors: `UArenaPurchasableComponent` | a door costs points and zombies come through it. `ArenaEconomy.Report` finds rooms that can never be opened |
| 5 | AntiStuck | zombie: `UAntiStuckComponent` | the log says `stuck`, then `free`. `Saved/AntiStuck/<Map>.json` lists the places to repair |
| 6 | CrowdBudget | zombie: `UCrowdBudgetComponent` | `CrowdBudget.Summary live` shows zombies at several levels in a late round |
| 7 | QuestGraph | nothing: `Content/Quests/<MapName>.quest` | `QuestGraph.Show` shows the steps |
| 8 | MapDoctor | Project Settings > Game > Map Doctor: `CharacterClass`, `SpawnPointClass=/Script/RoundDirector.RoundSpawnPoint`, `OpenTag` | a run with `-MapDoctor=<Map>` passes. Run it again after every change to a map |
| 9 | TacticalAI | a boss, **instead of** HordeNav and with `bStandsStill` on its archetype | it takes cover |

## The zombie

An `ACharacter` with a plain `AIController`. No behavior tree, no `Move To`, no RVO avoidance. The capsule is no wider than
the navigation mesh's agent radius.

```cpp
// Constructor. Members are UPROPERTY(VisibleAnywhere) TObjectPtr<...>.
HordeNav = CreateDefaultSubobject<UHordeNavAgentComponent>(TEXT("HordeNav"));
AntiStuck = CreateDefaultSubobject<UAntiStuckComponent>(TEXT("AntiStuck"));
Budget = CreateDefaultSubobject<UCrowdBudgetComponent>(TEXT("Budget"));
Target = CreateDefaultSubobject<UHitRewindTargetComponent>(TEXT("Target"));

void AZombie::BeginPlay()
{
	Super::BeginPlay();
	HordeNav->OnReachChanged.AddDynamic(this, &AZombie::HandleReach); // UFUNCTION() void HandleReach(bool bInReach)
}

// HandleReach(true) and the end of each attack start the next one, as long as HordeNav->GetState() is InReach.
void AZombie::Attack()
{
	HordeNav->SetHeld(true); // It stands. Others go round it, and nobody takes it for stuck.
	ShowAttack();
}
// UFUNCTION(NetMulticast, Unreliable) void ShowAttack(); Montages are not replicated: without it only the server sees the attack.
void AZombie::ShowAttack_Implementation()
{
	PlayAnimMontage(AttackMontage); // From a notify, on the server only: hit HordeNav->GetTarget() with UGameplayStatics::ApplyDamage.
}
void AZombie::HandleAttackEnd()
{
	HordeNav->SetHeld(false);
}

float AZombie::TakeDamage(float Amount, const FDamageEvent& Event, AController* By, AActor* Causer)
{
	const float Lost = FMath::Min(Super::TakeDamage(Amount, Event, By, Causer), Health);
	if (Lost <= 0)
	{
		return 0; // Dead already.
	}
	Health -= Lost;
	UArenaEconomyComponent* Arena = UArenaEconomyComponent::Get(this);
	Arena->ReportHit(By, this, Lost, NAME_None);
	if (Health <= 0)
	{
		Arena->ReportKill(By, this, NAME_None);
		URoundDirectorComponent::Get(this)->ReportEnemyKilled(this, By);
		LetGo();
		SetLifeSpan(5);
	}
	return Lost;
}

// In any order. Not needed when the actor is destroyed at once.
void AZombie::LetGo()
{
	HordeNav->SetInHorde(false);
	AntiStuck->SetPaused(true);
	Budget->SetManaged(false);
	Target->SetHittable(false);
	GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}
```

**Pool.** Subclass `URoundDirectorComponent` and override `SpawnEnemy` and `RemoveEnemy`. `RemoveEnemy` is also called for an
enemy that was replaced, so it calls `LetGo()` and reports no kill. `SpawnEnemy` puts the zombie in its place first and then
undoes it, plus one line that is easily missed, or the old one's hits count for the new one:

```cpp
HordeNav->SetInHorde(true);
AntiStuck->SetPaused(false);
Budget->SetManaged(true);
Target->SetHittable(true);
UArenaEconomyComponent::Get(this)->ForgetEnemy(this);
```

## The game state

```cpp
// Constructor
Rounds = CreateDefaultSubobject<URoundDirectorComponent>(TEXT("Rounds")); // set EnemyClass and Tuning
Arena = CreateDefaultSubobject<UArenaEconomyComponent>(TEXT("Arena"));    // set Data

// BeginPlay. All of these are UFUNCTION().
Rounds->OnEnemySpawned.AddDynamic(this, &AMyGameState::HandleSpawned);
Rounds->OnRoundStarted.AddDynamic(this, &AMyGameState::HandleRound);
Rounds->OnRoundEnded.AddDynamic(this, &AMyGameState::HandleRoundEnd); // respawn the dead
Arena->OnZoneReached.AddDynamic(this, &AMyGameState::HandleZone);
Arena->OnDoorChanged.AddDynamic(this, &AMyGameState::HandleDoor);
if (UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(this))
{
	Quests->OnReward.AddDynamic(this, &AMyGameState::HandleReward);
}

void AMyGameState::HandleSpawned(AActor* Enemy, const FRoundDirectorSpawn& Spawn) { CastChecked<AZombie>(Enemy)->Health = Spawn.Health; }
void AMyGameState::HandleRound(int32 Round, FName Special) { if (HasAuthority()) { Arena->StartRound(Round); } }
void AMyGameState::HandleZone(FName Zone) { if (HasAuthority()) { Rounds->SetZoneOpen(Zone, true); } }
void AMyGameState::HandleReward(FName Reward, int32 Amount, APlayerState* Player, FName Quest)
{
	if (Reward == TEXT("points")) { Arena->GivePoints(Player, Amount, Quest); }
}
// Only if quests wait for doors: `world fact west_door: bool` in the quest file, with the name of the door.
void AMyGameState::HandleDoor(FName Door, bool bOpen)
{
	UQuestGraphComponent* Quests = HasAuthority() ? UQuestGraphComponent::GetQuestGraph(this) : nullptr;
	if (Quests) { Quests->SetFact(Door, bOpen ? TEXT("true") : TEXT("false")); }
}
```

## A door

One Blueprint or class for all doors. The way through it exists for everyone from the start. Each plugin only has to know
whether it is open:

1. **Navigation**: turn off *Can Ever Affect Navigation* on the part that blocks, so that the navigation mesh leads through.
   Then nothing has to be rebuilt when it opens. Do not turn on dynamic generation for doors.
2. **HordeNav**: add `UHordeNavDoorComponent`, sized to fill the opening, with `bOpen` off.
3. **ArenaEconomy**: add `UArenaPurchasableComponent` with a price, the effect *Open Door* and an `Offer.Id`. In the arena's
   data, give the door the same `Id`, and `From` and `To`: the zones it connects.
4. **RoundDirector**: spawn points behind it have the name of that zone as `Zone`. List it in `ClosedZones` of the tuning.
5. **MapDoctor**: give the actor the tag `OpensInPlay`.

One line connects the door with the horde. The zone needs nothing else than `HandleZone` above:

```cpp
// BeginPlay of the door
Purchasable->OnDoorChanged.AddDynamic(HordeDoor, &UHordeNavDoorComponent::SetOpen);
```

Forget step 2 and zombies push against closed doors; forget to connect it and they never come through an open one. Forget step 4
and enemies appear in rooms that nobody can reach. `UHordeNavDoorComponent::IsConnected` is false when the box is not in
a doorway.

## A player who is down, dead or revived

```cpp
void AMyPlayer::SetDown(bool bDown)
{
	UHordeNavSubsystem::Get(this)->SetTargetEnabled(this, !bDown);
	URoundDirectorComponent::Get(this)->SetPlayerCondition(GetPlayerState(), bDown ? ERoundDirectorPlayerCondition::Down : ERoundDirectorPlayerCondition::Automatic);
	Shooter->SetFiringAllowed(!bDown);
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Pawn, bDown ? ECR_Ignore : ECR_Block);
}
```

The last line matters: a solid body in a doorway or on the stairs holds up the whole horde. HordeNav sees that pawns may pass and
leads zombies over it. Run the line on clients too. Override `MayBuy` of `UArenaEconomyComponent` if those who are down may not buy. New players, new pawns and players
who leave need nothing.

A player on a car or a roof, where no zombie gets: `GetSecondsOutOfReach` of `UHordeNavSubsystem` says for how long. Throw something, hurt
them, or let a zombie jump. Otherwise nothing happens to them there, and the round takes long and may not count (`bPlayAgain`).

## What happens by itself

- **A zombie caught on something the navigation mesh does not know**: AntiStuck asks HordeNav where it should go
  (`GetWantedMove`), and borrows it while it frees it (`SetMovedByOthers`). CrowdBudget moves it in every frame meanwhile.
- **A zombie that stands still**: RoundDirector asks HordeNav and AntiStuck why before it replaces it. In a queue, in an attack
  or held, it stays for three minutes. As long as AntiStuck has not given up on it, it gets 45 s instead of 15; after that it is replaced as
  soon as nobody sees it.
- **MapDoctor** walks with plain characters that have only the body of the zombie, so none of this hides a defect of the map.

Other code that holds a zombie: `SetHeld` of HordeNav is enough for all of them. Other code that moves it: `SetInHorde(false)` before
and `SetInHorde(true)` after.

## Numbers that belong together

- `MaxConcurrent` of the round tuning is 64. HordeNav and the budgets are made for more; measure before you raise it.
- The attack reaches further than `SurroundDistance` of HordeNav (110 cm) plus 60 cm.
- `HordeSize` of MapDoctor: as many as come at once in a late round.
- On a **listen server** CrowdBudget lowers the animation of zombies that the host does not see, and HitRewind tests the shots
  of others against that pose. Add *Animation* to `ExcludedChannels`, or use a dedicated server.

## What was tried

`tests/together` plays whole matches with the real cores of HordeNav, AntiStuck, RoundDirector, CrowdBudget and ArenaEconomy, connected
as above, on a map with two storeys, narrow doors and clutter that the navigation mesh does not know: `python3 -m pytest
tests/test_together.py`. It also takes the connections away one by one and checks that this is noticed. The Unreal side of it, and
HitRewind, QuestGraph, MapDoctor and TacticalAI, are not part of that simulation.
