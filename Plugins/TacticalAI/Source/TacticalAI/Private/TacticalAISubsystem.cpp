#include "TacticalAISubsystem.h"

#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/SpectatorPawn.h"
#include "HAL/IConsoleManager.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "Perception/AISense_Hearing.h"
#include "TacticalAIComponent.h"
#include "TacticalAILog.h"
#include "TacticalAISettings.h"
#include "TacticalArchetype.h"

namespace core = reuse::tacticalai;

DEFINE_LOG_CATEGORY(LogTacticalAI);

static_assert(int32(ETacticalCallout::NewLeader) + 1 == int32(core::CalloutKind::Count));

namespace
{
TAutoConsoleVariable<int32> DebugVariable(TEXT("TacticalAI.Debug"), 0,
	TEXT("Server: 1 draws what agents intend and believe, 2 also the cover they know (blue: ducking, green: standing)."));

FAutoConsoleCommandWithWorldAndArgs ExplainCommand(TEXT("TacticalAI.Explain"), TEXT("Server: writes why the agents closest to the first player do what they do. Optional: how many agents."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(World);
		const APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
		const FVector Center = Player && Player->GetPawn() ? Player->GetPawn()->GetActorLocation() : FVector::ZeroVector;
		if (Subsystem)
		{
			UE_LOG(LogTacticalAI, Display, TEXT("%s"), *Subsystem->ExplainNearest(Center, Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 3));
		}
	}));

core::Vec3 ToCore(const FVector& V) { return {V.X, V.Y, V.Z}; }
FVector ToUnreal(const core::Vec3& V) { return FVector(V.X, V.Y, V.Z); }

FVector FeetOf(const AActor& Actor) { return Actor.GetActorLocation() - FVector(0., 0., Actor.GetSimpleCollisionHalfHeight()); }

double HeightOf(const AActor& Actor)
{
	const double Height = 2. * Actor.GetSimpleCollisionHalfHeight();
	return Height > 40. ? Height : 180.;
}

/** What blocks sight, apart from characters: they move, and agents would mistake them for cover. */
class FSightQuery final : public core::WorldQuery
{
public:
	FSightQuery(const UWorld& InWorld, ECollisionChannel InChannel) : World(InWorld), Channel(InChannel), Params(SCENE_QUERY_STAT(TacticalAISight), false)
	{
		Responses.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		Responses.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
	}
	/** Also what it carries: a rifle in front of the eyes must not blind anybody. */
	void Ignore(const AActor& Actor)
	{
		Params.AddIgnoredActor(&Actor);
		TArray<AActor*> Carried;
		Actor.GetAttachedActors(Carried);
		Params.AddIgnoredActors(Carried);
	}
	virtual bool IsClear(const core::Vec3& From, const core::Vec3& To) override
	{
		return !World.LineTraceTestByChannel(ToUnreal(From), ToUnreal(To), Channel, Params, Responses);
	}

private:
	const UWorld& World;
	ECollisionChannel Channel;
	FCollisionQueryParams Params;
	FCollisionResponseParams Responses;
};

class FNavmeshQuery final : public core::GroundQuery
{
public:
	FNavmeshQuery(UNavigationSystemV1& InSystem, const ANavigationData& InData, double InSpacing) : System(InSystem), Data(InData), Spacing(InSpacing) {}
	virtual bool Project(const core::Vec3& Near, double Radius, double Height, core::Vec3& Found) override
	{
		FNavLocation Location;
		if (!System.ProjectPointToNavigation(ToUnreal(Near), Location, FVector(Radius, Radius, Height), &Data))
		{
			return false;
		}
		Found = ToCore(Location.Location);
		return true;
	}
	virtual double WalkDistance(const core::Vec3& A, const core::Vec3& B) override
	{
		const double Straight = core::Distance(A, B);
		FVector Hit;
		// A navmesh raycast ignores heights, so it could mistake a balcony for the floor below it.
		if (FMath::Abs(A.Z - B.Z) < 40. && !UNavigationSystemV1::NavigationRaycast(&System, ToUnreal(A), ToUnreal(B), Hit))
		{
			return Straight;
		}
		FPathFindingQuery Query(&System, Data, ToUnreal(A), ToUnreal(B));
		Query.SetAllowPartialPaths(false);
		Query.CostLimit = 1.1 * (2. * Straight + Spacing); // longer ways do not count as neighbours, so do not look for them
		const FPathFindingResult Result = System.FindPathSync(Query);
		return Result.IsSuccessful() && !Result.IsPartial() && Result.Path.IsValid() ? Result.Path->GetLength() : -1.;
	}

private:
	UNavigationSystemV1& System;
	const ANavigationData& Data;
	double Spacing;
};
}

