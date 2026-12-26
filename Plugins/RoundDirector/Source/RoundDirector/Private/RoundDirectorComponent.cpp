#include "RoundDirectorComponent.h"

#include "CollisionQueryParams.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "Net/UnrealNetwork.h"
#include "RoundDirectorIds.h"
#include "RoundDirectorSigns.h"
#include "RoundDirectorSubsystem.h"
#include "RoundSpawnPoint.h"

#include <algorithm>

namespace RoundCore = reuse::rounddirector;

DEFINE_LOG_CATEGORY_STATIC(LogRoundDirector, Log, All);

static_assert(int32(ERoundDirectorPhase::GameOver) == int32(RoundCore::RoundPhase::GameOver));
static_assert(int32(ERoundDirectorResult::Completed) == int32(RoundCore::MatchEnd::Completed));

namespace
{
/** An enemy destroyed this soon after a player hurt it counts as killed. */
constexpr double KillCreditSeconds = 10.;
/** Nobody needs a reason to stand still for less than this. */
constexpr double AskWhyAfterSeconds = 2.;
constexpr double NavMeshRefreshSeconds = 5.;
constexpr int32 NavMeshPointsPerPlayer = 12;

RoundCore::Vec3 ToCore(const FVector& V)
{
	return {V.X, V.Y, V.Z};
}

FVector ToUnreal(const RoundCore::Vec3& V)
{
	return FVector(V.X, V.Y, V.Z);
}
}

bool FRoundDirectorInfo::operator==(const FRoundDirectorInfo& Other) const
{
	return Phase == Other.Phase && Result == Other.Result && Round == Other.Round && Special == Other.Special &&
		NextSpecial == Other.NextSpecial && EnemiesRemaining == Other.EnemiesRemaining &&
		EnemiesKilled == Other.EnemiesKilled && bPlayAgain == Other.bPlayAgain && CountdownEndsAt == Other.CountdownEndsAt;
}

// ---------------------------------------------------------------- what the core asks the world

class URoundDirectorComponent::FWorldAnswers final : public RoundCore::WorldQuery
{
public:
	explicit FWorldAnswers(const URoundDirectorComponent& InOwner)
		: Owner(InOwner), World(InOwner.GetWorld()), Navigation(FNavigationSystem::GetCurrent<UNavigationSystemV1>(World)),
		  NavMesh(Navigation ? Navigation->GetDefaultNavDataInstance() : nullptr)
	{
	}

	virtual double PathDistance(const RoundCore::SpawnPoint& Point, RoundCore::PlayerId Player) override
	{
		const FTrackedPlayer* Target = Owner.FindPlayerById(Player);
		return Target ? PathLength(ToUnreal(Point.Position), Target->NavLocation) : -1.;
	}

	virtual bool HasLineOfSight(RoundCore::PlayerId Player, const RoundCore::Vec3& Position) override
	{
		const FTrackedPlayer* Viewer = Owner.FindPlayerById(Player);
		if (!Viewer)
		{
			return false;
		}
		const APawn* Pawn = Viewer->Pawn.Get();
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(RoundDirectorSight), false, Pawn);
		for (const double Height : {170., 100., 30.}) // Head first: that is what one sees over a landing or a crate.
		{
			const FVector Target = ToUnreal(Position) + FVector(0., 0., Height);
			FHitResult Hit;
			if (!World->LineTraceSingleByChannel(Hit, Viewer->Eye, Target, ECC_Visibility, Params) ||
				FVector::Dist(Hit.ImpactPoint, Target) < 40.)
			{
				return true;
			}
			// Pawns are no cover, nor is the viewer's own weapon.
			const AActor* Blocker = Hit.GetActor();
			if (Cast<APawn>(Blocker) || (Blocker && Pawn && Blocker->GetOwner() == Pawn))
			{
				return true;
			}
		}
		return false;
	}

	virtual bool CanCollect(RoundCore::PlayerId Killer, const RoundCore::Vec3& Position) override
	{
		const FTrackedPlayer* Player = Owner.FindPlayerById(Killer);
		if (!Player && Owner.Players.Num() > 0)
		{
			Player = &Owner.Players[0];
		}
		return !Player || PathLength(Player->NavLocation, ToUnreal(Position)) >= 0.;
	}

	/** The nearest place on the navigation mesh. Without a mesh, the place itself. */
	bool FindNavLocation(const FVector& Location, FVector& Result) const
	{
		if (!NavMesh)
		{
			Result = Location;
			return true;
		}
		FNavLocation Found;
		if (!Navigation->ProjectPointToNavigation(Location, Found, FVector(200., 200., 400.), NavMesh))
		{
			return false;
		}
		Result = Found.Location;
		return true;
	}

	bool FindRandomPlace(const FVector& Origin, float Radius, FVector& Result) const
	{
		FNavLocation Found;
		if (!NavMesh || !Navigation->GetRandomReachablePointInRadius(Origin, Radius, Found, NavMesh))
		{
			return false;
		}
		Result = Found.Location;
		return true;
	}

