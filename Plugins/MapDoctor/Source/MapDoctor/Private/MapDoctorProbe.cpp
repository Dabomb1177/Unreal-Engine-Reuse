#include "MapDoctorProbe.h"

#include "CollisionShape.h"
#include "Components/BrushComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/HitResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "MapDoctorConvert.h"

namespace
{
FString NameOf(const UPrimitiveComponent& Component)
{
	const AActor* Owner = Component.GetOwner();
	FString Name = Owner ? Owner->GetActorNameOrLabel() : Component.GetName();
	if (Owner && Owner->GetRootComponent() != &Component)
	{
		Name += TEXT(".") + Component.GetName();
	}
	const UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(&Component);
	if (Mesh && Mesh->GetStaticMesh())
	{
		Name += FString::Printf(TEXT(" (mesh %s)"), *Mesh->GetStaticMesh()->GetName());
	}
	return Name;
}

/** Landscape collision is a component of its own that is never drawn, so only what is known to be invisible counts. */
bool IsInvisible(const UPrimitiveComponent& Component)
{
	return Component.IsA<UBrushComponent>() || Component.IsA<UShapeComponent>()
		|| (Component.IsA<UMeshComponent>() && (!Component.IsVisible() || (Component.GetOwner() && Component.GetOwner()->IsHidden())));
}
}

FMapDoctorProbe::FMapDoctorProbe(const UWorld& InWorld, const UCapsuleComponent& Capsule)
	: World(InWorld)
	, Channel(Capsule.GetCollisionObjectType())
	, Responses(Capsule.GetCollisionResponseToChannels())
	, Solid(SCENE_QUERY_STAT(MapDoctor), false)
{
	for (TActorIterator<APawn> It(&InWorld); It; ++It)
	{
		Solid.AddIgnoredActor(*It);
	}
	Visible = Solid;
	Visible.bTraceComplex = true;
	Floor = Solid;
	Floor.bFindInitialOverlaps = false;
}

int32 FMapDoctorProbe::IdOf(const UPrimitiveComponent* Component) const
{
	if (!Component)
	{
		return INDEX_NONE;
	}
	if (const int32* Id = Ids.Find(Component))
	{
		return *Id;
	}
	const int32 Id = Known.Add({MapDoctor::ToCore(NameOf(*Component)), IsInvisible(*Component), Component->IsSimulatingPhysics()});
	Ids.Add(Component, Id);
	return Id;
}

/** A sweep that goes through loose objects and, when it asks what is visible, through invisible ones. */
bool FMapDoctorProbe::Trace(FHitResult& Hit, const FVector& From, const FVector& To, const FCollisionShape& Shape, const FCollisionQueryParams& Params,
	bool bVisible) const
{
	const auto IsSkipped = [&] {
		const int32 Id = IdOf(Hit.GetComponent());
		return Id != INDEX_NONE && (Known[Id].bLoose || (bVisible && Known[Id].bHidden));
	};
	if (!World.SweepSingleByChannel(Hit, From, To, FQuat::Identity, Channel, Shape, Params, Responses))
	{
		return false;
	}
	if (!IsSkipped())
	{
		return true;
	}
	FCollisionQueryParams Fewer = Params;
	do
	{
		Fewer.AddIgnoredComponent(Hit.GetComponent());
		if (!World.SweepSingleByChannel(Hit, From, To, FQuat::Identity, Channel, Shape, Fewer, Responses))
		{
			return false;
		}
	} while (IsSkipped());
	return true;
}

void FMapDoctorProbe::FindFloors(double X, double Y, double Bottom, double Top, std::vector<reuse::mapdoctor::Floor>& Floors) const
{
	// A small ball falls through the map. What it starts inside of is ignored, so below each surface it
	// goes on to the next one. A line would report the object it starts in again and again.
	constexpr float Radius = 1.f;
	constexpr int32 MostSurfaces = 64;
	Floors.clear();
	const FCollisionShape Ball = FCollisionShape::MakeSphere(Radius);
	double From = Top + Radius;
	for (int32 Count = 0; Count < MostSurfaces && From > Bottom; ++Count)
	{
		FHitResult Hit;
		if (!Trace(Hit, FVector(X, Y, From), FVector(X, Y, Bottom), Ball, Floor, false))
		{
			return;
		}
		if (Hit.bStartPenetrating)
		{
			From -= 20;
			continue;
		}
		const FVector Normal = Hit.ImpactNormal;
		if (Normal.Z > 0.05 && Hit.ImpactPoint.Z >= Bottom && Hit.ImpactPoint.Z <= Top)
		{
			Floors.push_back({Hit.ImpactPoint.Z, FMath::RadiansToDegrees(FMath::Acos(FMath::Min(Normal.Z, 1.0))), IdOf(Hit.GetComponent())});
		}
		From = Hit.ImpactPoint.Z - 2 * Radius;
	}
}

reuse::mapdoctor::Contact FMapDoctorProbe::Sweep(const reuse::mapdoctor::Vec& From, const reuse::mapdoctor::Vec& To, double Radius, double Height,
	reuse::mapdoctor::Geometry Shapes) const
{
	const double Half = FMath::Max(Height / 2, Radius);
	const FVector Up(0, 0, Half);
	const bool bVisible = Shapes == reuse::mapdoctor::Geometry::Visible;
	FHitResult Hit;
	reuse::mapdoctor::Contact Result;
	if (Trace(Hit, MapDoctor::ToUnreal(From) + Up, MapDoctor::ToUnreal(To) + Up,
			FCollisionShape::MakeCapsule(static_cast<float>(Radius), static_cast<float>(Half)), bVisible ? Visible : Solid, bVisible))
	{
		Result.bHit = true;
		Result.bStartsInside = Hit.bStartPenetrating;
		Result.Feet = Hit.Location.Z - Half;
		Result.Point = MapDoctor::ToCore(Hit.ImpactPoint);
		Result.Object = IdOf(Hit.GetComponent());
	}
	return Result;
}

reuse::mapdoctor::Object FMapDoctorProbe::Describe(std::int32_t Id) const
{
	return Known.IsValidIndex(Id) ? reuse::mapdoctor::Object{Known[Id].Name, Known[Id].bHidden} : reuse::mapdoctor::Object{};
}
