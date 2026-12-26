#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "QuestGraphTypes.h"
#include "QuestGraphPlayerComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FQuestGraphMyFactChanged, const FQuestGraphFact&, Fact);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FQuestGraphMyReward, FName, Reward, int32, Amount, FName, Quest);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FQuestGraphUseAnswered, FName, Event, EQuestGraphResult, Result);

/** What only one player gets to see. The server adds it to every player controller by itself. */
UCLASS(ClassGroup = (Reuse))
class QUESTGRAPH_API UQuestGraphPlayerComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UQuestGraphPlayerComponent();

	/** The `player` facts of this player that are not `secret`. */
	UPROPERTY(BlueprintReadOnly, ReplicatedUsing = OnRep_Facts, Category = "QuestGraph")
	TArray<FQuestGraphFact> Facts;

	/** On the server and on the player's own machine. */
	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphMyFactChanged OnMyFactChanged;

	/** On the player's own machine, for a message. The server hands the reward itself over in OnReward of the quests. */
	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphMyReward OnMyReward;

	/** On the player's own machine: what came of Use on a trigger with this event. */
	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphUseAnswered OnUseAnswered;

	/**
	 * Called by UQuestGraphTriggerComponent::Use on clients. The trigger is described by its event and place, because
	 * components of the map do not replicate. The server looks for it among those that the player can reach.
	 */
	UFUNCTION(Server, Reliable)
	void ServerUse(FName Event, FVector Where);

	UFUNCTION(Client, Reliable)
	void ClientUseAnswered(FName Event, EQuestGraphResult Result);

	UFUNCTION(Client, Reliable)
	void ClientReward(FName Reward, int32 Amount, FName Quest);

	/** Called by the quests on the server. */
	void ShowFacts(const TArray<FQuestGraphFact>& NewFacts);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	UFUNCTION()
	void OnRep_Facts(const TArray<FQuestGraphFact>& Old);

	double SecondStarted = 0;
	int32 UsesThisSecond = 0;
};