private:
	const URoundDirectorComponent& Owner;
	UWorld* World;
	UNavigationSystemV1* Navigation;
	ANavigationData* NavMesh;

	double PathLength(const FVector& From, const FVector& To) const
	{
		if (!NavMesh)
		{
			return FVector::Dist(From, To) * 1.3;
		}
		FPathFindingQuery Query(&Owner, *NavMesh, From, To);
		Query.SetAllowPartialPaths(false);
		const FPathFindingResult Found = Navigation->FindPathSync(Query);
		return Found.IsSuccessful() && !Found.IsPartial() && Found.Path.IsValid() ? Found.Path->GetLength() : -1.;
	}
};

// ---------------------------------------------------------------- lifetime

URoundDirectorComponent::URoundDirectorComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickInterval = 0.1f;
	SetIsReplicatedByDefault(true);
}

URoundDirectorComponent* URoundDirectorComponent::Get(const UObject* WorldContextObject)
{
	const UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::LogAndReturnNull) : nullptr;
	const URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(World);
	return Registry ? Registry->GetDirector() : nullptr;
}

void URoundDirectorComponent::OnRegister()
{
	Super::OnRegister();
	if (URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(this))
	{
		Registry->SetDirector(this);
	}
}

void URoundDirectorComponent::BeginPlay()
{
	Super::BeginPlay();
	if (!HasServerAuthority())
	{
		SetComponentTickEnabled(false);
		return;
	}
	UE_CLOG(!GetOwner()->GetIsReplicated(), LogRoundDirector, Warning,
		TEXT("%s does not replicate, so clients will not see the rounds. Put the component on the game state."), *GetOwner()->GetName());
	bWaitingToStart = bStartAutomatically && Info.Phase == ERoundDirectorPhase::Idle;
}

void URoundDirectorComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	while (Enemies.Num() > 0)
	{
		Untrack(Enemies.Num() - 1);
	}
	for (FTrackedPlayer& Player : Players)
	{
		BindPawn(Player, nullptr);
	}
	Players.Reset();
	if (URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(this); Registry && Registry->GetDirector() == this)
	{
		Registry->SetDirector(nullptr);
	}
	Super::EndPlay(EndPlayReason);
}

bool URoundDirectorComponent::HasServerAuthority() const
{
	const AActor* Owner = GetOwner();
	return Owner && Owner->HasAuthority();
}

AGameStateBase* URoundDirectorComponent::FindGameState() const
{
	if (AGameStateBase* OwnerState = Cast<AGameStateBase>(GetOwner()))
	{
		return OwnerState;
	}
	const UWorld* World = GetWorld();
	return World ? World->GetGameState() : nullptr;
}

const URoundDirectorTuning* URoundDirectorComponent::ApplyTuning(RoundCore::Director& Target) const
{
	const URoundDirectorTuning* Chosen = Tuning ? Tuning.Get() : GetDefault<URoundDirectorTuning>();
	TArray<FString> Problems;
	const RoundCore::Tuning Values = Chosen->ToCore(Problems);
	for (const std::string& Repair : Target.Configure(Values))
	{
		Problems.Add(FString(UTF8_TO_TCHAR(Repair.c_str())));
	}
	for (const FString& Problem : Problems)
	{
		UE_LOG(LogRoundDirector, Warning, TEXT("%s: %s"), *Chosen->GetName(), *Problem);
	}
	return Chosen;
}

void URoundDirectorComponent::CopyLists(const URoundDirectorTuning& From)
{
	Archetypes = From.Archetypes;
	Drops = From.Drops;
	DropLifeSeconds = From.DropLifeSeconds;
	SpecialNames.Reset();
	for (const FRoundDirectorSpecial& Kind : From.Specials)
	{
		SpecialNames.Add(Kind.Name);
	}
	PointRevision = 0; // Spawn points name archetypes, which may have other indices now.
	bWaitingToStart = false;
}

// ---------------------------------------------------------------- match control

bool URoundDirectorComponent::StartMatch()
{
	if (!HasServerAuthority())
	{
		return false;
	}
	CopyLists(*ApplyTuning(Director));
	const int32 Chosen = Seed != 0 ? Seed : FMath::RandRange(1, TNumericLimits<int32>::Max());
	UE_LOG(LogRoundDirector, Log, TEXT("Match starts with seed %d"), Chosen);
	Director.Start(uint64(Chosen));
	PublishInfo();
	return true;
}

bool URoundDirectorComponent::StopMatch()
{
	if (!HasServerAuthority())
	{
		return false;
	}
	bWaitingToStart = false;
	Director.Stop();
	PublishInfo();
	return true;
}

bool URoundDirectorComponent::SkipToRound(int32 Round)
{
	return HasServerAuthority() && Director.SkipToRound(Round);
}

bool URoundDirectorComponent::SetZoneOpen(FName Zone, bool bOpen)
{
	if (!HasServerAuthority() || Zone.IsNone())
	{
		return false;
	}
	Director.SetZoneOpen(URoundDirectorTuning::ZoneToId(Zone), bOpen);
	return true;
}

bool URoundDirectorComponent::SaveMatch(TArray<uint8>& Bytes)
{
	Bytes.Reset();
	if (!HasServerAuthority() || Director.GetPhase() == RoundCore::RoundPhase::Idle)
	{
		return false;
	}
	std::vector<uint8> Saved;
	Director.Save(Saved);
	Bytes.Append(Saved.data(), int32(Saved.size()));
	return true;
}