// ------------------------------------------------------------------ running

UTacticalAISubsystem* UTacticalAISubsystem::Get(const UObject* InWorld)
{
	const UWorld* World = InWorld ? InWorld->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UTacticalAISubsystem>() : nullptr;
}

bool UTacticalAISubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

TStatId UTacticalAISubsystem::GetStatId() const { RETURN_QUICK_DECLARE_CYCLE_STAT(UTacticalAISubsystem, STATGROUP_Tickables); }

bool UTacticalAISubsystem::IsServer() const
{
	const UWorld* World = GetWorld();
	return World && World->GetNetMode() != NM_Client;
}

void UTacticalAISubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const UTacticalAISettings* Settings = GetDefault<UTacticalAISettings>();
	core::BattleSettings Battle;
	Battle.Map.Spacing = Settings->MapSpacing;
	Battle.Map.SightRange = Settings->MapSightRange;
	Battle.Tokens.MaxRanged = Settings->ShootersPerTarget;
	Battle.Tokens.MaxMelee = Settings->StrikersPerTarget;
	Battle.Adaptation.bEnabled = Settings->bAdapt;
	Battle.Adaptation.Strength = Settings->AdaptationStrength;
	Battle.MaxThinksPerStep = Settings->DecisionsPerStep;
	Battle.SightTraces = Settings->SightTracesPerStep;
	Battle.MapTraces = Settings->MapTracesPerStep;
	Battle.Seed = uint64(FMath::Rand()) + 1;
	Fight = core::Battle(Battle);

	core::SamplerSettings Ground;
	Ground.Radius = Settings->MapRadius;
	Ground.MaxNodes = Settings->MaxMapPoints;
	Sampler = core::WalkSampler(Ground);
}

void UTacticalAISubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (GetDefault<UTacticalAISettings>()->bHearMakeNoise && InWorld.GetNetMode() != NM_Client)
	{
		AActor::SetMakeNoiseDelegate(FMakeNoiseDelegate::CreateStatic(&UTacticalAISubsystem::HandleMakeNoise));
	}
}

void UTacticalAISubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const double Now = GetWorld()->GetTimeSeconds();
	if (!IsServer() || Agents.IsEmpty() || Now < NextUpdate)
	{
		return;
	}
	const UTacticalAISettings* Settings = GetDefault<UTacticalAISettings>();
	NextUpdate = Now + Settings->StepInterval;
	UpdateAgents();
	UpdateTargets(Now);

	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
	if (const ANavigationData* Data = Navigation ? Navigation->GetDefaultNavDataInstance() : nullptr)
	{
		FNavmeshQuery Ground(*Navigation, *Data, Settings->MapSpacing);
		Sampler.Update(Fight.Map(), Ground, Settings->NavQueriesPerStep * (Sampler.IsSpreading() ? 4 : 1));
	}
	else if (!bWarnedAboutNavmesh)
	{
		bWarnedAboutNavmesh = true;
		UE_LOG(LogTacticalAI, Warning, TEXT("There is no navmesh, so agents cannot plan any movement. Add a Nav Mesh Bounds Volume."));
	}

	FSightQuery Sight(*GetWorld(), Settings->SightChannel.GetValue());
	for (const FTarget& Each : Targets)
	{
		if (const AActor* Actor = Each.Actor.Get())
		{
			Sight.Ignore(*Actor);
		}
	}
	for (const TPair<int32, TObjectPtr<UTacticalAIComponent>>& Each : Agents)
	{
		Sight.Ignore(*Each.Value->GetOwner());
	}
	Fight.Step(Now, Sight);
	GiveOrders();
	Speak();
