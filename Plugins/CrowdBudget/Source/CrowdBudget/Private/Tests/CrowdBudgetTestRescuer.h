#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "CrowdBudgetTestRescuer.generated.h"

/** Stands for a component that frees its character when it is stuck, like AntiStuck. */
UCLASS(NotBlueprintable, NotBlueprintType)
class UCrowdBudgetTestRescuer : public UActorComponent
{
	GENERATED_BODY()

public:
	UFUNCTION()
	bool IsRecovering() const { return bRecovering; }

	bool bRecovering = false;
};
