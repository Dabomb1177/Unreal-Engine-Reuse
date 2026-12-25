#pragma once

#include "ArenaEconomyComponent.h"
#include "ArenaEconomyTypes.h"
#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "ArenaEconomyTestListener.generated.h"

/** Writes down what the delegates say. Only for the automation tests. */
UCLASS(NotBlueprintable, NotBlueprintType)
class UArenaEconomyTestListener : public UObject
{
	GENERATED_BODY()

public:
	UFUNCTION()
	void OnDoor(FName Door, bool bOpen) { Heard.Add(FString::Printf(TEXT("%s %s"), *Door.ToString(), bOpen ? TEXT("open") : TEXT("closed"))); }

	UFUNCTION()
	void OnItem(APlayerState* Player, FName Item, EArenaItemChange Change, int32 Amount)
	{
		Heard.Add(FString::Printf(TEXT("%s %d %d"), *Item.ToString(), int32(Change), Amount));
	}

	UFUNCTION()
	void OnAnswer(const FArenaResult& Result) { Answers.Add(Result); }

	TArray<FString> Heard;
	TArray<FArenaResult> Answers;
};

/** An arena that lets the test say who joins. */
UCLASS(NotBlueprintable, NotBlueprintType)
class UArenaEconomyTestArena : public UArenaEconomyComponent
{
	GENERATED_BODY()

public:
	virtual FString GetPlayerKey_Implementation(APlayerState* Player) override { return NextKey; }

	FString NextKey;
};
