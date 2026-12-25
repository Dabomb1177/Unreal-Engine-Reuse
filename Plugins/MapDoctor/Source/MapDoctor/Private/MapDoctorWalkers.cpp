#include "MapDoctorWalkers.h"

#include "AIController.h"
#include "BrainComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MapDoctorConvert.h"
#include "MapDoctorProbe.h"
#include "NavFilters/NavigationQueryFilter.h"
#include "NavigationData.h"
#include "Navigation/PathFollowingComponent.h"

namespace
{
constexpr double ArrivalDistance = 100;
constexpr double StuckRadius = 50;
constexpr double StuckSeconds = 6;
/** Many enemies play an animation before they set off. */
constexpr double LongestEntrance = 10;
}

int32 FMapDoctorWalkers::Start(UWorld& World, UClass& CharacterClass, const reuse::mapdoctor::Survey& Survey, const std::vector<reuse::mapdoctor::NavPoly>& Nav)
{
	Remove();
	Results.clear();
	Links.Reset();
	Body = Survey.Character;
	const AAIController* Own = Cast<AAIController>(CharacterClass.GetDefaultObject<ACharacter>()->AIControllerClass.GetDefaultObject());
	Filter = Own ? Own->GetDefaultNavigationFilterClass() : nullptr;
	for (const reuse::mapdoctor::NavPoly& Poly : Nav)
	{
		if (Poly.Corners.size() == 2)
		{
			Links.Emplace(MapDoctor::ToUnreal(Poly.Corners[0]), MapDoctor::ToUnreal(Poly.Corners[1]));
		}
	}

	for (int32 Index = 0; Index < static_cast<int32>(Survey.Routes.size()); ++Index)
	{
		const reuse::mapdoctor::Route& Route = Survey.Routes[Index];
		const FVector Feet = MapDoctor::ToUnreal(Route.From), Goal = MapDoctor::ToUnreal(Route.To);
		const FTransform Place(FRotator(0, (Goal - Feet).Rotation().Yaw, 0), Feet + FVector(0, 0, Body.Height / 2 + 2));
		ACharacter* Character = World.SpawnActorDeferred<ACharacter>(&CharacterClass, Place, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Character)
		{
			continue;
		}
		// Only the body is the game's own. Its behaviour would attack, wander or wait, so a plain controller moves
		// it, also if the character asks for its controller itself.
		Character->AutoPossessAI = EAutoPossessAI::Disabled;
		Character->AIControllerClass = AAIController::StaticClass();
		Character->FinishSpawning(Place);
		if (!IsValid(Character))
		{
			continue;
		}
		if (!Character->GetController())
		{
			Character->SpawnDefaultController();
		}
		if (UBrainComponent* Brain = Character->FindComponentByClass<UBrainComponent>())
		{
			Brain->StopLogic(TEXT("Map Doctor"));
		}
		Character->SetCanBeDamaged(false);
		UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
		Capsule->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
		if (Capsule->GetCollisionObjectType() != ECC_WorldStatic && Capsule->GetCollisionObjectType() != ECC_WorldDynamic)
		{
			Capsule->SetCollisionResponseToChannel(Capsule->GetCollisionObjectType(), ECR_Ignore);
		}
		if (Character->GetMesh())
		{
			// Without this, root motion stands still where nothing is rendered.
			Character->GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		}
		UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
		Movement->SetAvoidanceEnabled(false);
		if (Movement->MaxWalkSpeed <= 0)
		{
			Movement->MaxWalkSpeed = static_cast<float>(Body.Speed);
		}
		AAIController* Controller = Cast<AAIController>(Character->GetController());
		const double Now = World.GetTimeSeconds();
		Walking.Add({Character, Controller, Index, Feet, Feet, Goal, Now, Now, false, false,
			reuse::mapdoctor::WalkerWatch(StuckRadius, StuckSeconds, 20 + 3 * Route.Length / Body.Speed)});
	}
	return Walking.Num();
}

