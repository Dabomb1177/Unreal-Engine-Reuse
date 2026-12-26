#include "HordeNavSubsystem.h"

#include "Async/Async.h"
#include "CollisionQueryParams.h"
#include "Components/PrimitiveComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "HordeNavAgentComponent.h"
#include "HordeNavDoorComponent.h"
#include "HordeNavLinkComponent.h"
#include "HordeNavReader.h"
#include "HordeNavSettings.h"
#include "Navigation/NavLinkProxy.h"
#include "NavigationSystem.h"
#include "Stats/Stats.h"

using namespace reuse;

DEFINE_LOG_CATEGORY(LogHordeNav);

namespace
{
TAutoConsoleVariable<int32> DebugVariable(TEXT("Reuse.HordeNav.Debug"), 0,
	TEXT("1: agents, where they are heading and where they get stuck. 2: also the cells near the first target. On the server or a listen host."), ECVF_Cheat);

/** Reading starts this long after the last change, because changes come in groups. */
constexpr double ReadDelay = 0.5;
constexpr double FollowEvery = 0.5;
/** A mesh that changes while it is read is read again, but not for ever. */
constexpr int32 MostTornReads = 4;
constexpr int32 MostComplaints = 8;

static_assert(static_cast<int32>(EHordeNavState::Idle) == static_cast<int32>(hordenav::AgentState::Idle));
static_assert(static_cast<int32>(EHordeNavState::InReach) == static_cast<int32>(hordenav::AgentState::InReach));
static_assert(static_cast<int32>(EHordeNavState::Crossing) == static_cast<int32>(hordenav::AgentState::Crossing));
static_assert(static_cast<int32>(EHordeNavState::OutOfReach) == static_cast<int32>(hordenav::AgentState::OutOfReach));
}

FName UHordeNavSettings::GetCategoryName() const
{
	return TEXT("Game");
}

// ---------------------------------------------------------------- life

UHordeNavSubsystem* UHordeNavSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UHordeNavSubsystem>() : nullptr;
}

bool UHordeNavSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

bool UHordeNavSubsystem::IsServer() const
{
	return GetWorld()->GetNetMode() != NM_Client;
}

TStatId UHordeNavSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UHordeNavSubsystem, STATGROUP_Tickables);
}

void UHordeNavSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const UHordeNavSettings& Settings = *GetDefault<UHordeNavSettings>();
	hordenav::HordeConfig Config;
	Config.WallMargin = Settings.WallMargin;
	Config.LaneSpread = Settings.LaneSpread;
	Config.EngageDistance = Settings.EngageDistance;
	Config.SurroundDistance = Settings.SurroundDistance;
	Config.PlaceSpacing = Settings.PlaceSpacing;
	Config.ReachHeight = Settings.ReachHeight;
	Config.SwitchAdvantage = Settings.SwitchAdvantage;
	Config.SwitchDelay = Settings.SwitchDelay;
	Config.Sharing = Settings.Sharing;
	Config.Congestion = Settings.Congestion;
	Config.bSharedField = Settings.bSharedField;
	Config.CrossingTimeout = Settings.CrossingTimeout;
	Horde.Configure(Config);
	FWorldDelegates::LevelAddedToWorld.AddUObject(this, &UHordeNavSubsystem::HandleLevelChange);
	FWorldDelegates::LevelRemovedFromWorld.AddUObject(this, &UHordeNavSubsystem::HandleLevelChange);
}

void UHordeNavSubsystem::Deinitialize()
{
	FWorldDelegates::LevelAddedToWorld.RemoveAll(this);
	FWorldDelegates::LevelRemovedFromWorld.RemoveAll(this);
	Super::Deinitialize();
}

hordenav::Vec3 UHordeNavSubsystem::ToCore(const FVector& V)
{
	if (!bHasOrigin)
	{
		Origin = V;
		bHasOrigin = true;
	}
	return {static_cast<float>(V.X - Origin.X), static_cast<float>(V.Y - Origin.Y), static_cast<float>(V.Z - Origin.Z)};
}