#if ENABLE_DRAW_DEBUG
	if (DebugVariable.GetValueOnGameThread() > 0)
	{
		DrawDebug();
	}
#endif
}

// ------------------------------------------------------------------ agents

int32 UTacticalAISubsystem::KindOf(const UTacticalArchetype& Archetype)
{
	const int32 Known = Archetypes.IndexOfByKey(&Archetype);
	if (Known != INDEX_NONE)
	{
		return Known;
	}
	TArray<FString> Problems;
	const core::Archetype Kind = Archetype.ToCore(CustomFacts, Problems);
	for (const FString& Each : Problems)
	{
		UE_LOG(LogTacticalAI, Error, TEXT("Archetype %s does not work, its agents stay idle: %s."), *Archetype.GetName(), *Each);
	}
	FKind New;
	Fight.AddArchetype(Kind); // gets the same index as in our lists
	for (const core::GoalDef& Each : Kind.Rules.Goals)
	{
		New.Goals.Add(FName(Each.Name.c_str()));
	}
	for (const core::ActionDef& Each : Kind.Rules.Actions)
	{
		New.Actions.Add(FName(Each.Name.c_str()));
	}
	Kinds.Add(MoveTemp(New));
	return Archetypes.Add(&Archetype);
}

static core::AgentInput InputOf(const UTacticalAIComponent& Agent)
{
	const APawn& Body = *Agent.GetOwner<APawn>();
	core::AgentInput Input;
	Input.Position = ToCore(FeetOf(Body));
	Input.Facing = ToCore(Body.GetActorForwardVector());
	Input.EyeHeight = Body.GetPawnViewLocation().Z - Input.Position.Z; // lower while it ducks
	Input.Health = Agent.Status.Health;
	Input.Ammo = Agent.Status.Ammo;
	Input.bHasReserve = Agent.Status.bHasReserve;
	Input.Throwables = Agent.Status.Throwables;
	Input.bDowned = Agent.Status.bDowned;
	return Input;
}

bool UTacticalAISubsystem::AddAgent(UTacticalAIComponent& Agent)
{
	if (!IsServer() || !Agent.GetOwner<APawn>())
	{
		UE_LOG(LogTacticalAI, Warning, TEXT("%s cannot fight: only a pawn on the server can."), *Agent.GetOwner()->GetName());
		return false;
	}
	const UTacticalArchetype* Kind = Agent.Archetype;
	if (!Kind)
	{
		switch (Agent.Preset)
		{
		case ETacticalPreset::Brute: Kind = GetDefault<UTacticalBrute>(); break;
		case ETacticalPreset::Stalker: Kind = GetDefault<UTacticalStalker>(); break;
		default: Kind = GetDefault<UTacticalArchetype>(); break;
		}
	}
	const int32 Index = KindOf(*Kind);
	const int32 Id = Fight.AddAgent(Index, Agent.Squad, InputOf(Agent));
	if (Id < 0)
	{
		return false;
	}
	Agent.AgentId = Id;
	Agent.Kind = Index;
	Agents.Add(Id, &Agent);
	return true;
}

void UTacticalAISubsystem::RemoveAgent(UTacticalAIComponent& Agent, bool bDied)
{
	Fight.RemoveAgent(Agent.AgentId, bDied);
	Agents.Remove(Agent.AgentId);
	Agent.AgentId = -1;
}

