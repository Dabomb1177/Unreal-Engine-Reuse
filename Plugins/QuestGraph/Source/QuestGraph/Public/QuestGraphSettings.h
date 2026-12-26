#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"

#include <string>

#include "QuestGraphSettings.generated.h"

/** Project Settings, Plugins, Quest Graph. Saved in Config/DefaultGame.ini. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Quest Graph"))
class QUESTGRAPH_API UQuestGraphSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** Where the .quest files are, relative to the project folder. */
	UPROPERTY(Config, EditAnywhere, Category = "QuestGraph")
	FString Folder = TEXT("Content/Quests");

	/** Gives the game state a quest component on every map that has a quest file of the same name. */
	UPROPERTY(Config, EditAnywhere, Category = "QuestGraph")
	bool bStartAutomatically = true;

	/** How long the place, facts and items of a player who lost the connection are kept, in seconds. */
	UPROPERTY(Config, EditAnywhere, Category = "QuestGraph", meta = (ClampMin = "0"))
	float ReconnectSeconds = 30.f;

	/** The same for the players of a save, after LoadQuests, because they may have to join and load the map first. */
	UPROPERTY(Config, EditAnywhere, Category = "QuestGraph", meta = (ClampMin = "0"))
	float SecondsAfterLoading = 120.f;

	/** Whether bots with a player state count as players, for example in `all players`. */
	UPROPERTY(Config, EditAnywhere, Category = "QuestGraph")
	bool bCountBots = false;

	/** The most states the checker tries for each quest before it gives up and says so. A thousand take up to 0.1 s. */
	UPROPERTY(Config, EditAnywhere, Category = "QuestGraph", meta = (ClampMin = "1"))
	int32 CheckerStates = 300000;

	/** The same for a hint in a running game, where the server waits for it. */
	UPROPERTY(Config, EditAnywhere, Category = "QuestGraph", meta = (ClampMin = "1"))
	int32 HintStates = 5000;

	virtual FName GetCategoryName() const override;

	/** The names of all quest files, without the ending. */
	static TArray<FString> FindFiles();
	static FString PathOf(const FString& Name);
	/** Reads a quest file as UTF-8. Returns false if there is none. */
	static bool ReadFile(const FString& Name, std::string& Text);
};