FVector UHordeNavSubsystem::ToWorld(const hordenav::Vec3& V) const
{
	return Origin + FVector(V.X, V.Y, V.Z);
}

FHordeNavStats UHordeNavSubsystem::GetStats() const
{
	FHordeNavStats Stats;
	Stats.bReady = IsReady();
	Stats.bRebuilding = Reader.IsValid() || Build.IsValid() || Horde.IsChangingGraph();
	Stats.bSampled = bSample;
	Stats.Cells = Horde.Map() ? Horde.Map()->CellCount() : 0;
	Stats.Agents = Agents.Num();
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		Stats.AgentsWithoutRoute += Agent->State == EHordeNavState::NoRoute;
		Stats.AgentsOutOfReach += Agent->State == EHordeNavState::OutOfReach;
	}
	Stats.Targets = Targets.Num();
	Stats.TickMs = TickMs;
	return Stats;
}

// ---------------------------------------------------------------- targets

UHordeNavSubsystem::FTarget* UHordeNavSubsystem::FindTarget(const AActor* Actor)
{
	return Actor ? Targets.FindByPredicate([Actor](const FTarget& T) { return T.Actor.Get() == Actor; }) : nullptr;
}

const UHordeNavSubsystem::FTarget* UHordeNavSubsystem::FindTarget(const AActor* Actor) const
{
	return Actor ? Targets.FindByPredicate([Actor](const FTarget& T) { return T.Actor.Get() == Actor; }) : nullptr;
}

void UHordeNavSubsystem::AddTarget(AActor* Actor, float Appeal)
{
	if (!IsValid(Actor) || !IsServer())
	{
		return;
	}
	FTarget* Target = FindTarget(Actor);
	if (!Target)
	{
		Target = &Targets.AddDefaulted_GetRef();
		Target->Actor = Actor;
		Target->Handle = Horde.AddGoal(ToCore(Actor->GetActorLocation()), Actor->GetSimpleCollisionRadius());
	}
	Target->Appeal = Appeal;
	Horde.SetGoal(Target->Handle, Target->bEnabled, Appeal);
}

void UHordeNavSubsystem::RemoveTarget(AActor* Actor)
{
	const int32 Index = Targets.IndexOfByPredicate([Actor](const FTarget& T) { return T.Actor.Get() == Actor; });
	if (Actor && Index != INDEX_NONE)
	{
		Horde.RemoveGoal(Targets[Index].Handle);
		Targets.RemoveAtSwap(Index);
	}
}

void UHordeNavSubsystem::SetTargetEnabled(AActor* Actor, bool bEnabled)
{
	SyncTargets(); // A player who has just spawned.
	if (FTarget* Target = FindTarget(Actor))
	{
		Target->bEnabled = bEnabled;
		Horde.SetGoal(Target->Handle, bEnabled, Target->Appeal);
	}
	else if (Actor && IsServer())
	{
		UE_LOG(LogHordeNav, Warning, TEXT("Set Target Enabled: %s is no target. Players are targets once they possess a pawn; others need Add Target."), *Actor->GetName());
	}
}

float UHordeNavSubsystem::GetSecondsOutOfReach(const AActor* Actor) const
{
	const FTarget* Target = FindTarget(Actor);
	return Target ? Horde.SafeFor(Target->Handle) : 0.f;
}

int32 UHordeNavSubsystem::GetPursuerCount(const AActor* Actor) const
{
	const FTarget* Target = FindTarget(Actor);
	return Target ? Horde.Pursuers(Target->Handle) : 0;
}

