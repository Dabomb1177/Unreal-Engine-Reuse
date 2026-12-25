#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "PlaytestGameTypes.generated.h"

UENUM(BlueprintType)
enum class EPlaytestInterest : uint8
{
	/** Restores health. */
	Heal,
	/** Restores ammunition. */
	Ammo,
	/** Makes the player stronger: weapons, perks, doors worth buying. */
	Upgrade,
	/** A player who can be helped up. Found by itself. */
	Revive,
	/** Advances the game. */
	Objective
};

UENUM(BlueprintType)
enum class EPlaytestButton : uint8
{
	Jump,
	Crouch,
	Sprint,
	Fire,
	Interact,
	Reload
};

/** How a player is doing. */
USTRUCT(BlueprintType)
struct PLAYTESTBOTS_API FPlaytestPlayer
{
	GENERATED_BODY()

	/** False when dead or down. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	bool bAlive = true;

	/** Out of action, but can be helped up. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	bool bDown = false;

	/** Share of full health, 0 to 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	float Health = 1.f;

	/** Share of the most ammunition the player can carry, 0 to 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	float Ammo = 1.f;
};

/** Something that hurts players. */
USTRUCT(BlueprintType)
struct PLAYTESTBOTS_API FPlaytestThreat
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	TObjectPtr<AActor> Actor;

	/** How far away it can hurt a player, from feet to feet, in cm. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	float Reach = 150.f;

	/** It is trying to get at a player, so standing still is a fault. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	bool bHunting = true;
};

/** Something players want to go to. */
USTRUCT(BlueprintType)
struct PLAYTESTBOTS_API FPlaytestInterest
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	TObjectPtr<AActor> Actor;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	EPlaytestInterest Kind = EPlaytestInterest::Objective;

	/** How much a player wants it, 0 to 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	float Worth = 0.6f;
};

/** How far the game has come. */
USTRUCT(BlueprintType)
struct PLAYTESTBOTS_API FPlaytestProgress
{
	GENERATED_BODY()

	/** Any number that grows whenever something is achieved. Negative if there is none: soft locks are not looked for then. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	double Progress = -1.;

	/** Round, wave or level number. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	int32 Stage = 0;
};