bool URoundDirectorComponent::LoadMatch(const TArray<uint8>& Bytes)
{
	if (!HasServerAuthority())
	{
		return false;
	}
	RoundCore::Director Loaded = Director;
	const URoundDirectorTuning* Chosen = ApplyTuning(Loaded);
	if (!Loaded.Load(std::span<const uint8>(Bytes.GetData(), std::size_t(Bytes.Num()))))
	{
		return false;
	}
	Loaded.ForgetWorld();
	Director = MoveTemp(Loaded);
	CopyLists(*Chosen);
	while (Enemies.Num() > 0)
	{
		if (AActor* Enemy = Untrack(Enemies.Num() - 1).Actor.ResolveObjectPtr())
		{
			RemoveEnemy(Enemy);
		}
	}
	SyncPlayers();
	PublishInfo();
	return true;
}

void URoundDirectorComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!HasServerAuthority())
	{
		return;
	}
	SyncPlayers();
	// On a server that stays up, the next players to arrive begin a new match.
	if (Director.GetPhase() == RoundCore::RoundPhase::GameOver &&
		(Players.IsEmpty() || Director.GetMatchEnd() == RoundCore::MatchEnd::Abandoned))
	{
		bWaitingToStart = bStartAutomatically;
	}
	// Not for players who are still choosing or loading: with nobody standing the match would soon be lost.
	if (bWaitingToStart && Director.GetFighting() > 0)
	{
		StartMatch();
	}
	if (Director.GetPhase() == RoundCore::RoundPhase::Idle && Enemies.IsEmpty())
	{
		return;
	}
	SyncSpawnPoints();
	RefreshNavMeshPoints();
	SyncEnemies();
	FWorldAnswers Answers(*this);
	Director.Tick(DeltaTime, Answers);
	PublishInfo();
	HandleEvents();
	PublishInfo();
}

// ---------------------------------------------------------------- players

uint64 URoundDirectorComponent::MakePlayerId(const APlayerState* State)
{
	// The online id survives leaving and rejoining. Bots have none.
	const auto& OnlineId = State->GetUniqueId();
	return OnlineId.IsValid() ? RoundDirectorIds::FromText(OnlineId.ToString()) : uint64(State->GetUniqueID()) + 1;
}

URoundDirectorComponent::FTrackedPlayer* URoundDirectorComponent::FindPlayer(const APlayerState* State)
{
	return State ? Players.FindByPredicate([State](const FTrackedPlayer& Player) { return Player.State.Get() == State; }) : nullptr;
}

const URoundDirectorComponent::FTrackedPlayer* URoundDirectorComponent::FindPlayerById(uint64 Id) const
{
	return Players.FindByPredicate([Id](const FTrackedPlayer& Player) { return Player.Id == Id; });
}

void URoundDirectorComponent::BindPawn(FTrackedPlayer& Player, APawn* Pawn)
{
	if (APawn* Old = Player.Pawn.Get())
	{
		Old->OnTakeAnyDamage.RemoveDynamic(this, &URoundDirectorComponent::HandlePlayerDamage);
	}
	Player.Pawn = Pawn;
	if (Pawn)
	{
		Pawn->OnTakeAnyDamage.AddUniqueDynamic(this, &URoundDirectorComponent::HandlePlayerDamage);
		const bool bWasOut = Player.Reported == ERoundDirectorPlayerCondition::Down || Player.Reported == ERoundDirectorPlayerCondition::Dead;
		Player.Reported = bWasOut ? ERoundDirectorPlayerCondition::Automatic : Player.Reported;
	}
}