void UHordeNavSubsystem::SyncTargets()
{
	const AGameStateBase* Game = GetWorld()->GetGameState();
	if (Game && IsServer() && GetDefault<UHordeNavSettings>()->bTargetPlayers)
	{
		for (const APlayerState* Player : Game->PlayerArray)
		{
			APawn* Pawn = Player ? Player->GetPawn() : nullptr;
			// AI controllers can have a player state too. Agents do not chase each other.
			if (IsValid(Pawn) && !FindTarget(Pawn) && !Pawn->FindComponentByClass<UHordeNavAgentComponent>())
			{
				AddTarget(Pawn);
				FindTarget(Pawn)->bPlayer = true;
			}
		}
	}
	for (int32 I = Targets.Num() - 1; I >= 0; --I)
	{
		const AActor* Actor = Targets[I].Actor.Get();
		const APawn* Pawn = Cast<APawn>(Actor);
		if (!Actor || (Targets[I].bPlayer && !Pawn->GetPlayerState()))
		{
			Horde.RemoveGoal(Targets[I].Handle);
			Targets.RemoveAtSwap(I);
			continue;
		}
		Horde.MoveGoal(Targets[I].Handle, ToCore(Pawn ? Pawn->GetNavAgentLocation() : Actor->GetActorLocation()));
		// Nobody walks into someone they are after. But where the game lets pawns pass a downed player, no horde should stop.
		const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Actor->GetRootComponent());
		Horde.SetSolid(Targets[I].Handle, Targets[I].bEnabled || !Body || (Body->GetCollisionEnabled() != ECollisionEnabled::NoCollision
			&& Body->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block));
	}
}

// ---------------------------------------------------------------- surface

void UHordeNavSubsystem::RebuildSurface()
{
	ReadAt = GetWorld()->GetTimeSeconds();
}

void UHordeNavSubsystem::HandleNavigationGenerated(ANavigationData* Data)
{
	// A mesh that never stops changing is still read every now and then.
	ReadAt = ReadAt < 0 ? GetWorld()->GetTimeSeconds() + ReadDelay : ReadAt;
}

void UHordeNavSubsystem::HandleLevelChange(ULevel* Level, UWorld* World)
{
	if (World == GetWorld())
	{
		HandleNavigationGenerated(nullptr);
	}
}

void UHordeNavSubsystem::AdvanceSurface()
{
	if (bOwnSurface)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (ReadAt >= 0 && Now >= ReadAt && !Reader && !Build)
	{
		BeginReading();
	}
	if (Reader && !Reader->IsValid())
	{
		Reader.Reset();
		ReadAt = Now + ReadDelay;
	}
	const UHordeNavSettings& Settings = *GetDefault<UHordeNavSettings>();
	if (Reader && Reader->Advance(Settings.ReadMsPerTick / 1000))
	{
		if (Reader->IsTorn() && ++TornReads < MostTornReads)
		{
			Reader.Reset();
			ReadAt = Now + ReadDelay;
			return;
		}
		TornReads = 0;
		Build = MakeShared<FHordeNavBuild>();
		Build->Config.CellSize = Settings.CellSize;
		Build->Config.Inset = Reader->Inset;
		Build->Known = Horde.Map() ? Fingerprint : 0;
		Build->Surface = MoveTemp(Reader->Surface);
		Reader.Reset();
		AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [Work = Build] { Work->Run(); });
	}
	if (Build && Build->bDone)
	{
		FinishReading();
	}
}

void UHordeNavSubsystem::BeginReading()
{
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	ANavigationData* Data = Navigation ? Navigation->GetDefaultNavDataInstance() : nullptr;
	if (!Data)
	{
		ReadAt = GetWorld()->GetTimeSeconds() + 1;
		if (!bWarnedNoMesh && Agents.Num() > 0)
		{
			UE_LOG(LogHordeNav, Warning, TEXT("No navigation mesh yet. Agents wait. Does the level have a Nav Mesh Bounds Volume?"));
			bWarnedNoMesh = true;
		}
		return;
	}
	ReadAt = -1;
	Navigation->OnNavigationGenerationFinishedDelegate.AddUniqueDynamic(this, &UHordeNavSubsystem::HandleNavigationGenerated);
	ToCore(Data->GetBounds().GetCenter());
	NavigationRadius = Data->GetConfig().AgentRadius;
	Reader = MakeShared<FHordeNavReader>(*Data, Origin, GetDefault<UHordeNavSettings>()->CellSize, bSample);
	ImportNavLinkProxies();
}

