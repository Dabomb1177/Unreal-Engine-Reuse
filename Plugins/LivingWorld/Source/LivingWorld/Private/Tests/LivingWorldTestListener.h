#pragma once

#include "CoreMinimal.h"
#include "LivingWorldData.h"
#include "LivingWorldTestListener.generated.h"

class APlayerController;

/** Counts what the automation tests are told. */
UCLASS(NotBlueprintable, Transient)
class ULivingWorldTestListener : public UObject
{
	GENERATED_BODY()

public:
	UFUNCTION()
	void HandleWorldStarted() { ++Worlds; }

	UFUNCTION()
	void HandleRegionEntered(APlayerController* Player, const FLivingWorldPlace& Place) { Entered.Add(Place.Name); }

	UFUNCTION()
	void HandleNews(APlayerController* Player, const FLivingWorldNews& News) { Heard.Add(News.Text); }

	UFUNCTION()
	void HandleQuestOffered(APlayerController* Player, const FLivingWorldQuest& Quest) { Open.Add(Quest.Key); }

	UFUNCTION()
	void HandleQuestGone(APlayerController* Player, int64 Key) { bUnknownQuestGone |= Open.Remove(Key) == 0; }

	UFUNCTION()
	void HandleOwnerChanged(int32 Old, int32 New) { Owner = New; }

	TArray<FString> Entered;
	TArray<FString> Heard;
	TArray<int64> Open;
	int32 Owner = INDEX_NONE;
	int32 Worlds = 0;
	bool bUnknownQuestGone = false;
};
