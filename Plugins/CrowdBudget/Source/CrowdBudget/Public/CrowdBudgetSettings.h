#pragma once

#include "CoreMinimal.h"
#include "CrowdBudgetTypes.h"
#include "Engine/DeveloperSettings.h"
#include "CrowdBudgetSettings.generated.h"

/**
 * Project Settings > Game > Crowd Budget, saved in Config/DefaultGame.ini. Values for one platform go in
 * Config/<Platform>/<Platform>Game.ini. The defaults already differ between computers, consoles and phones.
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Crowd Budget"))
class CROWDBUDGET_API UCrowdBudgetSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UCrowdBudgetSettings();

	/**
	 * The time the game thread should need at most to update all actors in one frame, including the wait for
	 * animation. When the rest of the game takes too much of it, the budgets shrink. 0 = budgets never shrink.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Budgets", meta = (ClampMin = "0", Units = "ms"))
	float TargetMs = 10;

	/** The same on a dedicated server. */
	UPROPERTY(Config, EditAnywhere, Category = "Budgets", meta = (ClampMin = "0", Units = "ms"))
	float DedicatedServerTargetMs = 25;

	/** A dedicated server draws nothing, so its budgets are this many times larger. */
	UPROPERTY(Config, EditAnywhere, Category = "Budgets", meta = (ClampMin = "0"))
	float DedicatedServerBudgetScale = 2;

	/** The budgets never shrink below this share, however slow the rest of the game is. */
	UPROPERTY(Config, EditAnywhere, Category = "Budgets", meta = (ClampMin = "0", ClampMax = "1"))
	float MinBudgetShare = 0.25f;

	UPROPERTY(Config, EditAnywhere, Category = "Channels")
	FCrowdBudgetChannelSettings Animation;

	UPROPERTY(Config, EditAnywhere, Category = "Channels")
	FCrowdBudgetChannelSettings AI;

	UPROPERTY(Config, EditAnywhere, Category = "Channels")
	FCrowdBudgetChannelSettings Movement;

	UPROPERTY(Config, EditAnywhere, Category = "Channels")
	FCrowdBudgetChannelSettings Network;

	UPROPERTY(Config, EditAnywhere, Category = "Channels")
	FCrowdBudgetChannelSettings Cosmetic;

	/** Up to three channels of your own, for work that you do in On Update of the component. */
	UPROPERTY(Config, EditAnywhere, Category = "Channels")
	TArray<FCrowdBudgetChannelSettings> CustomChannels;

	/** Off: shadows are never touched. */
	UPROPERTY(Config, EditAnywhere, Category = "Channels")
	bool bManageShadows = true;

	/** A character this close to a player gets at least the combat level of each channel. Large ones from further away. */
	UPROPERTY(Config, EditAnywhere, Category = "Significance", meta = (ClampMin = "0", Units = "cm"))
	float MeleeRange = 300;

	/** At this distance closeness counts half. */
	UPROPERTY(Config, EditAnywhere, Category = "Significance", meta = (ClampMin = "1", Units = "cm"))
	float NearRange = 1500;

	/** Line traces per frame that find out on a server which characters are hidden from remote players. */
	UPROPERTY(Config, EditAnywhere, Category = "Significance", meta = (ClampMin = "0", ClampMax = "256"))
	int32 SightTestsPerFrame = 16;

	/** On a machine without a local player bDedicatedServer is true and nothing is drawn. */
	reuse::crowdbudget::CrowdConfig ToCore(bool bDedicatedServer) const;
};