void UHordeNavSubsystem::FinishReading()
{
	const TSharedPtr<FHordeNavBuild> Done = Build;
	Build.Reset();
	if (Done->Fingerprint == Done->Known && Done->Known != 0)
	{
		OnSurfaceReady.Broadcast(); // Nothing that matters has changed, so the graph stays.
		return;
	}
	const FString Problem = Examine(Done->Result.get(), Done->Stats);
	if (!Problem.IsEmpty() && !bSample)
	{
		UE_LOG(LogHordeNav, Error, TEXT("The polygons read from the navigation mesh make no sense: %s. It is sampled on a grid instead, which is slower to read and coarser. This is a fault of the plugin, not of the level."), *Problem);
		bSample = true;
		ReadAt = GetWorld()->GetTimeSeconds();
		return;
	}
	if (!Problem.IsEmpty())
	{
		UE_LOG(LogHordeNav, Error, TEXT("The navigation mesh makes no sense even when it is sampled: %s. Agents may go wrong ways."), *Problem);
	}
	if (!Done->Result)
	{
		if (!bWarnedNoMesh)
		{
			UE_LOG(LogHordeNav, Warning, TEXT("The navigation mesh is empty. Agents %s. Build paths, and look at it with P in the editor."), IsReady() ? TEXT("keep the surface they had") : TEXT("wait"));
			bWarnedNoMesh = true;
		}
		ReadAt = ReadAt < 0 ? GetWorld()->GetTimeSeconds() + 5 : ReadAt;
		return;
	}
	Fingerprint = Done->Fingerprint;
	UE_LOG(LogHordeNav, Log, TEXT("Surface read: %d cells, %.0f square metres in %d parts, the largest %.0f. Parts are connected only by doors and links."),
		Done->Result->CellCount(), Done->Stats.Area, Done->Stats.Islands, Done->Stats.LargestIsland);
	UseSurface(MoveTemp(Done->Result));
}

bool UHordeNavSubsystem::AnyoneIsOnNavigation() const
{
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	const auto IsOn = [&](const FVector& Feet)
	{
		FNavLocation Found;
		return Navigation && Navigation->ProjectPointToNavigation(Feet, Found, FVector(30, 30, 100), Navigation->GetDefaultNavDataInstance());
	};
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		if (IsOn(Agent->Pawn->GetNavAgentLocation()))
		{
			return true;
		}
	}
	for (const FTarget& Target : Targets)
	{
		if (Target.Actor.IsValid() && IsOn(Target.Actor->GetActorLocation()))
		{
			return true;
		}
	}
	return false;
}

FString UHordeNavSubsystem::Examine(const hordenav::Graph* Map, const hordenav::BuildStats& Stats) const
{
	if (Stats.PolygonsUsed + Stats.PolygonsIgnored + Stats.PolygonsRejected == 0)
	{
		return AnyoneIsOnNavigation() ? FString(TEXT("none were found, though the navigation system finds ground under somebody's feet")) : FString();
	}
	if (const char* Nonsense = hordenav::FindNonsense(Stats))
	{
		// A mesh of a few scraps is not worth more than one line in the log.
		return Stats.PolygonsRejected == 0 && Stats.PairsWithoutEdge == 0 && !AnyoneIsOnNavigation() ? FString() : FString(ANSI_TO_TCHAR(Nonsense));
	}
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	if (!Map || !Navigation || ReadAt >= 0)
	{
		return FString(); // It has changed again already, so comparing says nothing.
	}
	ANavigationData* Data = Navigation->GetDefaultNavDataInstance();
	FNavLocation Found;

	// Places that were read, asked from the navigation system.
	constexpr int32 Most = 60;
	int32 Asked = 0, Missing = 0;
	for (int32 I = 0; I < FMath::Min(Most, Map->CellCount()); ++I, ++Asked)
	{
		const int32 Cell = static_cast<int32>(static_cast<int64>(I) * Map->CellCount() / FMath::Min(Most, Map->CellCount()));
		Missing += !Navigation->ProjectPointToNavigation(ToWorld(Map->Position(Cell)), Found, FVector(50, 50, 80), Data);
	}
	if (Missing > Asked / 4)
	{
		return FString::Printf(TEXT("%d of %d places on them are not on the navigation mesh"), Missing, Asked);
	}

	// And the other way round: where somebody stands.
	Asked = Missing = 0;
	const auto Compare = [&](const FVector& Feet)
	{
		if (Asked < Most && Navigation->ProjectPointToNavigation(Feet, Found, FVector(30, 30, 100), Data))
		{
			const FVector Local = Found.Location - Origin;
			const hordenav::Vec3 At{static_cast<float>(Local.X), static_cast<float>(Local.Y), static_cast<float>(Local.Z)};
			const int32 Cell = Map->Locate(At, 200);
			const hordenav::Vec3 Inside = Cell == hordenav::NoIndex ? hordenav::Vec3{} : Map->PullInside(At, Cell);
			++Asked;
			Missing += Cell == hordenav::NoIndex || (Inside.Flat() - At.Flat()).Length() > 50;
		}
	};
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		Compare(Agent->Pawn->GetNavAgentLocation());
	}
	for (const FTarget& Target : Targets)
	{
		if (Target.Actor.IsValid())
		{
			Compare(Target.Actor->GetActorLocation());
		}
	}
	return Missing > 1 && Missing > Asked / 2 ? FString::Printf(TEXT("%d of %d players and agents stand on the navigation mesh, but not on them"), Missing, Asked) : FString();
}

