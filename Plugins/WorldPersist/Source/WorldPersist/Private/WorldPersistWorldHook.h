#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "WorldPersistWorldHook.generated.h"

/** Exists only because a world subsystem hears that its world starts before any actor does. */
UCLASS()
class UWorldPersistWorldHook : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& World) override;
};
