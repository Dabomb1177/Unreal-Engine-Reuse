#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "QuestGraphSubsystem.generated.h"

class UQuestGraphTriggerComponent;

/** Starts the quests of a map without any set-up in the game: see bStartAutomatically in the settings. Knows its triggers. */
UCLASS()
class QUESTGRAPH_API UQuestGraphSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& World) override;

	/**
	 * Tries everything players, the game, chance and time can do with the quests in a file. Text is the full report.
	 * Returns true only if there are no errors and nothing was left untried.
	 */
	static bool CheckFile(const FString& Name, FString& Text);

	/** The triggers that are on the map now, on the server. */
	TArray<UQuestGraphTriggerComponent*> GetTriggers() const;
	void AddTrigger(UQuestGraphTriggerComponent* Trigger);
	void RemoveTrigger(UQuestGraphTriggerComponent* Trigger);

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	TArray<TWeakObjectPtr<UQuestGraphTriggerComponent>> Triggers;
};