void UHordeNavSubsystem::UseSurface(std::unique_ptr<hordenav::Graph> Map)
{
	Horde.SetGraph(MoveTemp(Map));
	for (const TWeakObjectPtr<UHordeNavDoorComponent>& Door : Doors)
	{
		if (Door.IsValid() && !Door->IsConnected() && !Door->bWarned)
		{
			UE_LOG(LogHordeNav, Warning, TEXT("Door %s has no walkable ground close to it on both sides, so it does nothing. Its box should fill the opening."), *Door->GetOwner()->GetName());
			Door->bWarned = true;
		}
	}
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		CheckKind(*Agent);
	}
	OnSurfaceReady.Broadcast();
}

void UHordeNavSubsystem::SetSurface(const TArray<TArray<FVector>>& Polygons, const TArray<TArray<int32>>& Neighbors, float AgentRadius)
{
	std::vector<hordenav::Polygon> Input(Polygons.Num());
	for (int32 I = 0; I < Polygons.Num(); ++I)
	{
		for (const FVector& Point : Polygons[I])
		{
			Input[I].Points.push_back(ToCore(Point));
		}
		if (Neighbors.IsValidIndex(I))
		{
			Input[I].Neighbors.assign(Neighbors[I].GetData(), Neighbors[I].GetData() + Neighbors[I].Num());
		}
	}
	hordenav::GraphConfig Config;
	Config.CellSize = GetDefault<UHordeNavSettings>()->CellSize;
	Config.Inset = AgentRadius;
	bOwnSurface = true;
	NavigationRadius = AgentRadius;
	Reader.Reset();
	Build.Reset();
	std::unique_ptr<hordenav::Graph> Map = hordenav::Graph::Build(Input, Config);
	if (!Map)
	{
		UE_LOG(LogHordeNav, Error, TEXT("Set Surface: none of the %d polygons can be used"), Polygons.Num());
		return;
	}
	UseSurface(MoveTemp(Map));
}

void UHordeNavSubsystem::FollowMovedParts()
{
	if (GetWorld()->GetTimeSeconds() < NextFollow)
	{
		return;
	}
	NextFollow = GetWorld()->GetTimeSeconds() + FollowEvery;
	Doors.RemoveAllSwap([](const TWeakObjectPtr<UHordeNavDoorComponent>& Door) { return !Door.IsValid(); });
	for (const TWeakObjectPtr<UHordeNavDoorComponent>& Door : Doors)
	{
		Door->Follow();
	}
	TArray<TWeakObjectPtr<UHordeNavLinkComponent>> All;
	Links.GenerateValueArray(All); // Links that follow change the map.
	for (const TWeakObjectPtr<UHordeNavLinkComponent>& Link : All)
	{
		if (Link.IsValid())
		{
			Link->Follow();
		}
	}
}

