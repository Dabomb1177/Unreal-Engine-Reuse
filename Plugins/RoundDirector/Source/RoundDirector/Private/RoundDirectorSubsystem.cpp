#include "RoundDirectorSubsystem.h"

#include "Engine/World.h"
#include "RoundDirectorComponent.h"
#include "RoundSpawnPoint.h"

URoundDirectorSubsystem* URoundDirectorSubsystem::Get(const UObject* InWorld)
{
	const UWorld* World = InWorld ? InWorld->GetWorld() : nullptr;
	return World ? World->GetSubsystem<URoundDirectorSubsystem>() : nullptr;
}

void URoundDirectorSubsystem::AddPoint(URoundSpawnPointComponent* Point)
{
	Points.AddUnique(Point);
	++Revision;
}

void URoundDirectorSubsystem::RemovePoint(URoundSpawnPointComponent* Point)
{
	Points.RemoveSwap(Point);
	++Revision;
}