void URoundDirectorComponent::SyncPlayers()
{
	const AGameStateBase* GameState = FindGameState();
	for (int32 i = EnemyStates.Num() - 1; i >= 0; --i)
	{
		if (!EnemyStates[i].IsValid())
		{
			EnemyStates.RemoveAtSwap(i);
		}
	}
	for (const FTrackedEnemy& Enemy : Enemies)
	{
		const APawn* Pawn = Cast<APawn>(Enemy.Actor.ResolveObjectPtr());
		if (Pawn && Pawn->GetPlayerState() && !Cast<APlayerController>(Pawn->GetController()))
		{
			EnemyStates.AddUnique(Pawn->GetPlayerState());
		}
	}
	for (int32 i = Players.Num() - 1; i >= 0; --i)
	{
		APlayerState* State = Players[i].State.Get();
		if (!IsValid(State) || !GameState || !GameState->PlayerArray.Contains(State) || EnemyStates.Contains(State))
		{
			Director.SetPlayer(Players[i].Id, RoundCore::PlayerCondition::Absent);
			BindPawn(Players[i], nullptr);
			Players.RemoveAt(i);
		}
	}
	if (!GameState)
	{
		return;
	}
	const FWorldAnswers Answers(*this);
	for (APlayerState* State : GameState->PlayerArray)
	{
		if (!IsValid(State) || EnemyStates.Contains(State))
		{
			continue;
		}
		FTrackedPlayer* Player = FindPlayer(State);
		if (!Player)
		{
			FTrackedPlayer Added;
			Added.State = State;
			Added.Id = MakePlayerId(State);
			if (FindPlayerById(Added.Id))
			{
				Added.Id = uint64(State->GetUniqueID()) + 1; // Two local players can share an online id.
			}
			Player = &Players[Players.Add(Added)];
		}
		APawn* Pawn = State->GetPawn();
		if (!IsValid(Pawn) || FindEnemy(Pawn) != INDEX_NONE)
		{
			Pawn = nullptr; // Somebody who plays as an enemy does not fight for the players.
		}
		if (Pawn != Player->Pawn.Get())
		{
			Player->NavLocation = Pawn ? Pawn->GetActorLocation() : Player->NavLocation;
			BindPawn(*Player, Pawn);
		}

		RoundCore::PlayerCondition Condition = RoundCore::PlayerCondition::Dead;
		switch (Player->Reported)
		{
		case ERoundDirectorPlayerCondition::Automatic:
			Condition = State->IsSpectator() ? RoundCore::PlayerCondition::Spectating
				: Pawn ? RoundCore::PlayerCondition::Fighting : RoundCore::PlayerCondition::Dead;
			break;
		case ERoundDirectorPlayerCondition::Fighting:
			Condition = Pawn ? RoundCore::PlayerCondition::Fighting : RoundCore::PlayerCondition::Dead;
			break;
		case ERoundDirectorPlayerCondition::Down: Condition = RoundCore::PlayerCondition::Down; break;
		case ERoundDirectorPlayerCondition::Dead: Condition = RoundCore::PlayerCondition::Dead; break;
		case ERoundDirectorPlayerCondition::Spectating: Condition = RoundCore::PlayerCondition::Spectating; break;
		}
		Director.SetPlayer(Player->Id, Condition);

		if (Pawn)
		{
			FRotator View;
			Pawn->GetActorEyesViewPoint(Player->Eye, View);
			Player->Location = Pawn->GetActorLocation();
			if (!Answers.FindNavLocation(Player->Location, Player->NavLocation) &&
				FVector::Dist(Player->NavLocation, Player->Location) > 1000.)
			{
				Player->NavLocation = Player->Location; // Not a jump any more: somewhere without a mesh.
			}
			Director.SetPlayerView(Player->Id,
				{ToCore(Player->Location), ToCore(Player->Eye), ToCore(View.Vector()), ToCore(Pawn->GetVelocity())});
		}
	}
}

bool URoundDirectorComponent::SetPlayerCondition(APlayerState* Player, ERoundDirectorPlayerCondition Condition)
{
	if (!HasServerAuthority())
	{
		return false;
	}
	if (!FindPlayer(Player))
	{
		SyncPlayers(); // Joined since the last update.
	}
	FTrackedPlayer* Found = FindPlayer(Player);
	if (Found)
	{
		Found->Reported = Condition;
		SyncPlayers();
	}
	return Found != nullptr;
}

bool URoundDirectorComponent::ReportPlayerDamage(APlayerState* Player, float FractionOfHealth)
{
	const FTrackedPlayer* Found = HasServerAuthority() ? FindPlayer(Player) : nullptr;
	return Found && Director.ReportDamage(Found->Id, FractionOfHealth);
}

bool URoundDirectorComponent::ReportNearMiss(APlayerState* Player)
{
	const FTrackedPlayer* Found = HasServerAuthority() ? FindPlayer(Player) : nullptr;
	return Found && Director.ReportNearMiss(Found->Id);
}

bool URoundDirectorComponent::SetPlayerAmmo(APlayerState* Player, float Fraction)
{
	const FTrackedPlayer* Found = HasServerAuthority() ? FindPlayer(Player) : nullptr;
	return Found && Director.SetPlayerAmmo(Found->Id, Fraction);
}

void URoundDirectorComponent::HandlePlayerDamage(AActor* Damaged, float Damage, const UDamageType* DamageType,
	AController* InstigatedBy, AActor* Causer)
{
	const FTrackedPlayer* Player = Players.FindByPredicate([Damaged](const FTrackedPlayer& P) { return P.Pawn.Get() == Damaged; });
	const FTrackedPlayer* Attacker = InstigatedBy ? FindPlayer(InstigatedBy->PlayerState) : nullptr;
	const bool bByPlayer = Attacker && Attacker->Pawn.IsValid(); // Hurting oneself or a friend must not buy a breather.
	if (Player && PlayerMaxHealth > 0.f && !bByPlayer)
	{
		Director.ReportDamage(Player->Id, Damage / PlayerMaxHealth);
	}
	ReportEnemyActivity(InstigatedBy && InstigatedBy->GetPawn() ? InstigatedBy->GetPawn() : Causer);
}

float URoundDirectorComponent::GetPlayerIntensity(const APlayerState* Player) const
{
	const FTrackedPlayer* Found = Players.FindByPredicate([Player](const FTrackedPlayer& P) { return Player && P.State.Get() == Player; });
	return Found ? float(Director.GetPlayer(Found->Id).Intensity) : 0.f;
}

// ---------------------------------------------------------------- spawn points

