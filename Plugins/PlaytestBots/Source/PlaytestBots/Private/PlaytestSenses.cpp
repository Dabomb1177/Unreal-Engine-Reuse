#include "PlaytestSenses.h"

#include "CollisionShape.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"

using namespace reuse::playtestbots;

namespace
{
constexpr int32 Strides = 4;
constexpr double DeepestFloor = 50000.;
}

namespace PlaytestBots
{
FVector FeetOf(const AActor& Actor)
{
	return Actor.GetActorLocation() - FVector(0., 0., Actor.GetSimpleCollisionHalfHeight());
}

FVector FloorNear(const AActor& Actor)
{
	const FVector At = Actor.GetActorLocation();
	const FCollisionQueryParams Params(SCENE_QUERY_STAT(PlaytestFloor), false, &Actor);
	FHitResult Hit;
	const bool bHit = Actor.GetWorld()->LineTraceSingleByChannel(Hit, At + FVector(0., 0., 20.), At - FVector(0., 0., 500.), ECC_Pawn, Params);
	return bHit && !Hit.bStartPenetrating ? FVector(Hit.ImpactPoint) : At;
}

bool IsGrounded(const APawn& Pawn)
{
	const UPawnMovementComponent* Movement = Pawn.GetMovementComponent();
	return Movement ? Movement->IsMovingOnGround() : FMath::Abs(Pawn.GetVelocity().Z) < 1.;
}

bool CanSee(const APawn& Viewer, const AActor& Target)
{
	FCollisionQueryParams Params(SCENE_QUERY_STAT(PlaytestSight), false, &Viewer);
	Params.AddIgnoredActor(&Target);
	return !Viewer.GetWorld()->LineTraceTestByChannel(Viewer.GetPawnViewLocation(), Target.GetActorLocation(), ECC_Visibility, Params);
}

MapConfig MeasurePawn(const APawn& Pawn)
{
	MapConfig Result;
	const ACharacter* Character = Cast<ACharacter>(&Pawn);
	const UCharacterMovementComponent* Movement = Character ? Character->GetCharacterMovement() : nullptr;
	if (Movement)
	{
		Result.StepHeight = FMath::Max(double(Movement->MaxStepHeight), 1.);
		Result.JumpHeight = FMath::Max(double(Movement->GetMaxJumpHeight()), Result.StepHeight);
		Result.WalkSpeed = Movement->MaxWalkSpeed > 0.f ? Movement->MaxWalkSpeed : Result.WalkSpeed;
	}
	return Result;
}

FFeeler::FFeeler(const APawn& Pawn)
	: World(*Pawn.GetWorld()), Feet(FeetOf(Pawn)), Params(SCENE_QUERY_STAT(PlaytestFeeler), false, &Pawn)
{
	const MapConfig Abilities = MeasurePawn(Pawn);
	StepHeight = Abilities.StepHeight;
	JumpHeight = Abilities.JumpHeight;
	// A little thinner than the pawn, or walls it leans on would block the way along them.
	Radius = FMath::Max(double(Pawn.GetSimpleCollisionRadius()) - 2., 5.);
	Height = FMath::Max(2. * Pawn.GetDefaultHalfHeight(), 2. * Radius + 1.);
	Lift = FMath::Min(StepHeight, Height - 2. * Radius);
	if (const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Pawn.GetRootComponent()))
	{
		Channel = Body->GetCollisionObjectType();
		Body->InitSweepCollisionParams(Params, Response);
	}
	Response.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	const ACharacter* Character = Cast<ACharacter>(&Pawn);
	if (Character && Character->GetCharacterMovement())
	{
		WalkableZ = Character->GetCharacterMovement()->GetWalkableFloorZ();
	}
}

bool FFeeler::Sweep(const FVector& From, const FVector& To, FHitResult& Hit) const
{
	const double HalfHeight = (Height - Lift) / 2.;
	const FVector Centre(0., 0., Lift + HalfHeight);
	return World.SweepSingleByChannel(Hit, From + Centre, To + Centre, FQuat::Identity, Channel, FCollisionShape::MakeCapsule(Radius, HalfHeight), Params, Response);
}

bool FFeeler::CanStandOn(const FHitResult& Hit, const FVector& At) const
{
	if (Hit.ImpactNormal.Z >= WalkableZ)
	{
		return true;
	}
	// The round bottom may have touched the edge of a step. What counts is what lies under its middle.
	FHitResult Below;
	return World.LineTraceSingleByChannel(Below, At + FVector(0., 0., Lift), At - FVector(0., 0., StepHeight + Radius), Channel, Params, Response) && Below.ImpactNormal.Z >= WalkableZ;
}

bool FFeeler::Stride(FVector& At, const FVector& Move, bool& bWalking) const
{
	FHitResult Hit;
	FVector Next = At + Move;
	if (Sweep(At, Next, Hit))
	{
		return false;
	}
	const double Reach = Lift + StepHeight;
	const bool bFloor = bWalking && Sweep(Next, Next - FVector(0., 0., Reach), Hit);
	bWalking = false;
	if (bFloor)
	{
		Next.Z += Lift - Hit.Distance;
		bWalking = CanStandOn(Hit, Next);
		if (!bWalking)
		{
			// Too steep: a wall on the way up, a slide on the way down.
			if (Next.Z > At.Z + 5.)
			{
				return false;
			}
			Next.Z = At.Z;
		}
		else if (Next.Z > At.Z + 1. && Sweep(Next, Next + FVector(0., 0., 1.), Hit))
		{
			return false; // No headroom up there.
		}
	}
	At = Next;
	return true;
}

bool FFeeler::FindFloor(const FVector& From, double& FloorZ) const
{
	FHitResult Hit;
	if (!Sweep(From, From - FVector(0., 0., DeepestFloor), Hit))
	{
		return false;
	}
	FloorZ = From.Z + Lift - Hit.Distance;
	return CanStandOn(Hit, FVector(From.X, From.Y, FloorZ));
}

Probe FFeeler::Feel(int32 Sector) const
{
	const FVector Away = ToUnreal(SectorDirection(Sector)) * (ExplorationMap::CellSize * (Sector % 2 ? 1.41421356 : 1.));
	Probe Result;
	FVector At = Feet;
	bool bWalking = true;
	for (int32 Index = 0; Index < Strides && !Result.bBlocked; ++Index)
	{
		Result.bBlocked = !Stride(At, Away / Strides, bWalking);
	}
	if (!Result.bBlocked)
	{
		Result.FloorZ = At.Z;
		Result.bFloor = bWalking || FindFloor(At, Result.FloorZ);
		return Result;
	}

	// Jumping first, as far up as there is room.
	FHitResult Hit;
	double Rise = JumpHeight - Lift;
	if (Sweep(Feet, Feet + FVector(0., 0., Rise), Hit))
	{
		Rise = FMath::Max(Hit.Distance - 1., 0.);
	}
	const FVector Top = Feet + FVector(0., 0., Rise);
	Result.bBlockedAbove = Sweep(Top, Top + Away, Hit);
	Result.bFloor = !Result.bBlockedAbove && FindFloor(Top + Away, Result.FloorZ);
	return Result;
}

bool FFeeler::HasFloorBelow() const
{
	FHitResult Hit;
	return Sweep(Feet, Feet - FVector(0., 0., DeepestFloor), Hit);
}
}
