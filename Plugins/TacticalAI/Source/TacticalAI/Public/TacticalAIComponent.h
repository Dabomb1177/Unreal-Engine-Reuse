#pragma once

#include "Components/ActorComponent.h"
#include "Core/TacticalAICore.h"
#include "CoreMinimal.h"
#include "TacticalAIComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FTacticalAIValueChanged, int32, OldValue, int32, NewValue);

/** Template example: one value the server owns and every client sees. Replace it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class TACTICALAI_API UTacticalAIComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTacticalAIComponent();

	/** Server only. Returns false, and changes nothing, when called on a client. */
	UFUNCTION(BlueprintCallable, Category = "TacticalAI")
	bool SetValue(int32 NewValue);

	UFUNCTION(BlueprintPure, Category = "TacticalAI")
	int32 GetValue() const { return Value; }

	/** Fires on the server and on every client when the value changes. */
	UPROPERTY(BlueprintAssignable, Category = "TacticalAI")
	FTacticalAIValueChanged OnValueChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	reuse::tacticalai::BoundedValue Rules{0, 100};

	UPROPERTY(ReplicatedUsing = OnRep_Value)
	int32 Value = 0;

	UFUNCTION()
	void OnRep_Value(int32 OldValue);
};