void URoundDirectorComponent::SyncSpawnPoints()
{
	const URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(this);
	if (!Registry || Registry->GetRevision() == PointRevision)
	{
		return;
	}
	PointRevision = Registry->GetRevision();
	std::vector<RoundCore::SpawnPoint> Found;
	for (const TWeakObjectPtr<URoundSpawnPointComponent>& Weak : Registry->GetPoints())
	{
		const URoundSpawnPointComponent* Component = Weak.Get();
		if (!Component)
		{
			continue;
		}
		RoundCore::SpawnPoint Point;
		Point.Id = Component->GetPointId();
		Point.Position = ToCore(Component->GetComponentLocation());
		Point.Zone = URoundDirectorTuning::ZoneToId(Component->Zone);
		Point.Preference = Component->Preference;
		Point.Capacity = Component->Capacity;
		Point.bEnabled = Component->IsPointEnabled();
		if (Component->OnlyArchetypes.Num() > 0)
		{
			Point.Archetypes = 0;
			for (const FName& Name : Component->OnlyArchetypes)
			{
				const int32 Index = Archetypes.IndexOfByPredicate([&Name](const FRoundDirectorArchetype& Kind) { return Kind.Name == Name; });
				UE_CLOG(Index == INDEX_NONE, LogRoundDirector, Warning, TEXT("%s allows the archetype %s, which does not exist"),
					*Component->GetPathName(), *Name.ToString());
				Point.Archetypes |= Index >= 0 && Index < RoundCore::MaxArchetypes ? uint64(1) << Index : 0;
			}
		}
		Found.push_back(Point);
	}
	// In order, so that each goes to the end instead of moving thousands of others.
	std::sort(Found.begin(), Found.end(), [](const RoundCore::SpawnPoint& A, const RoundCore::SpawnPoint& B) { return A.Id < B.Id; });
	TSet<uint64> Current;
	for (const RoundCore::SpawnPoint& Point : Found)
	{
		if (Director.Points().Add(Point))
		{
			Current.Add(Point.Id);
		}
	}
	for (const uint64 Id : LevelPoints)
	{
		if (!Current.Contains(Id))
		{
			Director.Points().Remove(Id);
		}
	}
	LevelPoints = MoveTemp(Current);
}

void URoundDirectorComponent::RefreshNavMeshPoints()
{
	const bool bNeeded = bUseNavMeshWithoutSpawnPoints && LevelPoints.IsEmpty();
	const double Now = GetWorld()->GetTimeSeconds();
	if (bNeeded ? Now < NextNavMeshRefresh : NavMeshPoints.IsEmpty())
	{
		return;
	}
	NextNavMeshRefresh = Now + NavMeshRefreshSeconds;
	for (const uint64 Id : NavMeshPoints)
	{
		Director.Points().Remove(Id);
	}
	NavMeshPoints.Reset();
	if (!bNeeded)
	{
		return;
	}
	const FWorldAnswers Answers(*this);
	for (const FTrackedPlayer& Player : Players)
	{
		for (int32 i = 0; i < NavMeshPointsPerPlayer && Player.Pawn.IsValid(); ++i)
		{
			FVector Place;
			if (Answers.FindRandomPlace(Player.NavLocation, float(Director.GetTuning().Spawning.IdealMax), Place))
			{
				RoundCore::SpawnPoint Point;
				Point.Id = NextNavMeshPoint++;
				Point.Position = ToCore(Place);
				Director.Points().Add(Point);
				NavMeshPoints.Add(Point.Id);
			}
		}
	}
}

// ---------------------------------------------------------------- enemies

int32 URoundDirectorComponent::FindEnemy(const AActor* Enemy) const
{
	const TObjectKey<AActor> Key(Enemy);
	return Enemy ? Enemies.IndexOfByPredicate([&Key](const FTrackedEnemy& E) { return E.Actor == Key; }) : INDEX_NONE;
}

TArray<AActor*> URoundDirectorComponent::GetLivingEnemies() const
{
	TArray<AActor*> Living;
	for (const FTrackedEnemy& Enemy : Enemies)
	{
		AActor* Actor = Enemy.Actor.ResolveObjectPtr();
		if (Actor && !Enemy.bGone)
		{
			Living.Add(Actor);
		}
	}
	return Living;
}

URoundDirectorComponent::FTrackedEnemy URoundDirectorComponent::Untrack(int32 Index)
{
	const FTrackedEnemy Enemy = Enemies[Index];
	Enemies.RemoveAtSwap(Index);
	if (AActor* Actor = Enemy.Actor.ResolveObjectPtr())
	{
		Actor->OnTakeAnyDamage.RemoveDynamic(this, &URoundDirectorComponent::HandleEnemyDamage);
		Actor->OnEndPlay.RemoveDynamic(this, &URoundDirectorComponent::HandleEnemyEndPlay);
	}
	return Enemy;
}

