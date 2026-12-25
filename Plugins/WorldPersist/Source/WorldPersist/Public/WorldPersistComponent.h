#pragma once

#include "Components/ActorComponent.h"
#include "Core/WorldPersistCore.h"
#include "CoreMinimal.h"
#include "WorldPersistComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FWorldPersistValueChanged, int32, OldValue, int32, NewValue);

/** Template example: one value the server owns and every client sees. Replace it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class WORLDPERSIST_API UWorldPersistComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UWorldPersistComponent();

	/** Server only. Returns false, and changes nothing, when called on a client. */
	UFUNCTION(BlueprintCallable, Category = "WorldPersist")
	bool SetValue(int32 NewValue);

	UFUNCTION(BlueprintPure, Category = "WorldPersist")
	int32 GetValue() const { return Value; }

	/** Fires on the server and on every client when the value changes. */
	UPROPERTY(BlueprintAssignable, Category = "WorldPersist")
	FWorldPersistValueChanged OnValueChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	reuse::worldpersist::BoundedValue Rules{0, 100};

	UPROPERTY(ReplicatedUsing = OnRep_Value)
	int32 Value = 0;

	UFUNCTION()
	void OnRep_Value(int32 OldValue);
};
