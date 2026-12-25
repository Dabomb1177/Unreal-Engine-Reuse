#include "WorldPersistWorldHook.h"

#include "Engine/World.h"
#include "WorldPersistSubsystem.h"

void UWorldPersistWorldHook::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	if (UWorldPersistSubsystem* Persist = UWorldPersistSubsystem::Get(&World))
	{
		Persist->StartWorld(World);
	}
}