void URoundDirectorComponent::SyncEnemies()
{
	for (int32 i = Enemies.Num() - 1; i >= 0; --i)
	{
		const AActor* Actor = Enemies[i].Actor.ResolveObjectPtr();
		if (Actor && !Enemies[i].bGone)
		{
			Enemies[i].Location = Actor->GetActorLocation();
			Director.SetEnemyPosition(Enemies[i].Id, ToCore(Enemies[i].Location));
			Director.SetStandReason(Enemies[i].Id, Director.GetStillSeconds(Enemies[i].Id) > AskWhyAfterSeconds
				? RoundCore::ReasonFrom(RoundDirectorSigns::Read(*Actor)) : RoundCore::StandReason::Unknown);
			continue;
		}
		const FTrackedEnemy Enemy = Untrack(i);
		if (GetWorld()->GetTimeSeconds() - Enemy.LastHurtAt <= KillCreditSeconds)
		{
			FWorldAnswers Answers(*this);
			Director.EnemyKilled(Enemy.Id, Enemy.LastAttacker, ToCore(Enemy.Location), Answers);
		}
		else
		{
			Director.EnemyLost(Enemy.Id);
		}
	}
}

void URoundDirectorComponent::HandleEnemyEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason)
{
	const int32 Index = FindEnemy(Actor);
	if (Index != INDEX_NONE && (EndPlayReason == EEndPlayReason::Destroyed || EndPlayReason == EEndPlayReason::RemovedFromWorld))
	{
		// Decided in SyncEnemies: a game that destroys enemies in its own damage handler gets here before
		// HandleEnemyDamage has seen who did it.
		Enemies[Index].bGone = true;
		Enemies[Index].Location = Actor->GetActorLocation();
	}
}

void URoundDirectorComponent::HandleEnemyDamage(AActor* Damaged, float Damage, const UDamageType* DamageType,
	AController* InstigatedBy, AActor* Causer)
{
	const int32 Index = FindEnemy(Damaged);
	const FTrackedPlayer* Attacker = InstigatedBy ? FindPlayer(InstigatedBy->PlayerState) : nullptr;
	if (Index != INDEX_NONE && Attacker)
	{
		Enemies[Index].LastAttacker = Attacker->Id;
		Enemies[Index].LastHurtAt = GetWorld()->GetTimeSeconds();
		Director.ReportEnemyActivity(Enemies[Index].Id);
	}
}

bool URoundDirectorComponent::ReportEnemyKilled(AActor* Enemy, AController* Killer)
{
	const int32 Index = HasServerAuthority() ? FindEnemy(Enemy) : INDEX_NONE;
	if (Index == INDEX_NONE)
	{
		return false;
	}
	const FTrackedEnemy Known = Untrack(Index);
	const FTrackedPlayer* Player = Killer ? FindPlayer(Killer->PlayerState) : nullptr;
	FWorldAnswers Answers(*this);
	return Director.EnemyKilled(Known.Id, Player ? Player->Id : Known.LastAttacker, ToCore(Enemy->GetActorLocation()), Answers);
}

bool URoundDirectorComponent::ReportEnemyActivity(AActor* Enemy)
{
	const int32 Index = HasServerAuthority() ? FindEnemy(Enemy) : INDEX_NONE;
	return Index != INDEX_NONE && Director.ReportEnemyActivity(Enemies[Index].Id);
}

