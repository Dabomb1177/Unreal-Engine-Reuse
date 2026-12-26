#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Engine/EngineTypes.h"
#include "TacticalAISettings.generated.h"

/** Project Settings > Game > Tactical AI. Read when a map starts. Costs are for the whole world, not for each agent. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Tactical AI"))
class TACTICALAI_API UTacticalAISettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override { return TEXT("Game"); }

	/** The pawn of every player is a target. Off: only what AddTarget names. */
	UPROPERTY(Config, EditAnywhere, Category = "Senses")
	bool bPlayersAreTargets = true;

	/** What blocks this channel blocks sight and bullets. */
	UPROPERTY(Config, EditAnywhere, Category = "Senses")
	TEnumAsByte<ECollisionChannel> SightChannel = ECC_Visibility;

	/** How many cm the steps of a target carry for each cm/s of its speed. 0: nobody hears steps. */
	UPROPERTY(Config, EditAnywhere, Category = "Senses", meta = (ClampMin = "0"))
	float StepNoise = 2.5f;

	/**
	 * Hears the Make Noise calls of targets. For that it replaces the one handler that the engine has for them, in all
	 * worlds of the process and until it ends. AI Perception and Pawn Sensing still get them, but another plugin that
	 * does the same does not. Off: call ReportNoise.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Senses")
	bool bHearMakeNoise = false;

	/** How many cm a Make Noise call of loudness 1 carries when it has no range of its own. */
	UPROPERTY(Config, EditAnywhere, Category = "Senses", meta = (ClampMin = "0"))
	float MakeNoiseRange = 3000.f;

	/** How many agents may hit the same target with guns at a time; the others shoot past it. 0: no limit. */
	UPROPERTY(Config, EditAnywhere, Category = "Difficulty", meta = (ClampMin = "0"))
	int32 ShootersPerTarget = 2;

	/** How many agents may strike the same target at a time; the others circle. 0: no limit. */
	UPROPERTY(Config, EditAnywhere, Category = "Difficulty", meta = (ClampMin = "0"))
	int32 StrikersPerTarget = 2;

	/** Slowly adjusts tactics to how each player fights. */
	UPROPERTY(Config, EditAnywhere, Category = "Difficulty")
	bool bAdapt = true;

	/** The most a player's habits may shift a decision, 0 to 1. */
	UPROPERTY(Config, EditAnywhere, Category = "Difficulty", meta = (ClampMin = "0", ClampMax = "1"))
	float AdaptationStrength = 0.6f;

	/** Seconds between steps. */
	UPROPERTY(Config, EditAnywhere, Category = "Cost", meta = (ClampMin = "0", ClampMax = "0.2"))
	float StepInterval = 0.05f;

	/** Line traces in a step to look for targets. Fewer: agents notice targets later when there are many of them. */
	UPROPERTY(Config, EditAnywhere, Category = "Cost", meta = (ClampMin = "3"))
	int32 SightTracesPerStep = 60;

	/** Line traces in a step to find cover and to check places. */
	UPROPERTY(Config, EditAnywhere, Category = "Cost", meta = (ClampMin = "8"))
	int32 MapTracesPerStep = 80;

	/** Navmesh queries in a step to keep up with where one can walk. Four times as many while there is new ground. */
	UPROPERTY(Config, EditAnywhere, Category = "Cost", meta = (ClampMin = "1"))
	int32 NavQueriesPerStep = 150;

	/** How many agents may think in one step. The others wait for the next one. */
	UPROPERTY(Config, EditAnywhere, Category = "Cost", meta = (ClampMin = "1"))
	int32 DecisionsPerStep = 8;

	/** Ground within this many cm of an agent or a target is kept in mind. */
	UPROPERTY(Config, EditAnywhere, Category = "Map", meta = (ClampMin = "1000"))
	float MapRadius = 5000.f;

	/** Distance in cm between the points at which the ground is examined. */
	UPROPERTY(Config, EditAnywhere, Category = "Map", meta = (ClampMin = "75", ClampMax = "400"))
	float MapSpacing = 150.f;

	UPROPERTY(Config, EditAnywhere, Category = "Map", meta = (ClampMin = "100", ClampMax = "100000"))
	int32 MaxMapPoints = 8000;

	/** Farthest cover and lines of fire that are considered, in cm. Raise it for archetypes that shoot farther. */
	UPROPERTY(Config, EditAnywhere, Category = "Map", meta = (ClampMin = "1000"))
	float MapSightRange = 4000.f;
};
