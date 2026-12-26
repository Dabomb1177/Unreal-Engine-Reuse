#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameStateBase.h"
#include "QuestGraphTypes.h"
#include "QuestGraphTestListener.generated.h"

class APlayerState;
class UQuestGraphComponent;

/** A game state that can pretend to be the copy on a client. */
UCLASS(NotBlueprintable, NotPlaceable, Transient)
class AQuestGraphTestState : public AGameStateBase
{
	GENERATED_BODY()

public:
	void BecomeClient() { SetRole(ROLE_SimulatedProxy); }
};

/** Writes down what the quests announce, for the automation tests. */
UCLASS(NotBlueprintable, Transient)
class UQuestGraphTestListener : public UObject
{
	GENERATED_BODY()

public:
	TArray<FString> Heard;

	/** If set, the game is saved the moment a quest is completed, as games do. */
	UPROPERTY()
	TObjectPtr<UQuestGraphComponent> ToSave;
	FString Save;

	UFUNCTION()
	void HearQuest(const FQuestGraphQuest& Quest);
	UFUNCTION()
	void HearStep(const FQuestGraphStep& Step);
	UFUNCTION()
	void HearFailure(FName Quest, FName Step);
	UFUNCTION()
	void HearReward(FName Reward, int32 Amount, APlayerState* Player, FName Quest);

	int32 Count(const FString& What) const;
};
