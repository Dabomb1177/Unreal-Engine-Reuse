#pragma once

#include "CoreMinimal.h"
#include "TacticalAITypes.generated.h"

class AActor;

/** What an agent does with its hands. */
UENUM(BlueprintType)
enum class ETacticalVerb : uint8
{
	None,
	Fire,
	Suppress,
	Reload,
	Throw,
	Melee,
	Revive,
	Custom
};

/** The part an agent plays in its squad. */
UENUM(BlueprintType)
enum class ETacticalRole : uint8
{
	None,
	Suppress,
	Flank,
	Hold,
	Rush,
	Retreat,
	Rescue,
	Overwatch
};

/** Where an action takes place. */
UENUM(BlueprintType)
enum class ETacticalSpot : uint8
{
	Here,
	Cover,
	Attack,
	Flank,
	Melee,
	Search,
	Retreat,
	Ally,
	Leader,
	Post
};

/** What an agent says out loud, for players to hear and react to. */
UENUM(BlueprintType)
enum class ETacticalCallout : uint8
{
	Contact,
	LostTarget,
	TargetDown,
	FlankingLeft,
	FlankingRight,
	InPosition,
	Go,
	Suppressing,
	HoldingPosition,
	FallingBack,
	ManDown,
	Reloading,
	Throwing,
	Rescuing,
	NewLeader
};

UENUM(BlueprintType)
enum class ETacticalPreset : uint8
{
	/** Has a gun, uses cover, suppresses and flanks. */
	Soldier,
	/** Strikes with its hands, never breaks, takes the straight way. For bosses and heavy zombies. */
	Brute,
	/** Strikes with its hands, fast and wary, comes from the side and out of sight. */
	Stalker
};

/** What the game says about an agent. Everything has a default that works for agents without it. */
USTRUCT(BlueprintType)
struct TACTICALAI_API FTacticalStatus
{
	GENERATED_BODY()

	/** 0 to 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0", ClampMax = "1"))
	float Health = 1.f;

	/** Share of the magazine that is left, 0 to 1. At 0 the agent wants to reload. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0", ClampMax = "1"))
	float Ammo = 1.f;

	/** False when there is nothing left to reload with. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	bool bHasReserve = true;

	/** Grenades and the like. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0"))
	int32 Throwables = 0;

	/** Alive, but only a comrade can get it up again. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	bool bDowned = false;
};

/** What an agent should be doing right now. Server only. */
USTRUCT(BlueprintType)
struct TACTICALAI_API FTacticalOrder
{
	GENERATED_BODY()

	/** Changes with every new action. Hand it back in FinishAction. */
	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	int32 Serial = 0;

	/** False: nothing tactical to do. The game may do as it likes with the agent. */
	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	bool bActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	ETacticalVerb Verb = ETacticalVerb::None;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	FName Goal;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	FName Action;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	TObjectPtr<AActor> Target = nullptr;

	/** The comrade to help up, for Revive. */
	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	TObjectPtr<AActor> Ally = nullptr;

	/** Chest of the target, or where the agent believes it to be. Aim here rather than at Target. */
	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	FVector AimAt = FVector::ZeroVector;

	/** Shoot while this is true, also on the move. */
	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	bool bMayFire = false;

	/** False: shoot close by, because enough others are hitting this target already. */
	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	bool bAimToHit = false;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	bool bMove = false;

	/** The next point to walk to. */
	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	FVector Destination = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	bool bCrouch = false;
};

/** What everybody may see of an agent, for animation and sound. Replicated. */
USTRUCT(BlueprintType)
struct TACTICALAI_API FTacticalState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	bool bFighting = false;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	ETacticalRole Role = ETacticalRole::None;

	UPROPERTY(BlueprintReadOnly, Category = "Tactical AI")
	ETacticalVerb Verb = ETacticalVerb::None;

	bool operator==(const FTacticalState& Other) const { return bFighting == Other.bFighting && Role == Other.Role && Verb == Other.Verb; }
};
