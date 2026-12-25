#pragma once

#include "CollisionQueryParams.h"
#include "Core/Exploration.h"
#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Engine/HitResult.h"

class AActor;
class APawn;
class UWorld;

namespace PlaytestBots
{
inline reuse::playtestbots::Vec3 ToCore(const FVector& V) { return {V.X, V.Y, V.Z}; }
inline FVector ToUnreal(const reuse::playtestbots::Vec3& V) { return FVector(V.X, V.Y, V.Z); }

FVector FeetOf(const AActor& Actor);
/** The floor below something that may hang on a wall or hover: where a player would go to use it. */
FVector FloorNear(const AActor& Actor);
bool IsGrounded(const APawn& Pawn);
bool CanSee(const APawn& Viewer, const AActor& Target);
/** How high this pawn steps and jumps and how fast it walks. */
reuse::playtestbots::MapConfig MeasurePawn(const APawn& Pawn);

/** Feels for walls, steps and floors around a pawn, with its own size and collision settings. Other pawns are not in the way. */
class FFeeler
{
public:
	explicit FFeeler(const APawn& Pawn);

	/** What lies one map cell away in world direction 0 to 7. */
	reuse::playtestbots::Probe Feel(int32 Sector) const;
	bool HasFloorBelow() const;

private:
	/** Moves the body, without the lowest part that can step over things, from one place to another. True when something is hit. */
	bool Sweep(const FVector& From, const FVector& To, FHitResult& Hit) const;
	/** One stride of walking, up or down a step or slope if there is one. False when something is in the way. */
	bool Stride(FVector& At, const FVector& Move, bool& bWalking) const;
	bool FindFloor(const FVector& From, double& FloorZ) const;
	bool CanStandOn(const FHitResult& Hit, const FVector& At) const;

	const UWorld& World;
	FVector Feet;
	FCollisionQueryParams Params;
	FCollisionResponseParams Response;
	ECollisionChannel Channel = ECC_Pawn;
	double Radius = 34., Height = 176.;
	double Lift = 45.; // Height of the probing body above the feet.
	double StepHeight = 45., JumpHeight = 90.;
	double WalkableZ = 0.71; // Least upward part of a floor's normal.
};
}
