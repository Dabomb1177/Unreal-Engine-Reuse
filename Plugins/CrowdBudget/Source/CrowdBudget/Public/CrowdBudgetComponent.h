#pragma once

#include "Components/ActorComponent.h"
#include "Core/CrowdBudgetCore.h"
#include "CoreMinimal.h"
#include "CrowdBudgetComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FCrowdBudgetValueChanged, int32, OldValue, int32, NewValue);

/** Template example: one value the server owns and every client sees. Replace it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class CROWDBUDGET_API UCrowdBudgetComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UCrowdBudgetComponent();

	/** Server only. Returns false, and changes nothing, when called on a client. */
	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	bool SetValue(int32 NewValue);

	UFUNCTION(BlueprintPure, Category = "CrowdBudget")
	int32 GetValue() const { return Value; }

	/** Fires on the server and on every client when the value changes. */
	UPROPERTY(BlueprintAssignable, Category = "CrowdBudget")
	FCrowdBudgetValueChanged OnValueChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	reuse::crowdbudget::BoundedValue Rules{0, 100};

	UPROPERTY(ReplicatedUsing = OnRep_Value)
	int32 Value = 0;

	UFUNCTION()
	void OnRep_Value(int32 OldValue);
};