AActor* URoundDirectorComponent::SpawnEnemy_Implementation(const FRoundDirectorSpawn& Spawn)
{
	UClass* Class = Spawn.EnemyClass;
	if (!Class)
	{
		return nullptr;
	}
	FVector Location = Spawn.Location;
	if (const APawn* Default = Cast<APawn>(Class->GetDefaultObject()))
	{
		Location.Z += Default->GetDefaultHalfHeight() + 2.;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;
	AActor* Enemy = GetWorld()->SpawnActor<AActor>(Class, Location, Spawn.Rotation, Params);
	APawn* Pawn = Cast<APawn>(Enemy);
	if (Pawn && !Pawn->GetController())
	{
		Pawn->SpawnDefaultController(); // Pawns only possess themselves when their class is set up for it.
	}
	return Enemy;
}

void URoundDirectorComponent::RemoveEnemy_Implementation(AActor* Enemy)
{
	if (IsValid(Enemy))
	{
		Enemy->Destroy();
	}
}

// ---------------------------------------------------------------- events

void URoundDirectorComponent::HandleEvents()
{
	RoundCore::Event Next;
	while (Director.PopEvent(Next))
	{
		switch (Next.Type)
		{
		case RoundCore::EventType::SpawnEnemy:
			HandleSpawn(Next);
			break;
		case RoundCore::EventType::RemoveEnemy:
			if (const int32 Index = Enemies.IndexOfByPredicate([&](const FTrackedEnemy& E) { return E.Id == Next.Enemy; }); Index != INDEX_NONE)
			{
				if (AActor* Actor = Untrack(Index).Actor.ResolveObjectPtr())
				{
					RemoveEnemy(Actor);
				}
			}
			break;
		case RoundCore::EventType::Drop:
			HandleDrop(Next);
			break;
		case RoundCore::EventType::Starved:
			if (Next.Archetype >= 0)
			{
				UE_LOG(LogRoundDirector, Warning, TEXT("Round %d: %s keeps failing to spawn and was left out. Check its class and its collision."),
					Next.Round, *Archetypes[Next.Archetype].Name.ToString());
			}
			else
			{
				UE_LOG(LogRoundDirector, Warning, TEXT("Round %d: no usable spawn point, so its last enemies were let go.\n%s"),
					Next.Round, *GetReport());
			}
			break;
		case RoundCore::EventType::RoundEnded:
			UE_CLOG(!Next.bWon, LogRoundDirector, Warning,
				TEXT("Round %d does not count and is played again: too many of its enemies had no way to the players or could not spawn"), Next.Round);
			break;
		case RoundCore::EventType::RoundStarted:
		case RoundCore::EventType::GameOver:
			break; // OnRep_Info tells everyone, on the server too.
		}
	}
}

void URoundDirectorComponent::HandleSpawn(const RoundCore::Event& Order)
{
	const FRoundDirectorArchetype& Kind = Archetypes[Order.Archetype];
	const FTrackedPlayer* Target = FindPlayerById(Order.Player);
	FRoundDirectorSpawn Spawn;
	Spawn.Archetype = Kind.Name;
	Spawn.EnemyClass = Kind.Class ? Kind.Class : EnemyClass;
	Spawn.Location = ToUnreal(Order.Position);
	Spawn.Rotation = Target ? FRotator(0., (Target->Location - Spawn.Location).Rotation().Yaw, 0.) : FRotator::ZeroRotator;
	Spawn.Health = float(Order.Health);
	Spawn.Speed = float(Order.Speed);
	Spawn.Round = Order.Round;
	Spawn.Special = SpecialName(Order.Index);
	Spawn.Target = Target ? Target->State.Get() : nullptr;
	Spawn.bInView = Order.Tier >= RoundCore::SpawnTier::Visible;

	AActor* Enemy = SpawnEnemy(Spawn);
	if (!IsValid(Enemy))
	{
		UE_CLOG(!Spawn.EnemyClass, LogRoundDirector, Warning, TEXT("The archetype %s has no class, and EnemyClass is empty"),
			*Spawn.Archetype.ToString());
		Director.SpawnFailed(Order.Enemy);
		return;
	}
	if (!Director.ConfirmSpawn(Order.Enemy))
	{
		RemoveEnemy(Enemy); // The match was stopped or restarted while it spawned.
		return;
	}
	if (const ACharacter* Character = Cast<ACharacter>(Enemy); Character && Character->GetCharacterMovement())
	{
		Character->GetCharacterMovement()->MaxWalkSpeed = Spawn.Speed;
	}
	if (const int32 Old = FindEnemy(Enemy); Old != INDEX_NONE)
	{
		Director.EnemyLost(Untrack(Old).Id); // A pool handed out an enemy whose death nobody reported.
	}
	FTrackedEnemy Tracked;
	Tracked.Id = Order.Enemy;
	Tracked.Actor = TObjectKey<AActor>(Enemy);
	Tracked.Location = Enemy->GetActorLocation();
	Enemies.Add(Tracked);
	Enemy->OnTakeAnyDamage.AddUniqueDynamic(this, &URoundDirectorComponent::HandleEnemyDamage);
	Enemy->OnEndPlay.AddUniqueDynamic(this, &URoundDirectorComponent::HandleEnemyEndPlay);
	OnEnemySpawned.Broadcast(Enemy, Spawn);
}

void URoundDirectorComponent::HandleDrop(const RoundCore::Event& Dropped)
{
	const FRoundDirectorDrop Drop = Drops[Dropped.Index];
	const FVector Location = ToUnreal(Dropped.Position);
	AActor* Spawned = nullptr;
	if (UClass* Class = Drop.Class)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Spawned = GetWorld()->SpawnActor<AActor>(Class, Location, FRotator::ZeroRotator, Params);
		if (Spawned && DropLifeSeconds > 0.f)
		{
			Spawned->SetLifeSpan(DropLifeSeconds);
		}
	}
	const FTrackedPlayer* Killer = FindPlayerById(Dropped.Player);
	OnDrop.Broadcast(Drop.Name, Location, Killer ? Killer->State.Get() : nullptr, Spawned);
}

// ---------------------------------------------------------------- replicated info

FName URoundDirectorComponent::SpecialName(int32 Index) const
{
	return SpecialNames.IsValidIndex(Index) ? SpecialNames[Index] : NAME_None;
}

void URoundDirectorComponent::PublishInfo()
{
	FRoundDirectorInfo New;
	New.Phase = ERoundDirectorPhase(Director.GetPhase());
	New.Result = ERoundDirectorResult(Director.GetMatchEnd());
	New.Round = Director.GetRound();
	New.Special = SpecialName(Director.GetSpecial());
	New.NextSpecial = SpecialName(Director.GetNextSpecial());
	New.EnemiesRemaining = Director.GetLedger().Remaining();
	New.EnemiesKilled = Director.GetLedger().Killed;
	New.bPlayAgain = Director.WillRepeat();
	if (Director.GetTimeLeft() > 0.)
	{
		// Small differences are rounding. Keeping the old value saves an update every tick.
		const float EndsAt = float(GetWorld()->GetTimeSeconds() + Director.GetTimeLeft());
		New.CountdownEndsAt = FMath::Abs(EndsAt - Info.CountdownEndsAt) < 0.5f ? Info.CountdownEndsAt : EndsAt;
	}
	if (New == Info)
	{
		return;
	}
	const FRoundDirectorInfo Before = Info;
	Info = New;
	OnRep_Info(Before); // Unreal calls this on clients only, so the server calls it itself.
}

