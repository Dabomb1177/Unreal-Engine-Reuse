#pragma once

#include "AI/Navigation/NavigationTypes.h"
#include "CollisionQueryParams.h"
#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"

class ARecastNavMesh;
class UCapsuleComponent;
class UPrimitiveComponent;
class UWorld;
struct FCollisionShape;
struct FHitResult;

/** Answers the core's questions about a world with the collision settings of a character's capsule.
 *  Pawns and objects that a character pushes away do not count. Use it within one frame only. */
class FMapDoctorProbe final : public reuse::mapdoctor::WorldProbe
{
public:
	FMapDoctorProbe(const UWorld& InWorld, const UCapsuleComponent& Capsule);

	virtual void FindFloors(double X, double Y, double Bottom, double Top, std::vector<reuse::mapdoctor::Floor>& Floors) const override;
	virtual reuse::mapdoctor::Contact Sweep(const reuse::mapdoctor::Vec& From, const reuse::mapdoctor::Vec& To, double Radius, double Height,
		reuse::mapdoctor::Geometry Shapes) const override;
	virtual reuse::mapdoctor::Object Describe(std::int32_t Id) const override;
	virtual double NavHeight(std::int32_t Poly, const reuse::mapdoctor::Vec& OnPlane) const override;

	/** The navmesh whose heights NavHeight reports, and its polygons in the order in which the core got them. */
	void SetNavmesh(const ARecastNavMesh& InMesh, TArray<NavNodeRef> InPolys);

private:
	struct FKnown
	{
		std::string Name;
		bool bHidden = false, bLoose = false, bMovable = false;
	};

	bool Trace(FHitResult& Hit, const FVector& From, const FVector& To, const FCollisionShape& Shape, const FCollisionQueryParams& Params, bool bVisible) const;
	int32 IdOf(const UPrimitiveComponent* Component) const;

	const UWorld& World;
	ECollisionChannel Channel;
	FCollisionResponseParams Responses;
	FCollisionQueryParams Solid, Visible, Floor;
	mutable TMap<const UPrimitiveComponent*, int32> Ids;
	mutable std::vector<FKnown> Known;
	const ARecastNavMesh* Mesh = nullptr;
	TArray<NavNodeRef> Polys;
};
