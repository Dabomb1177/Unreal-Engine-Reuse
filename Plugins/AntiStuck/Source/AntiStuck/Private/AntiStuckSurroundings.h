#pragma once

#include "Core/AntiStuckTypes.h"
#include "CoreMinimal.h"
#include "NavigationData.h"

class ACharacter;
class UAntiStuckSubsystem;
class UNavigationSystemV1;

namespace AntiStuck
{
inline FVector ToUnreal(const reuse::antistuck::Vec& V) { return FVector(V.X, V.Y, V.Z); }
inline reuse::antistuck::Vec ToCore(const FVector& V) { return {V.X, V.Y, V.Z}; }
/** Where the lower end of the capsule is. */
FVector FeetOf(const ACharacter& Character);
using FCharacters = TArray<ACharacter*, TInlineAllocator<16>>;
/** All other characters whose capsule is within Reach of where Self would be with its feet at Feet. */
void FindCharacters(const ACharacter& Self, const FVector& Feet, float Reach, FCharacters& Found);

/** Answers the questions of the core for one character, during one update. */
class FSurroundings final : public reuse::antistuck::World
{
public:
	using Vec = reuse::antistuck::Vec;

	/** InPath is the path it follows, or null. */
	FSurroundings(const ACharacter& InCharacter, const FNavPathSharedPtr& InPath, UAntiStuckSubsystem& InShared);

	/** Filled in by the component: the points that its path still leads to, and where it wants to go. */
	TArray<FVector, TInlineAllocator<16>> Ahead;
	TOptional<FVector> Goal;

	virtual reuse::antistuck::SweepHit Sweep(const Vec& From, const Vec& To, double Radius, double Height, bool bCharacters) override;
	virtual bool FindFloor(const Vec& Feet, double Up, double Down, Vec& Floor) override;
	virtual int FindNeighbours(const Vec& Feet, double Reach, reuse::antistuck::Neighbour* Found, int Max) override;
	virtual bool HasNav() override;
	virtual bool NearestNav(const Vec& Feet, double Reach, Vec& Point) override;
	virtual bool FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points) override;
	virtual void PathAhead(double Distance, std::vector<Vec>& Points) override;
	virtual int FindEyes(Vec* Found, int Max) override;
	virtual bool SightClear(const Vec& From, const Vec& To) override;
	virtual std::string ObjectName(std::uint64_t Object) override;
	virtual bool MayLookNow() override;
	virtual bool MayPlanNow() override;

private:
	/** What the capsule collides with when it moves, with or without other characters. */
	void GetCollision(bool bCharacters, FCollisionQueryParams& Params, FCollisionResponseParams& Response) const;
	const ANavigationData* FindNav();

	const ACharacter& Self;
	const FNavPathSharedPtr Path;
	UAntiStuckSubsystem& Shared;
	UNavigationSystemV1* NavSystem = nullptr;
	const ANavigationData* Nav = nullptr;
	bool bLookedForNav = false;
};
}