void UTacticalAISubsystem::UpdateAgents()
{
	Acting.Reset();
	for (const TPair<int32, TObjectPtr<UTacticalAIComponent>>& Each : Agents)
	{
		Acting.Add(Each.Value);
	}
	std::vector<core::Vec3> Around;
	Around.reserve(size_t(Acting.Num() + Targets.Num()));
	for (const TWeakObjectPtr<UTacticalAIComponent>& Each : Acting)
	{
		UTacticalAIComponent* Agent = Each.Get();
		if (!Agent || !Agent->IsInFight())
		{
			continue;
		}
		if (Agent->Status.Health <= 0.f || Agent->HasLostController())
		{
			UE_LOG(LogTacticalAI, Log, TEXT("%s counts as dead: it has no health or no controller any more."), *Agent->GetOwner()->GetName());
			Agent->Leave(true);
			continue;
		}
		if (Agent->GetOwner<APawn>()->IsPlayerControlled())
		{
			Agent->Leave(false); // a player has taken over, and is a target from now on
			continue;
		}
		core::AgentInput Input = InputOf(*Agent);
		Input.bMovedByOthers = Agent->bMovedByOthers;
		Fight.SetAgent(Agent->AgentId, Input);
		Around.push_back(Input.Position);
	}
	for (const FTarget& Each : Targets)
	{
		if (const AActor* Actor = Each.Actor.Get())
		{
			Around.push_back(ToCore(FeetOf(*Actor)));
		}
	}
	Sampler.SetSeeds(MoveTemp(Around));
}

void UTacticalAISubsystem::GiveOrders()
{
	for (const TWeakObjectPtr<UTacticalAIComponent>& Each : Acting)
	{
		UTacticalAIComponent* Agent = Each.Get();
		const core::Order* From = Agent && Agent->IsInFight() ? Fight.GetOrder(Agent->AgentId) : nullptr;
		if (!From)
		{
			continue;
		}
		const core::AgentView View = Fight.View(Agent->AgentId);
		const FTarget* Target = Targets.FindByPredicate([&](const FTarget& One) { return One.Id == From->Target; });
		AActor* Foe = Target ? Target->Actor.Get() : nullptr;
		const core::Belief* Known = View.Mind ? View.Mind->Find(From->Target) : nullptr;
		const TObjectPtr<UTacticalAIComponent>* Ally = Agents.Find(From->Ally);
		// Whoever sees the target aims at it as it is now; the others at where they believe it to be.
		const FVector LookAt = Foe && Known && Known->bVisible && From->LookAt == Known->Position
			? FeetOf(*Foe) + FVector(0., 0., 0.65 * HeightOf(*Foe)) : ToUnreal(From->LookAt) + FVector(0., 0., 115.);

		FTacticalOrder Order;
		Order.Serial = int32(From->Serial);
		Order.bActive = From->bActive;
		Order.Verb = ETacticalVerb(From->Do);
		if (From->bActive)
		{
			Order.Goal = Kinds[Agent->Kind].Goals[From->Goal];
			Order.Action = Kinds[Agent->Kind].Actions[From->Action];
		}
		Order.Target = Foe;
		Order.Ally = Ally ? (*Ally)->GetOwner() : nullptr;
		Order.AimAt = LookAt;
		Order.bMayFire = From->bMayFire;
		Order.bAimToHit = From->bAimToHit;
		Order.bMove = From->bMove;
		Order.Destination = ToUnreal(From->Destination);
		Order.bCrouch = From->bCrouch;

		FTacticalState State;
		State.bFighting = From->bActive;
		State.Role = ETacticalRole(View.Task->Task);
		State.Verb = Order.Verb;
		Agent->WayLeft = float(From->WayLeft);
		Agent->CheckAnswers(Order, View.Unanswered);
		Agent->Follow(Order, State, LookAt);
	}
}

void UTacticalAISubsystem::Speak()
{
	for (const core::Callout& Each : Fight.TakeCallouts())
	{
		if (const TObjectPtr<UTacticalAIComponent>* Speaker = Agents.Find(Each.Speaker))
		{
			(*Speaker)->MulticastCallout(ETacticalCallout(Each.Kind));
		}
	}
}

