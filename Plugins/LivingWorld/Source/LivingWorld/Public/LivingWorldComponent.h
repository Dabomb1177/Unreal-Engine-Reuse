#pragma once

#include "Components/ActorComponent.h"
#include "Core/LivingWorldCore.h"
#include "CoreMinimal.h"
#include "LivingWorldComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLivingWorldValueChanged, int32, OldValue, int32, NewValue);

/** Template example: one value the server owns and every client sees. Replace it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class LIVINGWORLD_API ULivingWorldComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	ULivingWorldComponent();

	/** Server only. Returns false, and changes nothing, when called on a client. */
	UFUNCTION(BlueprintCallable, Category = "LivingWorld")
	bool SetValue(int32 NewValue);

	UFUNCTION(BlueprintPure, Category = "LivingWorld")
	int32 GetValue() const { return Value; }

	/** Fires on the server and on every client when the value changes. */
	UPROPERTY(BlueprintAssignable, Category = "LivingWorld")
	FLivingWorldValueChanged OnValueChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	reuse::livingworld::BoundedValue Rules{0, 100};

	UPROPERTY(ReplicatedUsing = OnRep_Value)
	int32 Value = 0;

	UFUNCTION()
	void OnRep_Value(int32 OldValue);
};