void UHordeNavSubsystem::ImportNavLinkProxies()
{
	std::vector<hordenav::Crossing> Ways;
	TArray<FVector> Ends;
	for (TActorIterator<ANavLinkProxy> It(GetWorld()); It && GetDefault<UHordeNavSettings>()->bUseNavLinkProxies; ++It)
	{
		for (const FNavigationLink& Link : It->PointLinks)
		{
			const bool bBackward = Link.Direction == ENavLinkDirection::RightToLeft;
			const FVector Left = It->GetActorTransform().TransformPosition(Link.Left), Right = It->GetActorTransform().TransformPosition(Link.Right);
			const FVector From = bBackward ? Right : Left, To = bBackward ? Left : Right;
			hordenav::Crossing Way;
			Way.From = ToCore(From);
			Way.To = ToCore(To);
			Way.TwoWay = Link.Direction == ENavLinkDirection::BothWays;
			Way.Kind = To.Z < From.Z - 100 ? hordenav::LinkKind::Drop : hordenav::LinkKind::Vault;
			Ways.push_back(Way);
			Ends.Append({From, To});
		}
	}
	if (Ends == ImportedEnds)
	{
		return;
	}
	for (const uint32 Handle : ImportedLinks)
	{
		Horde.RemoveCrossing(Handle);
	}
	ImportedLinks.Reset();
	ImportedEnds = MoveTemp(Ends);
	for (const hordenav::Crossing& Way : Ways)
	{
		ImportedLinks.Add(Horde.AddCrossing(Way));
	}
}

// ---------------------------------------------------------------- agents

void UHordeNavSubsystem::Join(UHordeNavAgentComponent& Agent)
{
	hordenav::AgentSetup Setup;
	Setup.Position = ToCore(Agent.Pawn->GetNavAgentLocation());
	Setup.Radius = Agent.Pawn->GetSimpleCollisionRadius();
	const auto Allow = [&Setup](bool bCan, hordenav::LinkKind Kind)
	{
		Setup.Kinds = bCan ? Setup.Kinds : hordenav::LinkKinds(Setup.Kinds & ~hordenav::KindBit(Kind));
	};
	Allow(Agent.bCanDrop, hordenav::LinkKind::Drop);
	Allow(Agent.bCanVault, hordenav::LinkKind::Vault);
	Allow(Agent.bCanUseWindows, hordenav::LinkKind::Window);
	CheckKind(Agent);
	Agent.Handle = Horde.AddAgent(Setup);
	if (!Agent.Handle)
	{
		UE_LOG(LogHordeNav, Error, TEXT("%s cannot join the horde: its collision radius is %.1f"), *Agent.Pawn->GetName(), Setup.Radius);
		return;
	}
	Horde.HoldAgent(Agent.Handle, Agent.bHeld);
	Horde.LendAgent(Agent.Handle, Agent.bMovedByOthers);
	Agents.Add(&Agent);
}

void UHordeNavSubsystem::CheckKind(const UHordeNavAgentComponent& Agent)
{
	const FString Kind = Agent.Pawn->GetClass()->GetName();
	if (IsReady() && !CheckedKinds.Contains(Kind))
	{
		CheckedKinds.Add(Kind);
		Agent.CheckSetup(NavigationRadius);
	}
}

void UHordeNavSubsystem::Leave(UHordeNavAgentComponent& Agent)
{
	Horde.RemoveAgent(Agent.Handle);
	Agent.Handle = 0;
	Agents.RemoveSingleSwap(&Agent);
}

void UHordeNavSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!IsServer())
	{
		return;
	}
	const double Start = FPlatformTime::Seconds();
	FollowMovedParts();
	AdvanceSurface();
	SyncTargets();
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		const FVector Velocity = Agent->Pawn->GetVelocity();
		Horde.MoveAgent(Agent->Handle, ToCore(Agent->Pawn->GetNavAgentLocation()), {static_cast<float>(Velocity.X), static_cast<float>(Velocity.Y)});
		Horde.LendAgent(Agent->Handle, Agent->IsMovedByOthers());
		if (const UPawnMovementComponent* Movement = Agent->Movement)
		{
			// Characters far away may tick less often. Each step has to be safe until the next.
			Horde.SetSpeed(Agent->Handle, Movement->GetMaxSpeed(), Movement->PrimaryComponentTick.TickInterval);
		}
	}
	Horde.Tick(DeltaTime, GetDefault<UHordeNavSettings>()->RouteWorkPerTick);

	// From here on game code runs and may destroy agents. Those still to come are not skipped.
	StartCrossings();
	for (int32 I = Agents.Num() - 1; I >= 0; --I)
	{
		if (I < Agents.Num())
		{
			MoveAgent(*Agents[I], DeltaTime);
		}
	}
	TickMs = static_cast<float>((FPlatformTime::Seconds() - Start) * 1000);
	if (DebugVariable.GetValueOnGameThread() > 0)
	{
		DrawDebug();
	}
}

FVector UHordeNavSubsystem::OnFloor(const FVector& Point) const
{
	FCollisionResponseParams Floors;
	Floors.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	FHitResult Hit;
	const bool bHit = GetWorld()->LineTraceSingleByChannel(Hit, Point + FVector(0, 0, 60), Point - FVector(0, 0, 100), ECC_Pawn, FCollisionQueryParams(), Floors);
	return bHit && !Hit.bStartPenetrating ? FVector(Point.X, Point.Y, Hit.ImpactPoint.Z + 2) : Point;
}

void UHordeNavSubsystem::StartCrossings()
{
	const std::vector<hordenav::CrossingStart> Started(Horde.Started().begin(), Horde.Started().end());
	for (const hordenav::CrossingStart& Start : Started)
	{
		const TObjectPtr<UHordeNavAgentComponent>* Agent = Agents.FindByPredicate([&Start](const UHordeNavAgentComponent* A) { return A->Handle == Start.Agent; });
		if (!Agent)
		{
			continue;
		}
		UHordeNavLinkComponent* Link = Links.FindRef(Start.Crossing).Get();
		FHordeNavCrossingMove Move;
		Move.Kind = Start.Kind == hordenav::LinkKind::Drop ? EHordeNavCrossing::Drop
			: Start.Kind == hordenav::LinkKind::Vault ? EHordeNavCrossing::Vault : EHordeNavCrossing::Window;
		Move.Start = ToWorld(Start.From);
		Move.End = OnFloor(ToWorld(Start.To));
		Move.Seconds = Link ? Link->Seconds : 1.f;
		Move.Link = Link;
		APawn* Pawn = (*Agent)->Pawn;
		(*Agent)->BeginCrossing(Move, Link ? Link->ArcHeight : 60.f);
		if (Link)
		{
			Link->OnUsed.Broadcast(Pawn);
		}
	}
}

void UHordeNavSubsystem::MoveAgent(UHordeNavAgentComponent& Agent, float DeltaTime)
{
	const hordenav::AgentState Now = Horde.State(Agent.Handle);
	const EHordeNavState Before = Agent.State;
	if (Agent.Crossing.bActive)
	{
		if (Now != hordenav::AgentState::Crossing)
		{
			UE_LOG(LogHordeNav, Warning, TEXT("%s: Finish Crossing was not called in time"), *Agent.Pawn->GetName());
			Agent.EndCrossing();
		}
		else
		{
			Agent.State = EHordeNavState::Crossing;
			if (!Agent.AdvanceCrossing(ToWorld(Horde.Landing(Agent.Handle)), DeltaTime))
			{
				Agent.FinishCrossing();
			}
		}
		if (Before == EHordeNavState::InReach)
		{
			Agent.OnReachChanged.Broadcast(false);
		}
		return;
	}
	if (Agent.bPassesPawns && !Horde.Overlaps(Agent.Handle))
	{
		Agent.SetPassesPawns(false);
	}
	Agent.State = static_cast<EHordeNavState>(Now);
	const hordenav::Vec2 Velocity = Horde.Velocity(Agent.Handle);
	Agent.Drive(FVector(Velocity.X, Velocity.Y, 0), DeltaTime);
	if (!Agent.Handle)
	{
		return; // Stopping another move ran code of the game, and that took it out of the horde.
	}
	Diagnose(Agent);
	if ((Before == EHordeNavState::InReach) != (Agent.State == EHordeNavState::InReach))
	{
		Agent.OnReachChanged.Broadcast(Agent.State == EHordeNavState::InReach);
	}
}