bool UTacticalAISubsystem::Tell(int32 AgentId, const AActor* Target, const FVector& Location, float Error)
{
	core::Evidence News;
	News.Enemy = FindTarget(Target);
	if (News.Enemy < 0 || Location.ContainsNaN())
	{
		return false;
	}
	News.Position = ToCore(Location);
	News.Time = GetWorld()->GetTimeSeconds();
	News.Confidence = 0.9;
	News.Error = FMath::Max(Error, 0.f);
	News.How = core::Source::Told;
	Fight.Tell(AgentId, News);
	return true;
}

// ------------------------------------------------------------------ targets

int32 UTacticalAISubsystem::IdOf(const APlayerController* Player)
{
	const int32* Known = Players.Find(Player);
	return Known ? *Known : Players.Add(Player, NextTargetId++);
}

int32 UTacticalAISubsystem::FindTarget(const AActor* Actor) const
{
	const AActor* Shooter = Actor ? Actor->GetInstigator() : nullptr;
	const FTarget* Found = Actor ? Targets.FindByPredicate([&](const FTarget& Each)
	{
		const AActor* Known = Each.Actor.Get();
		return Known && (Known == Actor || Known == Shooter);
	}) : nullptr;
	return Found ? Found->Id : -1;
}

bool UTacticalAISubsystem::AddTarget(AActor* Target)
{
	if (!Target || !IsServer())
	{
		return false;
	}
	const UTacticalAIComponent* Agent = Target->FindComponentByClass<UTacticalAIComponent>();
	if (Agent && Agent->IsInFight())
	{
		UE_LOG(LogTacticalAI, Error, TEXT("%s is an agent and cannot be a target: all agents of a world are on the same side."), *Target->GetName());
		return false;
	}
	Ignored.Remove(Target);
	const APawn* Pawn = Cast<APawn>(Target);
	const APlayerController* Player = Pawn ? Pawn->GetController<APlayerController>() : nullptr;
	const bool bKnown = Targets.ContainsByPredicate([&](const FTarget& Each) { return Each.Actor == Target; });
	if (!bKnown && !(Player && GetDefault<UTacticalAISettings>()->bPlayersAreTargets))
	{
		FTarget New;
		New.Id = Player ? IdOf(Player) : NextTargetId++;
		New.Actor = Target;
		Targets.Add(New);
	}
	return true;
}

bool UTacticalAISubsystem::RemoveTarget(AActor* Target, bool bDied)
{
	if (!Target || !IsServer())
	{
		return false;
	}
	Ignored.AddUnique(Target);
	const int32 At = Targets.IndexOfByPredicate([&](const FTarget& Each) { return Each.Actor == Target; });
	if (At != INDEX_NONE)
	{
		Fight.RemoveEnemy(Targets[At].Id, bDied);
		Targets.RemoveAt(At);
	}
	return true;
}

bool UTacticalAISubsystem::SetTargetHidden(AActor* Target, bool bHidden)
{
	if (!Target || !IsServer())
	{
		return false;
	}
	const auto IsIt = [Target](const FTarget& Each) { return Each.Actor == Target; };
	if (!Targets.ContainsByPredicate(IsIt))
	{
		UpdateTargets(GetWorld()->GetTimeSeconds()); // a player who has only just got this pawn
	}
	FTarget* Found = Targets.FindByPredicate(IsIt);
	if (Found)
	{
		Found->bHidden = bHidden;
	}
	return Found != nullptr;
}

