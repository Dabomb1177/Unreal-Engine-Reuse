#pragma once

#include "CoreMinimal.h"
#include "QuestGraphTypes.h"
#include "QuestGraphTestListener.generated.h"

class APlayerState;

/** Writes down what the quests announce, for the automation tests. */
UCLASS(NotBlueprintable, Transient)
class UQuestGraphTestListener : public UObject
{
	GENERATED_BODY()

public:
	TArray<FString> Heard;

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
