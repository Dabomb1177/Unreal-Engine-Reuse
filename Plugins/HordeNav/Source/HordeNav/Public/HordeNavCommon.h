#pragma once

#include "CoreMinimal.h"
#include "Engine/NetSerialization.h"
#include "HordeNavCommon.generated.h"

class UHordeNavLinkComponent;

DECLARE_LOG_CATEGORY_EXTERN(LogHordeNav, Log, All);

/** What an agent is doing. Known on the server only. */
UENUM(BlueprintType)
enum class EHordeNavState : uint8
{
	/** Held, not steered, no targets, or routes not computed yet. */
	Idle,
	Travelling,
	/** Close to its target and moving to a place around it. */
	Engaging,
	/** Next to its target, and that is not too high or low to be hit. */
	InReach,
	/** Going through a window, over an obstacle or down a ledge. */
	Crossing,
	/** No target can be reached. */
	NoRoute,
	/** As near as it can get to a target that stands too high or low, on a car or a roof, or where no way leads. */
	OutOfReach
};

UENUM(BlueprintType)
enum class EHordeNavCrossing : uint8
{
	Drop,
	Vault,
	Window
};

/** One agent going through one link. Replicated, so every machine can play the animation. */
USTRUCT(BlueprintType)
struct HORDENAV_API FHordeNavCrossingMove
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	bool bActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	EHordeNavCrossing Kind = EHordeNavCrossing::Vault;

	/** Changes with every crossing. */
	UPROPERTY()
	uint8 Number = 0;

	/** The feet at both ends. */
	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	FVector_NetQuantize Start = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	FVector_NetQuantize End = FVector::ZeroVector;

	/** How long the crossing takes, to choose a play rate. */
	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	float Seconds = 1.f;

	/** Null for links that come from Nav Link Proxies. */
	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	TObjectPtr<UHordeNavLinkComponent> Link;
};

/** For a debug overlay or a log. */
USTRUCT(BlueprintType)
struct HORDENAV_API FHordeNavStats
{
	GENERATED_BODY()

	/** False until the walkable surface has been read. */
	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	bool bReady = false;

	/** Reading a changed surface. The old one is used meanwhile. */
	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	bool bRebuilding = false;

	/** The polygons of the navigation mesh made no sense, so it was sampled on a grid, which is coarser. See the log. */
	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	bool bSampled = false;

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	int32 Cells = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	int32 Agents = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	int32 AgentsWithoutRoute = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	int32 AgentsOutOfReach = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	int32 Targets = 0;

	/** Time of the last tick on the game thread, in milliseconds. */
	UPROPERTY(BlueprintReadOnly, Category = "HordeNav")
	float TickMs = 0.f;
};