void UTacticalAISubsystem::UpdateTargets(double Now)
{
	const UTacticalAISettings* Settings = GetDefault<UTacticalAISettings>();
	Ignored.RemoveAll([](const TWeakObjectPtr<AActor>& Each) { return !Each.IsValid(); });
	for (FTarget& Each : Targets)
	{
		Each.bPresent = !Each.bAutomatic;
	}
	int32 Expected = 0; // agents know how many players there are, but not how they are
	if (Settings->bPlayersAreTargets)
	{
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			const APlayerController* Player = It->Get();
			APawn* Pawn = Player ? Player->GetPawn() : nullptr;
			const APlayerState* About = Player ? Player->PlayerState.Get() : nullptr;
			Expected += Player && !(About && About->IsOnlyASpectator());
			if (!Pawn || Pawn->IsA<ASpectatorPawn>() || Ignored.Contains(Pawn))
			{
				continue;
			}
			const int32 Id = IdOf(Player);
			FTarget* Target = Targets.FindByPredicate([&](const FTarget& Each) { return Each.Id == Id || Each.Actor == Pawn; });
			Target = Target ? Target : &Targets.AddDefaulted_GetRef();
			Target->Id = Target->Id < 0 ? Id : Target->Id;
			Target->bHidden &= Target->Actor == Pawn; // a new body is not cloaked
			Target->Actor = Pawn;
			Target->bAutomatic = true;
			Target->bPresent = true;
		}
	}
	for (int32 I = Targets.Num() - 1; I >= 0; --I)
	{
		FTarget& Target = Targets[I];
		const AActor* Actor = Target.Actor.Get();
		if (!Actor || !Target.bPresent)
		{
			Fight.RemoveEnemy(Target.Id, true); // agents who see it know, the others go on looking
			Targets.RemoveAt(I);
			continue;
		}
		core::EnemyInput Input;
		Input.Position = ToCore(FeetOf(*Actor));
		Input.Velocity = ToCore(Actor->GetVelocity());
		Input.Height = HeightOf(*Actor);
		Input.bHidden = Target.bHidden || Actor->IsHidden();
		Expected += !Target.bAutomatic;
		Fight.SetEnemy(Target.Id, Input);
		const double StepRange = Settings->StepNoise * Actor->GetVelocity().Size();
		if (StepRange > 50. && Now >= Target.NextStep)
		{
			Target.NextStep = Now + 0.4;
			Fight.ReportNoise(Target.Id, Input.Position, StepRange);
		}
	}
	Fight.SetExpectedEnemies(Expected);
}

bool UTacticalAISubsystem::ReportNoise(AActor* Maker, FVector Location, float Range)
{
	const int32 Id = IsServer() ? FindTarget(Maker) : -1;
	if (Id < 0)
	{
		return false;
	}
	Fight.ReportNoise(Id, ToCore(Location), Range);
	return true;
}

bool UTacticalAISubsystem::ReportShot(AActor* Shooter, FVector Start, FVector End, float Range)
{
	if (!ReportNoise(Shooter, Start, Range))
	{
		return false;
	}
	constexpr double Frightening = 150.; // cm from the path of the bullet
	for (const TPair<int32, TObjectPtr<UTacticalAIComponent>>& Each : Agents)
	{
		const double Away = FMath::PointDistToSegment(Each.Value->GetOwner()->GetActorLocation(), Start, End);
		if (Away < Frightening)
		{
			Fight.ReportNearMiss(Each.Key, 0.15 * (1. - Away / Frightening));
		}
	}
	return true;
}

bool UTacticalAISubsystem::MarkChanged(FVector Location, float Radius)
{
	if (!IsServer())
	{
		return false;
	}
	Fight.Map().MarkChanged(ToCore(Location), Radius);
	return true;
}

/**
 * Replaces the handler of the engine for the whole process, and does what that does as well. It stays when the world
 * ends, because the engine does not tell which one was there before. Without the setting it adds nothing of its own.
 */
void UTacticalAISubsystem::HandleMakeNoise(AActor* Maker, float Loudness, APawn* Pawn, const FVector& Location, float MaxRange, FName Tag)
{
	AActor* Source = Pawn ? Pawn : Maker;
	if (!Source)
	{
		return;
	}
	if (Maker && Pawn)
	{
		AActor::MakeNoiseImpl(Maker, Loudness, Pawn, Location, MaxRange, Tag);
	}
	UAISense_Hearing::ReportNoiseEvent(Source, Location, Loudness, Source, MaxRange, Tag);
	UTacticalAISubsystem* Subsystem = GetDefault<UTacticalAISettings>()->bHearMakeNoise ? Get(Source) : nullptr;
	if (Subsystem)
	{
		Subsystem->ReportNoise(Source, Location, Loudness * (MaxRange > 0.f ? MaxRange : GetDefault<UTacticalAISettings>()->MakeNoiseRange));
	}
}

