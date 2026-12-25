#include "AntiStuckSurroundings.h"

#include "AntiStuckComponent.h"
#include "AntiStuckSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "NavigationSystem.h"

namespace AntiStuck
{
using namespace reuse::antistuck;

namespace
{
/** Only a visible thing that is opaque all over hides what is behind it: no glass, fences or invisible walls. */
bool Hides(const UPrimitiveComponent& Component)
{
	const AActor* Owner = Component.GetOwner();
	const int32 NumMaterials = Component.GetNumMaterials();
	if (!Component.IsVisible() || (Owner && Owner->IsHidden()) || NumMaterials == 0
		|| Cast<APawn>(Component.GetAttachmentRootActor())) // Or what a character carries.
	{
		return false;
	}
	for (int32 I = 0; I < NumMaterials; ++I)
	{
		const UMaterialInterface* Material = Component.GetMaterial(I);
		if (Material && Material->GetBlendMode() != BLEND_Opaque)
		{
			return false;
		}
	}
	return true;
}
}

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

FSurroundings::FSurroundings(const ACharacter& InCharacter, const FNavPathSharedPtr& InPath, UAntiStuckSubsystem& InShared)
	: Self(InCharacter), Path(InPath), Shared(InShared) {}

void FSurroundings::GetCollision(bool bCharacters, FCollisionQueryParams& Params, FCollisionResponseParams& Response) const
{
	const UCapsuleComponent* Capsule = Self.GetCapsuleComponent();
	Capsule->InitSweepCollisionParams(Params, Response);
	Params.AddIgnoredActor(&Self);
	if (!bCharacters)
	{
		Response.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		Response.CollisionResponse.SetResponse(Capsule->GetCollisionObjectType(), ECR_Ignore);
	}
}

SweepHit FSurroundings::Sweep(const Vec& From, const Vec& To, double Radius, double Height, bool bCharacters)
{
	Shared.Spend(1);
	FCollisionQueryParams Params(FName(TEXT("AntiStuck")), false);
	FCollisionResponseParams Response;
	GetCollision(bCharacters, Params, Response);
	const FVector Start = ToUnreal(From.Up(0.5 * Height));
	FVector End = ToUnreal(To.Up(0.5 * Height));
	if ((End - Start).SizeSquared() < 0.01)
	{
		End.Z += 0.1; // Only a sweep that goes somewhere is sure to report what it starts in.
	}
	FHitResult Hit;
	SweepHit Result;
	Result.bHit = Self.GetWorld()->SweepSingleByChannel(Hit, Start, End, FQuat::Identity,
		Self.GetCapsuleComponent()->GetCollisionObjectType(), FCollisionShape::MakeCapsule(static_cast<float>(Radius), static_cast<float>(0.5 * Height)),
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
	Shared.Spend(1);
	FCollisionQueryParams Params(FName(TEXT("AntiStuck")), false);
	FCollisionResponseParams Response;
	GetCollision(false, Params, Response);
	if (Self.GetCharacterMovement()->MovementMode == MOVE_NavWalking)
	{
		// In this mode the capsule passes through the world, but there is a floor all the same.
		Response.CollisionResponse.SetResponse(ECC_WorldStatic, ECR_Block);
		Response.CollisionResponse.SetResponse(ECC_WorldDynamic, ECR_Block);
	}
	FHitResult Hit;
	if (!Self.GetWorld()->LineTraceSingleByChannel(Hit, ToUnreal(Feet.Up(Up)), ToUnreal(Feet.Up(-Down)),
			Self.GetCapsuleComponent()->GetCollisionObjectType(), Params, Response)
		|| Hit.bStartPenetrating || Hit.ImpactNormal.Z < Self.GetCharacterMovement()->GetWalkableFloorZ())
	{
		return false;
	}
	Floor = ToCore(Hit.ImpactPoint);
	return true;
}

int FSurroundings::FindNeighbours(const Vec& Feet, double Reach, Neighbour* Found, int Max)
{
	Shared.Spend(1);
	FCharacters Others;
	FindCharacters(Self, ToUnreal(Feet), static_cast<float>(Reach), Others);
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
			N.QueueDepth = Component->GetRescue().QueueDepth();
			N.DistanceLeft = Component->GetRescue().DistanceLeft();
		}
		// Whoever stands close to where this one is going is there for the same reason. Others are in the way.
		N.bParked = Other.GetVelocity().SizeSquared() < 25 && (!Component || Component->GetMotion() == EAntiStuckMotion::Standing)
			&& (!Goal.IsSet() || (OtherFeet - Goal.GetValue()).SizeSquared() > 300.0 * 300.0);
	}
	return Num;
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
	Shared.Spend(1);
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
	Shared.Spend(budget::Route);
	FSharedConstNavQueryFilter Filter; // Without a path, the default one.
	if (Path.IsValid())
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
	for (int32 I = 0; I < Ahead.Num() && Distance > 0; ++I)
	{
		const Vec P = ToCore(Ahead[I]);
		Distance -= (P - Points.back()).Length2();
		Points.push_back(P);
	}
}

int FSurroundings::FindEyes(Vec* Found, int Max)
{
	int Num = 0;
	for (auto It = Self.GetWorld()->GetPlayerControllerIterator(); It && Num < Max; ++It)
	{
		if (const APlayerController* Player = It->Get())
		{
			FVector Eye;
			FRotator Direction;
			Player->GetPlayerViewPoint(Eye, Direction);
			Found[Num++] = ToCore(Eye);
		}
	}
	return Num;
}

bool FSurroundings::SightClear(const Vec& From, const Vec& To)
{
	FCollisionResponseParams Response(ECR_Block);
	Response.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	Response.CollisionResponse.SetResponse(ECC_PhysicsBody, ECR_Ignore);
	Response.CollisionResponse.SetResponse(Self.GetCapsuleComponent()->GetCollisionObjectType(), ECR_Ignore);
	FCollisionQueryParams Params(FName(TEXT("AntiStuckSight")), false, &Self);
	FHitResult Hit;
	constexpr int32 MostLayers = 8;
	for (int32 I = 0; I < MostLayers; ++I)
	{
		Shared.Spend(1);
		if (!Self.GetWorld()->LineTraceSingleByChannel(Hit, ToUnreal(From), ToUnreal(To), ECC_Visibility, Params, Response))
		{
			return true;
		}
		const UPrimitiveComponent* InBetween = Hit.GetComponent();
		if (InBetween && Hides(*InBetween))
		{
			return false;
		}
		if (InBetween)
		{
			Params.AddIgnoredComponent(InBetween);
		}
	}
	return true;
}

std::string FSurroundings::ObjectName(std::uint64_t Object)
{
	// Object comes from a sweep in this same update, so the actor still exists.
	const AActor* Actor = reinterpret_cast<const AActor*>(static_cast<UPTRINT>(Object));
	return TCHAR_TO_UTF8(*Actor->GetActorNameOrLabel());
}

bool FSurroundings::MayLookNow() { return Shared.GetSpent() < budget::Look; }
bool FSurroundings::MayPlanNow() { return Shared.GetSpent() < budget::Plan; }
}
