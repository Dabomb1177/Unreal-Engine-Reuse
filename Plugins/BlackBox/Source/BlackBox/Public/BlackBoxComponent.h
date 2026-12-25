#pragma once

#include "Components/ActorComponent.h"
#include "Core/BlackBoxCore.h"
#include "CoreMinimal.h"
#include "BlackBoxComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FBlackBoxValueChanged, int32, OldValue, int32, NewValue);

/** Template example: one value the server owns and every client sees. Replace it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class BLACKBOX_API UBlackBoxComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UBlackBoxComponent();

	/** Server only. Returns false, and changes nothing, when called on a client. */
	UFUNCTION(BlueprintCallable, Category = "BlackBox")
	bool SetValue(int32 NewValue);

	UFUNCTION(BlueprintPure, Category = "BlackBox")
	int32 GetValue() const { return Value; }

	/** Fires on the server and on every client when the value changes. */
	UPROPERTY(BlueprintAssignable, Category = "BlackBox")
	FBlackBoxValueChanged OnValueChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	reuse::blackbox::BoundedValue Rules{0, 100};

	UPROPERTY(ReplicatedUsing = OnRep_Value)
	int32 Value = 0;

	UFUNCTION()
	void OnRep_Value(int32 OldValue);
};
