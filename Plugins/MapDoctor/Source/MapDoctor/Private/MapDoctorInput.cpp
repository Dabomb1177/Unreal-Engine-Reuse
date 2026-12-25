#include "MapDoctorInput.h"

#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerStart.h"
#include "MapDoctorConvert.h"
#include "MapDoctorSettings.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"

namespace
{
void ReadNavmesh(UWorld& World, reuse::mapdoctor::MapInput& Input)
{
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
	const FNavAgentProperties Agent(static_cast<float>(Input.Character.Radius), static_cast<float>(Input.Character.Height));
	const ARecastNavMesh* Mesh = Navigation ? Cast<ARecastNavMesh>(Navigation->GetNavDataForProps(Agent)) : nullptr;
	if (!Mesh)
	{
		return;
	}
	Input.NavAgent.Radius = Mesh->AgentRadius;
	Input.NavAgent.Height = Mesh->AgentHeight;
	Input.NavAgent.MaxSlopeDegrees = Mesh->AgentMaxSlope;
	Input.NavAgent.StepHeight = Mesh->GetAgentMaxStepHeight(ENavigationDataResolution::Default);

	TArray<NavNodeRef> Refs;
	TMap<NavNodeRef, int32> IndexOf;
	const auto Add = [&](NavNodeRef Ref) {
		if (const int32* Known = IndexOf.Find(Ref))
		{
			return *Known;
		}
		const int32 Index = Refs.Add(Ref);
		IndexOf.Add(Ref, Index);
		return Index;
	};
	TArray<FNavPoly> Polys;
	for (int32 Tile = 0; Tile < Mesh->GetNavMeshTilesCount(); ++Tile)
	{
		Polys.Reset();
		Mesh->GetPolysInTile(Tile, Polys);
		for (const FNavPoly& Poly : Polys)
		{
			Add(Poly.Ref);
		}
	}
	// Tiles only list the ground. Nav links are polygons as well and turn up as neighbours.
	TArray<NavNodeRef> Around;
	TArray<FVector> Corners;
	for (int32 Index = 0; Index < Refs.Num(); ++Index)
	{
		reuse::mapdoctor::NavPoly Poly;
		Corners.Reset();
		Mesh->GetPolyVerts(Refs[Index], Corners);
		for (const FVector& Corner : Corners)
		{
			Poly.Corners.push_back(MapDoctor::ToCore(Corner));
		}
		Around.Reset();
		Mesh->GetPolyNeighbors(Refs[Index], Around);
		for (const NavNodeRef Ref : Around)
		{
			Poly.Neighbors.push_back(Add(Ref));
		}
		Input.Nav.push_back(MoveTemp(Poly));
	}
}

void AddPlace(const AActor& Actor, std::vector<reuse::mapdoctor::Place>& Places)
{
	Places.push_back({MapDoctor::ToCore(Actor.GetActorNameOrLabel()), MapDoctor::ToCore(Actor.GetActorLocation())});
}
}

reuse::mapdoctor::Body MapDoctor::ReadBody(const ACharacter& Character)
{
	const UCapsuleComponent& Capsule = *Character.GetCapsuleComponent();
	const UCharacterMovementComponent& Movement = *Character.GetCharacterMovement();
	const FVector Scale = Capsule.GetRelativeScale3D();
	reuse::mapdoctor::Body Body;
	Body.Radius = Capsule.GetUnscaledCapsuleRadius() * FMath::Min(FMath::Abs(Scale.X), FMath::Abs(Scale.Y));
	Body.Height = 2 * Capsule.GetUnscaledCapsuleHalfHeight() * FMath::Abs(Scale.Z);
	Body.StepHeight = Movement.MaxStepHeight;
	Body.MaxSlopeDegrees = Movement.GetWalkableFloorAngle();
	Body.Speed = Movement.MaxWalkSpeed > 0 ? Movement.MaxWalkSpeed : 300;
	return Body;
}

reuse::mapdoctor::MapInput MapDoctor::ReadMap(UWorld& World, const ACharacter& Character, const UMapDoctorSettings& Settings, std::vector<std::string>& Notes)
{
	reuse::mapdoctor::MapInput Input;
	Input.Character = ReadBody(Character);
	ReadNavmesh(World, Input);

	const UClass* SpawnClass = Settings.SpawnPointClass.LoadSynchronous();
	for (TActorIterator<AActor> It(&World); It; ++It)
	{
		const AActor& Actor = **It;
		if (Actor.IsA(APlayerStart::StaticClass()))
		{
			AddPlace(Actor, Input.PlayerStarts);
		}
		if ((SpawnClass && Actor.IsA(SpawnClass)) || (!Settings.SpawnPointTag.IsNone() && Actor.ActorHasTag(Settings.SpawnPointTag)))
		{
			AddPlace(Actor, Input.Spawns);
		}
	}
	if (Settings.CharacterClass.IsNull())
	{
		Notes.push_back("No Character Class is set in Project Settings > Game > Map Doctor, so the engine's default character was used.");
	}
	if (Input.Spawns.empty() && !Input.PlayerStarts.empty())
	{
		Notes.push_back("No actor has the Spawn Point Class or Spawn Point Tag, so routes start at the player starts.");
		Input.Spawns.swap(Input.PlayerStarts);
	}
	return Input;
}

bool MapDoctor::IsNavmeshChanging(UWorld& World)
{
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
	return Navigation && Navigation->IsNavigationBuildInProgress();
}