void UHordeNavSubsystem::Diagnose(UHordeNavAgentComponent& Agent)
{
	const double Now = GetWorld()->GetTimeSeconds();
	const UCharacterMovementComponent* Walking = Cast<UCharacterMovementComponent>(Agent.Movement);
	const bool bAlone = !Agent.Pawn->GetController() && Walking && !Walking->bRunPhysicsWithNoController;
	const bool bLost = Agent.State == EHordeNavState::NoRoute;
	Agent.AloneSince = !bAlone ? -1 : Agent.AloneSince < 0 ? Now : Agent.AloneSince;
	Agent.LostSince = !bLost ? -1 : Agent.LostSince < 0 ? Now : Agent.LostSince;
	if (Complaints >= MostComplaints || (!bAlone && !bLost))
	{
		return;
	}
	constexpr double Patience = 5;
	if (bAlone && Now - Agent.AloneSince > Patience)
	{
		UE_LOG(LogHordeNav, Warning, TEXT("%s has no controller, and characters do not walk without one. Set its Auto Possess AI to Placed in World or Spawned."), *Agent.Pawn->GetName());
		Agent.AloneSince = Now + 1e6;
		++Complaints;
	}
	if (bLost && Now - Agent.LostSince > Patience)
	{
		UE_LOG(LogHordeNav, Warning, TEXT("%s at %s has no route: %s"), *Agent.Pawn->GetName(), *Agent.Pawn->GetNavAgentLocation().ToCompactString(),
			Horde.IsLost(Agent.Handle) ? TEXT("it stands too far from the navigation mesh.") : TEXT("no way leads from there to a target, nor near one."));
		Agent.LostSince = Now + 1e6;
		++Complaints;
	}
}

void UHordeNavSubsystem::DrawDebug() const
{
#if ENABLE_DRAW_DEBUG
	const UWorld* World = GetWorld();
	const FVector Up(0, 0, 20);
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		const FVector Feet = Agent->Pawn->GetNavAgentLocation() + Up;
		const FColor Color = Agent->State == EHordeNavState::NoRoute ? FColor::Red : Agent->State == EHordeNavState::InReach ? FColor::Green
			: Agent->State == EHordeNavState::OutOfReach ? FColor::Orange
			: Agent->State == EHordeNavState::Crossing ? FColor::Purple : FColor::Yellow;
		DrawDebugLine(World, Feet, ToWorld(Horde.Heading(Agent->Handle)) + Up, Color);
		DrawDebugPoint(World, Feet, 8.f, Color);
	}
	const hordenav::Graph* Map = Horde.Map();
	const AActor* Middle = Targets.Num() > 0 ? Targets[0].Actor.Get() : nullptr;
	if (DebugVariable.GetValueOnGameThread() < 2 || !Map || !Middle)
	{
		return;
	}
	for (int32 Cell = 0; Cell < Map->CellCount(); ++Cell)
	{
		const FVector At = ToWorld(Map->Position(Cell)) + Up;
		if (FVector::DistSquared(At, Middle->GetActorLocation()) > 1200.0 * 1200.0)
		{
			continue;
		}
		// Blue where walking is free, red where agents queue.
		const float Slow = FMath::Clamp((Map->Pace(Map->Zone(Cell)) - 1) / 4, 0.f, 1.f);
		const FColor Color(static_cast<uint8>(Slow * 255), 0, static_cast<uint8>((1 - Slow) * 255));
		Map->VisitFrom(Cell, [&](int32 L)
		{
			const hordenav::Link& Link = Map->GetLink(L);
			const bool bClosed = Link.Cost == hordenav::Unreachable;
			if (Link.To > Cell || Map->IsSpecial(L) || bClosed)
			{
				DrawDebugLine(World, At, ToWorld(Map->Position(Link.To)) + Up, bClosed ? FColor::Orange : Map->IsSpecial(L) ? FColor::Purple : Color);
			}
		});
	}
#endif
}
