#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "QuestGraphSubsystem.generated.h"

/** Starts the quests of a map without any set-up in the game: see bStartAutomatically in the settings. */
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

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
};
