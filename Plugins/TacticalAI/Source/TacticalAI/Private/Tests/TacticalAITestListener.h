#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TacticalAIComponent.h"
#include "UObject/Object.h"
#include "TacticalAITestListener.generated.h"

/** Stands for the game in the automation tests. */
UCLASS(Transient, HideDropdown)
class UTacticalAITestListener : public UObject
{
	GENERATED_BODY()

public:
	int32 Orders = 0;
	int32 States = 0;
	int32 Callouts = 0;
	bool bDestroys = false;

	UFUNCTION()
	void HandleOrder(UTacticalAIComponent* Component, const FTacticalOrder& Order)
	{
		++Orders;
		if (bDestroys)
		{
			Component->GetOwner()->Destroy();
		}
	}

	UFUNCTION()
	void HandleState(UTacticalAIComponent* Component, const FTacticalState& State) { ++States; }

	UFUNCTION()
	void HandleCallout(UTacticalAIComponent* Component, ETacticalCallout Callout) { ++Callouts; }
};
