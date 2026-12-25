#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "WorldPersistTypes.h"
#include "WorldPersistTestActors.generated.h"

class UWorldPersistComponent;

USTRUCT()
struct FWorldPersistTestStats
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Kills = 3;

	UPROPERTY()
	TArray<FString> Medals;
};

/** Only for this plugin's automation tests. */
UCLASS(NotPlaceable, NotBlueprintable, HideDropdown)
class AWorldPersistTestChest : public AActor, public IWorldPersistCustom
{
	GENERATED_BODY()

public:
	AWorldPersistTestChest();

	UPROPERTY()
	TObjectPtr<UWorldPersistComponent> Persist;

	UPROPERTY(SaveGame)
	int32 Gold = 10;

	UPROPERTY(SaveGame)
	bool bOpen = false;

	UPROPERTY(SaveGame)
	double Weight = 1.5;

	UPROPERTY(SaveGame)
	uint64 Serial = 0;

	UPROPERTY(SaveGame)
	FString Label;

	UPROPERTY(SaveGame)
	FName Kind;

	UPROPERTY(SaveGame)
	FText Title;

	UPROPERTY(SaveGame)
	EWorldPersistScope Mode = EWorldPersistScope::World;

	UPROPERTY(SaveGame)
	FVector Spot = FVector::ZeroVector;

	UPROPERTY(SaveGame)
	FWorldPersistTestStats Stats;

	UPROPERTY(SaveGame)
	TMap<FName, int32> Items;

	UPROPERTY(SaveGame)
	int32 Slots[3] = {};

	UPROPERTY(SaveGame)
	TObjectPtr<AWorldPersistTestChest> Partner;

	UPROPERTY(SaveGame)
	TArray<TObjectPtr<UActorComponent>> Others;

	UPROPERTY(SaveGame)
	TSubclassOf<AActor> Content;

	UPROPERTY()
	int32 NotSaved = 1;

	/** Saved through the interface. */
	double Custom = 0.;
	bool bLoadFinished = false;

	virtual void GatherPersistentData_Implementation(FWorldPersistData& Data) const override;
	virtual void ApplyPersistentData_Implementation(const FWorldPersistData& Data) override;
	virtual void AfterPersistentLoad_Implementation() override;
};

/** Only for this plugin's automation tests. */
UCLASS(NotPlaceable, NotBlueprintable, HideDropdown)
class AWorldPersistTestPawn : public APawn
{
	GENERATED_BODY()

public:
	AWorldPersistTestPawn();

	UPROPERTY()
	TObjectPtr<UWorldPersistComponent> Persist;

	UPROPERTY(SaveGame)
	int32 Gold = 0;
};

/** Only for this plugin's automation tests. */
UCLASS(NotPlaceable, NotBlueprintable, HideDropdown)
class AWorldPersistTestPlayerState : public APlayerState
{
	GENERATED_BODY()

public:
	AWorldPersistTestPlayerState();

	UPROPERTY()
	TObjectPtr<UWorldPersistComponent> Persist;

	UPROPERTY(SaveGame)
	int32 Gold = 0;
};
