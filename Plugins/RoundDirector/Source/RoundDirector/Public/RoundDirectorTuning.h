#pragma once

#include "Core/RoundTuning.h"
#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Templates/SubclassOf.h"
#include "RoundDirectorTuning.generated.h"

class AActor;

/** (Start + PerRound * (Round - 1)) * Growth ^ (rounds after GrowthFrom), held at Limit, then scaled by players. */
USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorCurve
{
	GENERATED_BODY()

	FRoundDirectorCurve() = default;
	FRoundDirectorCurve(float InStart, float InPerRound, int32 InGrowthFrom, float InGrowth, float InLimit, float InPerExtraPlayer)
		: Start(InStart), PerRound(InPerRound), GrowthFrom(InGrowthFrom), Growth(InGrowth), Limit(InLimit), PerExtraPlayer(InPerExtraPlayer)
	{
	}

	/** Round 1, one player. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curve")
	float Start = 1.f;

	/** Added every round. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curve")
	float PerRound = 0.f;

	/** Growth starts after this round. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curve")
	int32 GrowthFrom = 1;

	/** Multiplied in every round. 1.02 is 2% more per round. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curve")
	float Growth = 1.f;

	/** Highest value for a rising curve, lowest for a falling one, with one player. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curve")
	float Limit = 1.f;

	/** 0.5 adds half the one-player value for each player after the first. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Curve")
	float PerExtraPlayer = 0.f;
};

USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorArchetype
{
	GENERATED_BODY()

	/** Used by specials, spawn points, events and saves. Keep it once players have saves. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype")
	FName Name = TEXT("Basic");

	/** What to spawn. Empty uses the component's EnemyClass. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype")
	TSubclassOf<AActor> Class;

	/** Price in budget points. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "1"))
	int32 Cost = 1;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "1"))
	int32 UnlockRound = 1;

	/** Share of purchases relative to the other archetypes. 0 appears only in specials that name it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "0"))
	float Weight = 1.f;

	/** Most alive at once. 0 is no limit. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "0"))
	int32 MaxAlive = 0;

	/** Most in one round. 0 is no limit. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "0"))
	int32 MaxPerRound = 0;

	/** Between two spawns of this archetype. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "0", Units = "s"))
	float CooldownSeconds = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "0"))
	float HealthScale = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype", meta = (ClampMin = "0"))
	float SpeedScale = 1.f;

	/** Standing still is normal for this enemy, so it is never treated as stuck. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype")
	bool bStandsStill = false;

	/** Killing it always gives a drop. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Archetype")
	bool bGuaranteedDrop = false;
};

/** The share of enemies at least this fast grows from 0 before FirstRound to MaxShare in FullRound. */
USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorSpeedTier
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed", meta = (Units = "cm/s"))
	float Speed = 120.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed")
	int32 FirstRound = 1;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed")
	int32 FullRound = 1;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Speed", meta = (ClampMin = "0", ClampMax = "1"))
	float MaxShare = 1.f;
};

USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorSpecial
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special")
	FName Name;

	/** The first one comes in this round or up to MaxGap - MinGap rounds later. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "1"))
	int32 FirstRound = 5;

	/** Rounds between two of these, drawn evenly from MinGap to MaxGap. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "1"))
	int32 MinGap = 4;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "1"))
	int32 MaxGap = 6;

	/** Multiplies the budget. 0 with a boss is a boss alone. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "0"))
	float CountScale = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "0"))
	float HealthScale = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "0"))
	float SpeedScale = 1.f;

	/** Archetypes that come in this round, unlocked or not. Empty is the usual mix. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special")
	TArray<FName> Archetypes;

	/** Comes on top of the budget. None is no boss. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special")
	FName BossArchetype;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "1"))
	int32 BossCount = 1;

	/** 0.5 adds half of BossCount for each player after the first. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Special", meta = (ClampMin = "0"))
	float BossPerExtraPlayer = 0.f;
};

USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorDrop
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drop")
	FName Name;

	/** Spawned where the enemy died. Empty only fires OnDrop. The class must replicate for clients to see it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drop")
	TSubclassOf<AActor> Class;

	/** How many times it appears in each shuffled bag of drops. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drop", meta = (ClampMin = "0", ClampMax = "100"))
	int32 Tickets = 1;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drop", meta = (ClampMin = "1"))
	int32 UnlockRound = 1;

	/** 0 is no limit. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drop", meta = (ClampMin = "0"))
	int32 MaxPerRound = 0;
};

USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorFlow
{
	GENERATED_BODY()

	/** Before round 1. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ClampMin = "0", Units = "s"))
	float WarmupSeconds = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ClampMin = "0", Units = "s"))
	float IntermissionSeconds = 12.f;

	/** Nobody standing for this long during a round ends the match. Raise it for self-revives. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ClampMin = "0", Units = "s"))
	float GameOverDelay = 3.f;

	/** The same when a round should start, or while somebody who has just arrived has no pawn yet. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ClampMin = "0", Units = "s"))
	float NobodyReadySeconds = 60.f;

	/** Nobody connected for this long ends the match. Until then it waits. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ClampMin = "0", Units = "s"))
	float AbandonSeconds = 60.f;

	/** After game over. 0 waits for StartMatch. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ClampMin = "0", Units = "s"))
	float AutoRestartSeconds = 0.f;

	/** The match is won after this round. 0 is endless. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ClampMin = "0"))
	int32 FinalRound = 0;
};

/** Pacing only ever slows spawning. It never changes how many enemies come or how strong they are. */
USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorPacing
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing")
	bool bEnabled = true;

	/** Harm added by losing a full health bar. Harm is 0 to 1. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0"))
	float HarmPerHealthBar = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", ClampMax = "1"))
	float HarmPerTeammateDown = 0.2f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", ClampMax = "1"))
	float PressurePerNearMiss = 0.12f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", ClampMax = "1"))
	float PressurePerCloseKill = 0.05f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", Units = "cm"))
	float CloseRadius = 400.f;

	/** This many enemies inside CloseRadius is full pressure. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "1"))
	int32 CloseEnemiesForFullPressure = 6;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", ClampMax = "1"))
	float EmptyAmmoPressure = 0.4f;

	/** The most intensity pressure can cause without harm. Always below PeakAt, so kiting never earns relief. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", ClampMax = "1"))
	float PressureCeiling = 0.5f;

	/** Time for harm and pressure to halve with nobody close. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0.1", Units = "s"))
	float HalfLifeSeconds = 7.f;

	/** Intensity that starts a peak. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0.05", ClampMax = "1"))
	float PeakAt = 0.7f;

	/** Intensity that ends a relief once MinReliefSeconds have passed. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", ClampMax = "1"))
	float CalmAt = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", Units = "s"))
	float PeakSeconds = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", Units = "s"))
	float MinReliefSeconds = 8.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", Units = "s"))
	float MaxReliefSeconds = 25.f;

	/** At least this long between two reliefs. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", Units = "s"))
	float MinBuildSeconds = 25.f;

	/** Spawning returns to full speed over this long after a relief. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0", Units = "s"))
	float RampSeconds = 10.f;

	/** Spawn speed during relief. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0.05", ClampMax = "1"))
	float ReliefRate = 0.25f;

	/** Share of the player's part of the crowd allowed during relief. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ClampMin = "0.05", ClampMax = "1"))
	float ReliefCrowd = 0.5f;
};

USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorSpawning
{
	GENERATED_BODY()

	/** Never closer than this to a player on the same floor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float MinDistance = 700.f;

	/** Points this much higher or lower are on another floor and may be half as far away. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float FloorHeight = 250.f;

	/** Path lengths from IdealMin to IdealMax score best. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float IdealMin = 1500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float IdealMax = 3500.f;

	/** Up to three times as far when nothing nearer is usable. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float MaxDistance = 7000.f;

	/** A little wider than the camera, so turning does not reveal a spawn. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", ClampMax = "180", Units = "deg"))
	float ViewHalfAngleDegrees = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float ViewDistance = 10000.f;

	/** A point found in view is not considered again for this long. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "s"))
	float JustSeenSeconds = 1.f;

	/** Between two spawns at one point. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "s"))
	float ReuseSeconds = 1.5f;

	/** How long a used point stays less attractive. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0.1", Units = "s"))
	float RecentSeconds = 12.f;

	/** Enemies this near a point crowd it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float CrowdRadius = 300.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0"))
	float DistanceWeight = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0"))
	float RecentWeight = 0.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0"))
	float CrowdWeight = 0.5f;

	/** Prefers points the player is running towards. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0"))
	float AheadWeight = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0"))
	float RandomWeight = 0.3f;

	/** After this long without a hidden point, points in view but at least VisibleMinDistance away are used.
	 * After twice as long, any point in view that is not too close. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "s"))
	float VisibleAfterSeconds = 15.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float VisibleMinDistance = 2000.f;

	/** Paths are asked for again after this long, or after the player moved PathCacheDistance. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "s"))
	float PathCacheSeconds = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "0", Units = "cm"))
	float PathCacheDistance = 300.f;

	/** Most path searches in one update of the director, ten times a second. Shared evenly between the players. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ClampMin = "1"))
	int32 PathQueriesPerTick = 16;
};

/** Finds enemies that will never be fought and gives them back to the round. */
USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorWatch
{
	GENERATED_BODY()

	/** An enemy that stays within StuckRadius for this long, without fighting, is replaced. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "1", Units = "s"))
	float StuckSeconds = 15.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "1", Units = "cm"))
	float StuckRadius = 120.f;

	/** An enemy that neither comes near a player nor gets closer for this long is replaced. Near does not count
	 * without a path, once it has fought nobody for as long. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "1", Units = "s"))
	float UnengagedSeconds = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "0", Units = "cm"))
	float ContactRadius = 1000.f;

	/** An enemy a player can see gets this many times longer. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "1"))
	float SeenPatience = 3.f;

	/** Enemies replaced in one round, per enemy in it, before further ones are let go. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "0"))
	float ReplacementsPerEnemy = 2.f;

	/** An archetype that fails to spawn this often in a row, with no other enemy in the way, is let go for the round. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "1"))
	int32 SpawnFailuresBeforeSkip = 8;

	/** With nothing alive and no usable spawn point for this long, the rest of the round is let go. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "1", Units = "s"))
	float StarveSeconds = 45.f;

	/** Share of a round's enemies that may be let go, at least one. A round that lost more, or a boss, does not count
	 * and its rest is played again, so hiding wins nothing. 1 lets every round count. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ClampMin = "0", ClampMax = "1"))
	float FreeShare = 0.1f;
};

/** Every number of the director. The defaults play well from round 1 to 200 with 1 to 8 players. */
UCLASS(BlueprintType)
class ROUNDDIRECTOR_API URoundDirectorTuning : public UPrimaryDataAsset
{
	GENERATED_BODY()

public:
	URoundDirectorTuning();

	/** Points to spend on enemies. With the default archetype, the number of enemies. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FRoundDirectorCurve Budget = FRoundDirectorCurve(6.f, 2.5f, 1, 1.f, 300.f, 0.5f);

	/** Enemies alive at once. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FRoundDirectorCurve Concurrent = FRoundDirectorCurve(16.f, 1.f, 1, 1.f, 28.f, 0.25f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FRoundDirectorCurve Health = FRoundDirectorCurve(150.f, 100.f, 10, 1.02f, 2000000.f, 0.f);

	/** Seconds between spawns for the whole team. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	FRoundDirectorCurve SpawnInterval = FRoundDirectorCurve(2.f, 0.f, 1, 0.95f, 0.1f, -0.1f);

	/** Never more alive at once, whatever the curves say. Set it to what the server can run. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty", meta = (ClampMin = "1", ClampMax = "1000"))
	int32 MaxConcurrent = 64;

	/** Final cap on health. Up to 16777216 a float still registers single points of damage. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty", meta = (ClampMin = "1"))
	float HealthLimit = 16777216.f;

	/** Slowest first. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Difficulty")
	TArray<FRoundDirectorSpeedTier> Speeds;

	/** At most 64. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemies")
	TArray<FRoundDirectorArchetype> Archetypes;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemies")
	TArray<FRoundDirectorSpecial> Specials;

	/** Normal rounds guaranteed between two special rounds of any kind. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemies", meta = (ClampMin = "0"))
	int32 MinRoundsBetweenSpecials = 1;

	/** Zones that start closed, until SetZoneOpen. Any other zone starts open. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning")
	TArray<FName> ClosedZones;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Spawning", meta = (ShowOnlyInnerProperties))
	FRoundDirectorSpawning Spawning;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drops")
	TArray<FRoundDirectorDrop> Drops;

	/** Long-run average, with far fewer droughts and streaks than independent rolls. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drops", meta = (ClampMin = "0", ClampMax = "1"))
	float DropChancePerKill = 0.03f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drops", meta = (ClampMin = "0"))
	int32 MaxDropsPerRound = 4;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drops", meta = (ClampMin = "0", Units = "s"))
	float MinSecondsBetweenDrops = 5.f;

	/** Life of a spawned drop. 0 is forever. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Drops", meta = (ClampMin = "0", Units = "s"))
	float DropLifeSeconds = 30.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flow", meta = (ShowOnlyInnerProperties))
	FRoundDirectorFlow Flow;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pacing", meta = (ShowOnlyInnerProperties))
	FRoundDirectorPacing Pacing;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Watch", meta = (ShowOnlyInnerProperties))
	FRoundDirectorWatch Watch;

	/** The same values for the core. Names that match no archetype are added to OutProblems. */
	reuse::rounddirector::Tuning ToCore(TArray<FString>& OutProblems) const;

	/** What the core uses for a zone. None is 0, which is always open. */
	static uint64 ZoneToId(FName Zone);
};
