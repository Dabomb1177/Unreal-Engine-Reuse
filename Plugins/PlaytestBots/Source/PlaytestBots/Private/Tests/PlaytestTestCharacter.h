#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "PlaytestTestCharacter.generated.h"

USTRUCT()
struct FPlaytestTestStats
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Charge = 7;
};

/** Laid out like an attribute of the gameplay ability system. */
USTRUCT()
struct FPlaytestTestAttribute
{
	GENERATED_BODY()

	UPROPERTY()
	float BaseValue = 80.f;
	UPROPERTY()
	float CurrentValue = 60.f;
};

/** A player pawn whose values and functions the bots have to find by name. */
UCLASS(NotBlueprintable, Transient)
class APlaytestTestCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	UFUNCTION()
	void StartFire() { ++FirePresses; }
	UFUNCTION()
	void StopFire() { ++FireReleases; }
	UFUNCTION()
	void Interact() { ++Interactions; }
	/** Not for a button: it needs a value. */
	UFUNCTION()
	void Reload(int32 Rounds) { Interactions += Rounds; }

	UFUNCTION(BlueprintPure, Category = "Test")
	float GetShield() const { return 12.f; }
	/** Changes something, so it must not be asked for a value. */
	UFUNCTION()
	float GetArmour() { ++Interactions; return 5.f; }

	UPROPERTY()
	float Health = 50.f;
	UPROPERTY()
	float MaxHealth = 200.f;
	UPROPERTY()
	int32 Ammo = 30;
	UPROPERTY()
	bool bIsDowned = false;
	UPROPERTY()
	FPlaytestTestStats Stats;
	UPROPERTY()
	FPlaytestTestAttribute Mana;

	int32 FirePresses = 0, FireReleases = 0, Interactions = 0;
};
