#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "AntiStuckTestMover.generated.h"

/** Moves its character along X, as a horde simulation does: without path following and without input. */
UCLASS(NotBlueprintable, NotBlueprintType)
class UAntiStuckTestMover : public UActorComponent
{
	GENERATED_BODY()

public:
	UFUNCTION()
	bool GetWantedMove(FVector& OutVelocity, FVector& OutNext, float& OutRemaining) const
	{
		OutVelocity = FVector(300, 0, 0);
		OutNext = FVector(1500, 0, 0);
		OutRemaining = 1500.f - static_cast<float>(GetOwner()->GetActorLocation().X);
		return !bWaits;
	}

	UFUNCTION()
	void SetMovedByOthers(bool bOthers)
	{
		bLent = bOthers;
		++TimesTold;
	}

	void Move() const
	{
		if (!bLent && !bWaits)
		{
			CastChecked<ACharacter>(GetOwner())->GetCharacterMovement()->RequestDirectMove(FVector(300, 0, 0), false);
		}
	}

	bool bWaits = false;
	bool bLent = false;
	int32 TimesTold = 0;
};

/** Has a function of the right name with other parameters, and must not be called. */
UCLASS(NotBlueprintable, NotBlueprintType)
class UAntiStuckTestStranger : public UActorComponent
{
	GENERATED_BODY()

public:
	UFUNCTION()
	bool GetWantedMove(FVector& OutVelocity) const { return true; }

	UFUNCTION()
	void SetMovedByOthers(bool bOthers) { ++TimesTold; }

	int32 TimesTold = 0;
};