bool FMapDoctorWalkers::Update(UWorld& World)
{
	using reuse::mapdoctor::Outcome;
	using reuse::mapdoctor::WalkerWatch;
	const double Now = World.GetTimeSeconds();
	for (int32 Index = Walking.Num() - 1; Index >= 0; --Index)
	{
		FWalker& One = Walking[Index];
		ACharacter* Character = One.Character.Get();
		AAIController* Controller = One.Controller.Get();
		if (!Character || !Controller)
		{
			// It fell out of the world, or the game removed it.
			Stop(Index, Outcome::Stuck, Now);
			continue;
		}
		One.Feet = Character->GetNavAgentLocation();
		if (FVector::Dist2D(One.Feet, One.Goal) < ArrivalDistance && FMath::Abs(One.Feet.Z - One.Goal.Z) < ArrivalDistance)
		{
			Stop(Index, Outcome::Arrived, Now);
			continue;
		}
		// Path following gives up by itself when it is blocked. Ask again, as a game's AI does.
		if (Controller->GetMoveStatus() == EPathFollowingStatus::Idle && Now >= One.NextTry)
		{
			One.NextTry = Now + 0.5;
			const EPathFollowingRequestResult::Type Answer = Controller->MoveToLocation(One.Goal, ArrivalDistance / 2, false, true, true, true, Filter, false);
			One.bNoPath = Answer == EPathFollowingRequestResult::Failed;
			if (Answer == EPathFollowingRequestResult::AlreadyAtGoal)
			{
				Stop(Index, Outcome::Arrived, Now);
				continue;
			}
		}
		CrossLink(*Character, *Controller);
		One.bSetOff |= FVector::Dist2D(One.Feet, One.Origin) > StuckRadius || Now - One.Start > LongestEntrance;
		if (!One.bSetOff)
		{
			continue;
		}
		switch (One.Watch.Update(Now, MapDoctor::ToCore(One.Feet)))
		{
		case WalkerWatch::State::Stuck:
			Stop(Index, One.bNoPath ? Outcome::NoPath : Outcome::Stuck, Now, One.bNoPath ? FString() : FindObstacle(World, One));
			break;
		case WalkerWatch::State::TimedOut:
			Stop(Index, Outcome::TimedOut, Now);
			break;
		default:
			break;
		}
	}
	return Walking.IsEmpty();
}

void FMapDoctorWalkers::Stop(int32 Index, reuse::mapdoctor::Outcome Result, double Time, const FString& Touching)
{
	const FWalker& One = Walking[Index];
	Results.push_back({One.Route, Result, MapDoctor::ToCore(One.Feet), Time - One.Start, MapDoctor::ToCore(Touching)});
	if (AAIController* Controller = One.Controller.Get())
	{
		Controller->Destroy();
	}
	if (ACharacter* Character = One.Character.Get())
	{
		Character->Destroy();
	}
	Walking.RemoveAtSwap(Index);
}

void FMapDoctorWalkers::Remove()
{
	while (!Walking.IsEmpty())
	{
		Stop(Walking.Num() - 1, reuse::mapdoctor::Outcome::TimedOut, 0);
	}
}

/** How a character jumps or climbs along a nav link is up to the game, so walkers are carried across. */
void FMapDoctorWalkers::CrossLink(ACharacter& Character, const AAIController& Controller) const
{
	const UPathFollowingComponent* Follower = Controller.GetPathFollowingComponent();
	const FNavPathSharedPtr Path = Follower ? Follower->GetPath() : nullptr;
	if (!Path.IsValid() || Links.IsEmpty())
	{
		return;
	}
	const TArray<FNavPathPoint>& Points = Path->GetPathPoints();
	const int32 At = Follower->GetCurrentPathIndex();
	if (!Points.IsValidIndex(At) || !Points.IsValidIndex(At + 1))
	{
		return;
	}
	const FVector From = Points[At].Location, To = Points[At + 1].Location;
	for (const TPair<FVector, FVector>& Link : Links)
	{
		if ((From.Equals(Link.Key, 50) && To.Equals(Link.Value, 50)) || (From.Equals(Link.Value, 50) && To.Equals(Link.Key, 50)))
		{
			Character.SetActorLocation(To + FVector(0, 0, Body.Height / 2 + 2));
			return;
		}
	}
}

FString FMapDoctorWalkers::FindObstacle(const UWorld& World, const FWalker& One) const
{
	const UPathFollowingComponent* Follower = One.Controller->GetPathFollowingComponent();
	const FVector Next = Follower && Follower->GetStatus() == EPathFollowingStatus::Moving ? Follower->GetCurrentTargetLocation() : One.Goal;
	const FVector Ahead = (Next - One.Feet).GetSafeNormal2D() * 50;
	const FMapDoctorProbe Probe(World, *One.Character->GetCapsuleComponent());
	// First what is too high to step on, then what is not.
	for (const double Lift : {Body.StepHeight, 3.0})
	{
		const FVector From = One.Feet + FVector(0, 0, Lift);
		const reuse::mapdoctor::Contact Hit = Probe.Sweep(MapDoctor::ToCore(From), MapDoctor::ToCore(From + Ahead), Body.Radius - 1, Body.Height - Lift,
			reuse::mapdoctor::Geometry::Collision);
		if (Hit.bHit)
		{
			return MapDoctor::ToUnreal(Probe.Describe(Hit.Object).Name);
		}
	}
	return FString();
}
