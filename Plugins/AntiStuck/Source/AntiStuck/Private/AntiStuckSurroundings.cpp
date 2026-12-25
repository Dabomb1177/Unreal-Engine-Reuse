#include "AntiStuckSurroundings.h"

#include "AntiStuckComponent.h"
#include "AntiStuckSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "NavigationSystem.h"
#include "Navigation/PathFollowingComponent.h"

namespace AntiStuck
{
using namespace reuse::antistuck;

FVector FeetOf(const ACharacter& Character)
{
	return Character.GetActorLocation() - FVector(0, 0, Character.GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

void FindCharacters(const ACharacter& Self, const FVector& Feet, float Reach, FCharacters& Found)
{
	const UCapsuleComponent* Capsule = Self.GetCapsuleComponent();
	const float Wide = Capsule->GetScaledCapsuleRadius() + Reach, HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
	FCollisionObjectQueryParams Types(ECC_Pawn);
	Types.AddObjectTypesToQuery(Capsule->GetCollisionObjectType());
	TArray<FOverlapResult> Overlaps;
	Self.GetWorld()->OverlapMultiByObjectType(Overlaps, Feet + FVector(0, 0, HalfHeight), FQuat::Identity, Types,
		FCollisionShape::MakeCapsule(Wide, FMath::Max(Wide, HalfHeight)), FCollisionQueryParams(FName(TEXT("AntiStuck")), false, &Self));
	for (const FOverlapResult& Overlap : Overlaps)
	{
		ACharacter* Other = Cast<ACharacter>(Overlap.GetActor());
		if (Other && Overlap.GetComponent() == Other->GetCapsuleComponent() && !Found.Contains(Other))
		{
			Found.Add(Other);
		}
	}
}

FSurroundings::FSurroundings(const ACharacter& InCharacter, const UPathFollowingComponent* InPathFollowing, UAntiStuckSubsystem& InShared)
	: Self(InCharacter), PathFollowing(InPathFollowing), Shared(InShared) {}

SweepHit FSurroundings::Sweep(const Vec& From, const Vec& To, double Radius, double Height, bool bCharacters)
{
	const UCapsuleComponent* Capsule = Self.GetCapsuleComponent();
	const FCollisionQueryParams Params(FName(TEXT("AntiStuck")), false, &Self);
	FCollisionResponseParams Response;
	Response.CollisionResponse = Capsule->GetCollisionResponseToChannels();
	if (!bCharacters)
	{
		Response.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		Response.CollisionResponse.SetResponse(Capsule->GetCollisionObjectType(), ECR_Ignore);
	}
	const FVector Start = ToUnreal(From.Up(0.5 * Height));
	FVector End = ToUnreal(To.Up(0.5 * Height));
	if ((End - Start).SizeSquared() < 0.01)
	{
		End.Z += 0.1; // Only a sweep that goes somewhere is sure to report what it starts in.
	}
	FHitResult Hit;
	SweepHit Result;
	Result.bHit = Self.GetWorld()->SweepSingleByChannel(Hit, Start, End, FQuat::Identity,
		Capsule->GetCollisionObjectType(), FCollisionShape::MakeCapsule(static_cast<float>(Radius), static_cast<float>(0.5 * Height)),
		Params, Response);
	if (Result.bHit)
	{
		Result.bInside = Hit.bStartPenetrating;
		Result.Fraction = Hit.bStartPenetrating ? 0 : Hit.Time;
		Result.Normal = ToCore(Hit.Normal);
		Result.Object = static_cast<std::uint64_t>(reinterpret_cast<UPTRINT>(Hit.GetActor()));
	}
	return Result;
}

bool FSurroundings::FindFloor(const Vec& Feet, double Up, double Down, Vec& Floor)
{
	const UCapsuleComponent* Capsule = Self.GetCapsuleComponent();
	const FCollisionQueryParams Params(FName(TEXT("AntiStuck")), false, &Self);
	FCollisionResponseParams Response;
	Response.CollisionResponse = Capsule->GetCollisionResponseToChannels();
	Response.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	Response.CollisionResponse.SetResponse(Capsule->GetCollisionObjectType(), ECR_Ignore);
	FHitResult Hit;
	if (!Self.GetWorld()->LineTraceSingleByChannel(Hit, ToUnreal(Feet.Up(Up)), ToUnreal(Feet.Up(-Down)),
			Capsule->GetCollisionObjectType(), Params, Response)
		|| Hit.bStartPenetrating || Hit.ImpactNormal.Z < Self.GetCharacterMovement()->GetWalkableFloorZ())
	{
		return false;
	}
	Floor = ToCore(Hit.ImpactPoint);
	return true;
}

int FSurroundings::FindNeighbours(const Vec& Feet, double Reach, Neighbour* Found, int Max)
{
	FCharacters Others;
	FindCharacters(Self, ToUnreal(Feet), static_cast<float>(Reach), Others);
	const FNavPathSharedPtr Path = GetPath();
	const int Num = FMath::Min(Max, Others.Num());
	for (int I = 0; I < Num; ++I)
	{
		const ACharacter& Other = *Others[I];
		const UAntiStuckComponent* Component = Other.FindComponentByClass<UAntiStuckComponent>();
		const FVector OtherFeet = FeetOf(Other);
		Neighbour& N = Found[I];
		N = {};
		N.Feet = ToCore(OtherFeet);
		N.Radius = Other.GetCapsuleComponent()->GetScaledCapsuleRadius();
		if (Component)
		{
			N.QueueDepth = Component->GetHelper().QueueDepth();
			N.DistanceLeft = Component->GetHelper().DistanceLeft();
		}
		// Whoever stands close to where this one is going is there for the same reason. Others are in the way.
		N.bParked = Other.GetVelocity().SizeSquared() < 25 && (!Component || Component->GetMotion() == EAntiStuckMotion::Standing)
			&& (!Path.IsValid() || (OtherFeet - Path->GetEndLocation()).SizeSquared() > 300.0 * 300.0);
	}
	return Num;
}

FNavPathSharedPtr FSurroundings::GetPath() const
{
	return PathFollowing ? FNavPathSharedPtr(PathFollowing->GetPath()) : FNavPathSharedPtr();
}

const ANavigationData* FSurroundings::FindNav()
{
	if (!bLookedForNav)
	{
		bLookedForNav = true;
		NavSystem = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Self.GetWorld());
		Nav = NavSystem ? NavSystem->GetNavDataForProps(Self.GetCharacterMovement()->GetNavAgentPropertiesRef()) : nullptr;
	}
	return Nav;
}

bool FSurroundings::HasNav()
{
	return FindNav() != nullptr;
}

bool FSurroundings::NearestNav(const Vec& Feet, double Reach, Vec& Point)
{
	const FVector Extent(Reach, Reach, FMath::Clamp(Reach, 60.0, 200.0));
	FNavLocation Found;
	if (!FindNav() || !NavSystem->ProjectPointToNavigation(ToUnreal(Feet), Found, Extent, Nav)
		|| (ToCore(Found.Location) - Feet).Length2() > Reach)
	{
		return false;
	}
	Point = ToCore(Found.Location);
	return true;
}

bool FSurroundings::FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points)
{
	Points.clear();
	if (!FindNav())
	{
		return false;
	}
	FSharedConstNavQueryFilter Filter; // Without a path, the default one.
	if (const FNavPathSharedPtr Path = GetPath(); Path.IsValid())
	{
		Filter = Path->GetFilter();
	}
	FPathFindingQuery Query(&Self, *Nav, ToUnreal(From), ToUnreal(To), Filter);
	Query.SetAllowPartialPaths(false);
	const FPathFindingResult Result = NavSystem->FindPathSync(Query);
	if (!Result.IsSuccessful() || !Result.Path.IsValid() || Result.IsPartial())
	{
		return false;
	}
	for (const FNavPathPoint& P : Result.Path->GetPathPoints())
	{
		Points.push_back(ToCore(P.Location));
	}
	return Points.size() > 1;
}

void FSurroundings::PathAhead(double Distance, std::vector<Vec>& Points)
{
	Points.assign(1, ToCore(FeetOf(Self)));
	const FNavPathSharedPtr Path = GetPath();
	if (!Path.IsValid())
	{
		return;
	}
	const TArray<FNavPathPoint>& All = Path->GetPathPoints();
	for (int32 I = static_cast<int32>(PathFollowing->GetNextPathIndex()); All.IsValidIndex(I) && Distance > 0; ++I)
	{
		const Vec P = ToCore(All[I].Location);
		Distance -= (P - Points.back()).Length2();
		Points.push_back(P);
	}
}

int FSurroundings::FindViewers(Viewer* Found, int Max)
{
	int Num = 0;
	for (auto It = Self.GetWorld()->GetPlayerControllerIterator(); It && Num < Max; ++It)
	{
		if (const APlayerController* Player = It->Get())
		{
			FVector Eye;
			FRotator Direction;
			Player->GetPlayerViewPoint(Eye, Direction);
			Found[Num++] = {ToCore(Eye), ToCore(Direction.Vector())};
		}
	}
	return Num;
}

bool FSurroundings::SightClear(const Vec& From, const Vec& To)
{
	// Characters do not hide anything reliably. Neither do things that let sight through.
	FCollisionResponseParams Response(ECR_Block);
	Response.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	Response.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
	Response.CollisionResponse.SetResponse(Self.GetCapsuleComponent()->GetCollisionObjectType(), ECR_Ignore);
	return !Self.GetWorld()->LineTraceTestByChannel(ToUnreal(From), ToUnreal(To), ECC_Visibility,
		FCollisionQueryParams(FName(TEXT("AntiStuckSight")), false, &Self), Response);
}

std::string FSurroundings::ObjectName(std::uint64_t Object)
{
	// Object comes from a sweep in this same update, so the actor still exists.
	const AActor* Actor = reinterpret_cast<const AActor*>(static_cast<UPTRINT>(Object));
	return TCHAR_TO_UTF8(*Actor->GetActorNameOrLabel());
}

bool FSurroundings::MayPlanNow()
{
	return Shared.MayPlanNow();
}
}
