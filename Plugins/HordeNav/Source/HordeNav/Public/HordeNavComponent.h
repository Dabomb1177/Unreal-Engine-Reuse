#pragma once

#include "Components/ActorComponent.h"
#include "Core/HordeNavCore.h"
#include "CoreMinimal.h"
#include "HordeNavComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FHordeNavValueChanged, int32, OldValue, int32, NewValue);

/** Template example: one value the server owns and every client sees. Replace it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class HORDENAV_API UHordeNavComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UHordeNavComponent();

	/** Server only. Returns false, and changes nothing, when called on a client. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	bool SetValue(int32 NewValue);

	UFUNCTION(BlueprintPure, Category = "HordeNav")
	int32 GetValue() const { return Value; }

	/** Fires on the server and on every client when the value changes. */
	UPROPERTY(BlueprintAssignable, Category = "HordeNav")
	FHordeNavValueChanged OnValueChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	reuse::hordenav::BoundedValue Rules{0, 100};

	UPROPERTY(ReplicatedUsing = OnRep_Value)
	int32 Value = 0;

	UFUNCTION()
	void OnRep_Value(int32 OldValue);
};
