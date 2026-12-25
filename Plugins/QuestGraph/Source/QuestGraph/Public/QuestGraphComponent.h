#pragma once

#include "Components/ActorComponent.h"
#include "Core/QuestGraphCore.h"
#include "CoreMinimal.h"
#include "QuestGraphComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FQuestGraphValueChanged, int32, OldValue, int32, NewValue);

/** Template example: one value the server owns and every client sees. Replace it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class QUESTGRAPH_API UQuestGraphComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UQuestGraphComponent();

	/** Server only. Returns false, and changes nothing, when called on a client. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	bool SetValue(int32 NewValue);

	UFUNCTION(BlueprintPure, Category = "QuestGraph")
	int32 GetValue() const { return Value; }

	/** Fires on the server and on every client when the value changes. */
	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphValueChanged OnValueChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	reuse::questgraph::BoundedValue Rules{0, 100};

	UPROPERTY(ReplicatedUsing = OnRep_Value)
	int32 Value = 0;

	UFUNCTION()
	void OnRep_Value(int32 OldValue);
};
