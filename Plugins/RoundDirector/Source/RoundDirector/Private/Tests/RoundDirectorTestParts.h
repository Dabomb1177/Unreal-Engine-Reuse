#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "RoundDirectorTestParts.generated.h"

/** Stands for what steers an enemy, such as HordeNav. */
UCLASS(NotBlueprintable, NotBlueprintType)
class URoundDirectorTestMover : public UActorComponent
{
	GENERATED_BODY()

public:
	UFUNCTION()
	bool GetWantedMove(FVector& OutVelocity, FVector& OutNext, float& OutRemaining) const
	{
		OutRemaining = Remaining;
		return bWants;
	}

	bool bWants = false;
	float Remaining = 500.f;
};

/** Stands for what frees an enemy, such as AntiStuck. */
UCLASS(NotBlueprintable, NotBlueprintType)
class URoundDirectorTestRescuer : public UActorComponent
{
	GENERATED_BODY()

public:
	UFUNCTION()
	bool IsRecovering() const { return bRecovering; }

	UFUNCTION()
	bool HasGivenUp() const { return bGivenUp; }

	bool bRecovering = false;
	bool bGivenUp = false;
};

/** Has a function of the same name that means something else, and must not be called. */
UCLASS(NotBlueprintable, NotBlueprintType)
class URoundDirectorTestStranger : public UActorComponent
{
	GENERATED_BODY()

public:
	UFUNCTION()
	bool IsRecovering(int32 Seconds) { return bCalled = true; }

	bool bCalled = false;
};