void URoundDirectorComponent::OnRep_Info(const FRoundDirectorInfo& Before)
{
	// Handlers may change the match, so work on what is true now.
	const FRoundDirectorInfo Now = Info;
	const bool bWasActive = Before.Phase == ERoundDirectorPhase::Active;
	const bool bIsActive = Now.Phase == ERoundDirectorPhase::Active;
	const bool bOtherRound = Now.Round != Before.Round;
	OnInfoChanged.Broadcast(Now);
	if (bWasActive && ((Now.Phase == ERoundDirectorPhase::Intermission && !Now.bPlayAgain) ||
		Now.Result == ERoundDirectorResult::Completed || (bIsActive && bOtherRound)))
	{
		OnRoundEnded.Broadcast(Before.Round, Before.Special);
	}
	if (bIsActive && (!bWasActive || bOtherRound))
	{
		OnRoundStarted.Broadcast(Now.Round, Now.Special);
	}
	if (!Now.NextSpecial.IsNone() && (Before.NextSpecial.IsNone() || bOtherRound))
	{
		OnSpecialRoundAnnounced.Broadcast(Now.Round + 1, Now.NextSpecial);
	}
	if (Now.Phase == ERoundDirectorPhase::GameOver && Before.Phase != ERoundDirectorPhase::GameOver)
	{
		OnGameOver.Broadcast(Now.Round, Now.Result);
	}
}

float URoundDirectorComponent::GetCountdown() const
{
	const AGameStateBase* GameState = FindGameState();
	return GameState && Info.CountdownEndsAt > 0.f
		? FMath::Max(0.f, float(Info.CountdownEndsAt - GameState->GetServerWorldTimeSeconds())) : 0.f;
}

void URoundDirectorComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(URoundDirectorComponent, Info);
}

// ---------------------------------------------------------------- report

FString URoundDirectorComponent::GetReport() const
{
	const UEnum* Phases = StaticEnum<ERoundDirectorPhase>();
	FString Text = FString::Printf(TEXT("phase %s, round %d, special %s, next %s, countdown %.1f s\n"),
		*Phases->GetNameStringByValue(int64(Info.Phase)), Info.Round, *Info.Special.ToString(), *Info.NextSpecial.ToString(), GetCountdown());
	if (!HasServerAuthority())
	{
		Text.Appendf(TEXT("client: %d enemies remaining, %d killed\n"), Info.EnemiesRemaining, Info.EnemiesKilled);
		return Text;
	}
	const RoundCore::RoundLedger& Ledger = Director.GetLedger();
	Text.Appendf(TEXT("enemies: total %d = owed %d + pending %d + alive %d + killed %d + refunded %d; %d replaced; limit %d alive\n"),
		Ledger.Total, Ledger.Owed, Ledger.Pending, Ledger.Alive, Ledger.Killed, Ledger.Refunded, Ledger.Recycled, Director.GetConcurrentLimit());
	Text.Appendf(TEXT("spawn points: %d in the level, %d from the navigation mesh, %d closed zones\n"),
		LevelPoints.Num(), NavMeshPoints.Num(), int32(Director.Points().GetClosedZones().size()));
	const TCHAR* Conditions[] = {TEXT("absent"), TEXT("fighting"), TEXT("down"), TEXT("dead"), TEXT("spectating")};
	const TCHAR* Paces[] = {TEXT("build-up"), TEXT("peak"), TEXT("relief")};
	for (const FTrackedPlayer& Player : Players)
	{
		const RoundCore::Director::PlayerReport Report = Director.GetPlayer(Player.Id);
		const APlayerState* State = Player.State.Get();
		Text.Appendf(TEXT("%s: %s, intensity %.2f, %s at %.0f%% speed, %d enemies, %d spawned, no usable spawn point for %.0f s\n"),
			State ? *State->GetPlayerName() : TEXT("?"), Conditions[int32(Report.Condition)], Report.Intensity, Paces[int32(Report.Pace)],
			Report.SpawnRate * 100., Report.Enemies, Report.Spawned, Report.BlockedSeconds);
	}
	return Text;
}

#if !UE_BUILD_SHIPPING
namespace
{
void LogReport(const TArray<FString>& Args, UWorld* World)
{
	const URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(World);
	const URoundDirectorComponent* Component = Registry ? Registry->GetDirector() : nullptr;
	UE_LOG(LogRoundDirector, Display, TEXT("%s"), Component ? *Component->GetReport() : TEXT("no round director in this world"));
}

void SkipTo(const TArray<FString>& Args, UWorld* World)
{
	const URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(World);
	URoundDirectorComponent* Component = Registry ? Registry->GetDirector() : nullptr;
	if (!Component || Args.Num() != 1 || !Component->SkipToRound(FCString::Atoi(*Args[0])))
	{
		UE_LOG(LogRoundDirector, Display, TEXT("Needs one round number and a running match on the server"));
	}
}

FAutoConsoleCommandWithWorldAndArgs ReportCommand(TEXT("RoundDirector.Report"), TEXT("Logs everything the round director knows."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&LogReport));
FAutoConsoleCommandWithWorldAndArgs SkipCommand(TEXT("RoundDirector.SkipTo"), TEXT("Goes to the given round. Server only."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&SkipTo));
}
#endif
