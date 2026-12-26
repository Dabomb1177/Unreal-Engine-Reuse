#include "HordeNavSubsystem.h"

#include "Async/Async.h"
#include "DrawDebugHelpers.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "HordeNavAgentComponent.h"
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
constexpr double MovementCheckEvery = 0.5;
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
	Stats.Cells = Horde.Map() ? Horde.Map()->CellCount() : 0;
	Stats.Agents = Agents.Num();
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		Stats.AgentsWithoutRoute += Agent->State == EHordeNavState::NoRoute;
	}
	Stats.Targets = Targets.Num();
	Stats.TickMs = TickMs;
	return Stats;
}

// ---------------------------------------------------------------- targets

UHordeNavSubsystem::FTarget* UHordeNavSubsystem::FindTarget(const AActor* Actor)
{
	return Targets.FindByPredicate([Actor](const FTarget& T) { return T.Actor.Get() == Actor; });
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
		Target->Handle = Horde.AddGoal(ToCore(Actor->GetActorLocation()));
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
	FTarget* Target = Actor ? FindTarget(Actor) : nullptr;
	if (Target)
	{
		Target->bEnabled = bEnabled;
		Horde.SetGoal(Target->Handle, bEnabled, Target->Appeal);
	}
}

int32 UHordeNavSubsystem::GetPursuerCount(const AActor* Actor) const
{
	const FTarget* Target = Actor ? Targets.FindByPredicate([Actor](const FTarget& T) { return T.Actor.Get() == Actor; }) : nullptr;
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
	const UHordeNavSettings& Settings = *GetDefault<UHordeNavSettings>();
	if (ReadAt >= 0 && GetWorld()->GetTimeSeconds() >= ReadAt && !Reader && !Build)
	{
		UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
		ANavigationData* Data = Navigation ? Navigation->GetDefaultNavDataInstance() : nullptr;
		ReadAt = GetWorld()->GetTimeSeconds() + 1;
		if (Data)
		{
			ReadAt = -1;
			Navigation->OnNavigationGenerationFinishedDelegate.AddUniqueDynamic(this, &UHordeNavSubsystem::HandleNavigationGenerated);
			ToCore(Data->GetBounds().GetCenter());
			Reader = MakeShared<FHordeNavReader>(*Data, Origin, Settings.CellSize);
			ImportNavLinkProxies();
		}
		else if (!bWarnedNoMesh && Agents.Num() > 0)
		{
			UE_LOG(LogHordeNav, Warning, TEXT("No navigation mesh yet. Agents wait. Does the level have a Nav Mesh Bounds Volume?"));
			bWarnedNoMesh = true;
		}
	}
	if (Reader && !Reader->IsValid())
	{
		Reader.Reset();
		ReadAt = GetWorld()->GetTimeSeconds() + ReadDelay;
	}
	if (Reader && Reader->Advance(Settings.ReadMsPerTick / 1000))
	{
		Build = MakeShared<FHordeNavBuild>();
		Build->Config.CellSize = Settings.CellSize;
		Build->Config.Inset = Reader->Inset;
		Build->Polygons = MoveTemp(Reader->Polygons);
		Reader.Reset();
		AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [Work = Build] { Work->Run(); });
	}
	if (Build && Build->bDone)
	{
		UseSurface(MoveTemp(Build->Result));
		Build.Reset();
	}
}

void UHordeNavSubsystem::UseSurface(std::unique_ptr<hordenav::Graph> Map)
{
	if (!Map || Map->CellCount() == 0)
	{
		UE_LOG(LogHordeNav, Warning, TEXT("The navigation mesh is empty. Agents keep the surface they had."));
		return;
	}
	UE_LOG(LogHordeNav, Log, TEXT("Surface read: %d cells"), Map->CellCount());
	Horde.SetGraph(MoveTemp(Map));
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
	Reader.Reset();
	Build.Reset();
	UseSurface(hordenav::Graph::Build(Input, Config));
}

void UHordeNavSubsystem::ImportNavLinkProxies()
{
	for (const uint32 Handle : ImportedLinks)
	{
		Horde.RemoveCrossing(Handle);
	}
	ImportedLinks.Reset();
	if (!GetDefault<UHordeNavSettings>()->bUseNavLinkProxies)
	{
		return;
	}
	for (TActorIterator<ANavLinkProxy> It(GetWorld()); It; ++It)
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
			ImportedLinks.Add(Horde.AddCrossing(Way));
		}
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
	Agent.Handle = Horde.AddAgent(Setup);
	if (!Agent.Handle)
	{
		UE_LOG(LogHordeNav, Error, TEXT("%s cannot join the horde: its collision radius is %.1f"), *Agent.Pawn->GetName(), Setup.Radius);
		return;
	}
	Horde.HoldAgent(Agent.Handle, Agent.bHeld);
	Agents.Add(&Agent);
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
	AdvanceSurface();
	SyncTargets();
	for (const UHordeNavAgentComponent* Agent : Agents)
	{
		const FVector Velocity = Agent->Pawn->GetVelocity();
		Horde.MoveAgent(Agent->Handle, ToCore(Agent->Pawn->GetNavAgentLocation()), {static_cast<float>(Velocity.X), static_cast<float>(Velocity.Y)});
		if (const UPawnMovementComponent* Movement = Agent->Pawn->GetMovementComponent())
		{
			Horde.SetSpeed(Agent->Handle, Movement->GetMaxSpeed());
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
		Move.End = ToWorld(Start.To);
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
	if (Agent.Crossing.bActive)
	{
		if (Now != hordenav::AgentState::Crossing)
		{
			Agent.EndCrossing(); // Nobody finished it in time.
		}
		else if (Agent.AdvanceCrossing(DeltaTime))
		{
			Agent.FinishCrossing();
		}
		return;
	}
	const EHordeNavState Before = Agent.State;
	Agent.State = static_cast<EHordeNavState>(Now);
	const hordenav::Vec2 Velocity = Horde.Velocity(Agent.Handle);
	Agent.Drive(FVector(Velocity.X, Velocity.Y, 0), DeltaTime);
	if (GetWorld()->GetTimeSeconds() >= Agent.NextMovementCheck)
	{
		Agent.NextMovementCheck = GetWorld()->GetTimeSeconds() + MovementCheckEvery;
		Agent.StopOtherMovement();
	}
	if ((Before == EHordeNavState::InReach) != (Agent.State == EHordeNavState::InReach))
	{
		Agent.OnReachChanged.Broadcast(Agent.State == EHordeNavState::InReach);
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
