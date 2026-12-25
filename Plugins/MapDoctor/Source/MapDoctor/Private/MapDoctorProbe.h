#pragma once

#include "CollisionQueryParams.h"
#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"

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

private:
	struct FKnown
	{
		std::string Name;
		bool bHidden = false, bLoose = false;
	};

	bool Trace(FHitResult& Hit, const FVector& From, const FVector& To, const FCollisionShape& Shape, const FCollisionQueryParams& Params, bool bVisible) const;
	int32 IdOf(const UPrimitiveComponent* Component) const;

	const UWorld& World;
	ECollisionChannel Channel;
	FCollisionResponseParams Responses;
	FCollisionQueryParams Solid, Visible, Floor;
	mutable TMap<const UPrimitiveComponent*, int32> Ids;
	mutable TArray<FKnown> Known;
};