// ------------------------------------------------------------------ looking inside

FString UTacticalAISubsystem::ExplainNearest(FVector Location, int32 Count) const
{
	TArray<UTacticalAIComponent*> Sorted;
	for (const TPair<int32, TObjectPtr<UTacticalAIComponent>>& Each : Agents)
	{
		Sorted.Add(Each.Value);
	}
	const auto Away = [&](const UTacticalAIComponent& Agent) { return FVector::DistSquared(Agent.GetOwner()->GetActorLocation(), Location); };
	Sorted.Sort([&](const UTacticalAIComponent& A, const UTacticalAIComponent& B) { return Away(A) < Away(B); });
	FString Text = FString::Printf(TEXT("%d agents, %d targets, %d map points, %d traces in the last step\n"), Agents.Num(), Targets.Num(),
		GetMapPointCount(), Fight.TracesUsed());
	for (int32 I = 0; I < FMath::Min(Count, Sorted.Num()); ++I)
	{
		Text += FString::Printf(TEXT("%s: %s\n"), *Sorted[I]->GetOwner()->GetName(), *Sorted[I]->Explain());
	}
	return Text;
}

void UTacticalAISubsystem::DrawDebug() const
{
	const UWorld* World = GetWorld();
	const float Lasts = 1.5f * GetDefault<UTacticalAISettings>()->StepInterval;
	for (const TPair<int32, TObjectPtr<UTacticalAIComponent>>& Each : Agents)
	{
		const core::AgentView View = Fight.View(Each.Key);
		const FTacticalOrder& Order = Each.Value->Order;
		const FVector Head = Each.Value->GetOwner()->GetActorLocation() + FVector(0., 0., 100.);
		const FColor Color = View.bLeader ? FColor::Yellow : FColor::White;
		DrawDebugString(World, Head, FString::Printf(TEXT("%s: %s\n%s, %s\nmorale %.1f"), *Order.Goal.ToString(), *Order.Action.ToString(),
			UTF8_TO_TCHAR(core::NameOf(View.SquadTactic)), UTF8_TO_TCHAR(core::NameOf(View.Task->Task)), View.Morale), nullptr, Color, Lasts);
		if (Order.bMove)
		{
			DrawDebugDirectionalArrow(World, Head, Order.Destination, 40.f, FColor::Cyan, false, Lasts);
		}
		for (const core::Belief& Known : View.Mind->All())
		{
			// Where the agent believes the target to be, and how sure it is.
			const FVector Place = ToUnreal(Known.Position) + FVector(0., 0., 100.);
			DrawDebugLine(World, Head, Place, Known.bVisible ? FColor::Red : FColor::Orange, false, Lasts);
			DrawDebugSphere(World, Place, 30.f + float(Known.Uncertainty), 12, FColor::Orange, false, Lasts);
		}
	}
	const APlayerController* Player = World->GetFirstPlayerController();
	if (DebugVariable.GetValueOnGameThread() < 2 || !Player || !Player->GetPawn())
	{
		return;
	}
	const auto& Points = Fight.Map().All();
	for (int32 Slot = 0; Slot < Points.Slots(); ++Slot)
	{
		const core::MapNode* Point = Points.At(Slot);
		if (Point && FVector::Distance(ToUnreal(Point->Position), Player->GetPawn()->GetActorLocation()) < 1500.)
		{
			DrawDebugPoint(World, ToUnreal(Point->Position) + FVector(0., 0., 10.), 8.f, Point->HighCover ? FColor::Green : Point->LowCover ? FColor::Blue : FColor::Black, false, Lasts);
		}
	}
}
