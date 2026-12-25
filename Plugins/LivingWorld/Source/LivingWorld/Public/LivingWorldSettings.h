#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "LivingWorldSettings.generated.h"

class ULivingWorldSetup;

/** Project Settings > Game > Living World. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Living World"))
class LIVINGWORLD_API ULivingWorldSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override;

	/** A world made by hand. Empty: one is generated around the region components on the map. */
	UPROPERTY(Config, EditAnywhere, Category = "World")
	TSoftObjectPtr<ULivingWorldSetup> Setup;

	/** The same seed gives the same history. 0: a new one for every new world. */
	UPROPERTY(Config, EditAnywhere, Category = "World")
	int32 Seed = 0;

	/** Lands beyond the map, which players only hear of. Not used with a Setup. */
	UPROPERTY(Config, EditAnywhere, Category = "World", meta = (ClampMin = "0", ClampMax = "250"))
	int32 DistantRegions = 16;

	/** Starts the world on maps without any region component too. */
	UPROPERTY(Config, EditAnywhere, Category = "World")
	bool bStartWithoutRegions = false;

	/** Game days in one real hour. */
	UPROPERTY(Config, EditAnywhere, Category = "Time", meta = (ClampMin = "0", ClampMax = "100000"))
	float DaysPerHour = 24.f;

	/** How fast the world goes on while the server is off, compared to when it is on. Needs saving. */
	UPROPERTY(Config, EditAnywhere, Category = "Time", meta = (ClampMin = "0", ClampMax = "10"))
	float OfflineSpeed = 0.1f;

	/** The most that can happen while the server is off, in game days. */
	UPROPERTY(Config, EditAnywhere, Category = "Time", meta = (ClampMin = "0", ClampMax = "3650"))
	int32 MaxOfflineDays = 120;

	/** The server spends about this on the simulation in one frame, and only if time is owed. */
	UPROPERTY(Config, EditAnywhere, Category = "Performance", meta = (ClampMin = "0.05", ClampMax = "20", Units = "ms"))
	float MaxMsPerFrame = 0.5f;

	/** The same while the past of a new world is simulated. Until that is done there is no new world. */
	UPROPERTY(Config, EditAnywhere, Category = "Performance", meta = (ClampMin = "0.05", ClampMax = "1000", Units = "ms"))
	float StartMsPerFrame = 10.f;

	/** How often what each player knows is brought up to date. */
	UPROPERTY(Config, EditAnywhere, Category = "Performance", meta = (ClampMin = "0.1", ClampMax = "60", Units = "s"))
	float RefreshSeconds = 1.f;

	/** If set, the server loads the world from this slot when it starts, and saves it there regularly and when it stops. */
	UPROPERTY(Config, EditAnywhere, Category = "Saving")
	FString SaveSlot;

	UPROPERTY(Config, EditAnywhere, Category = "Saving", meta = (ClampMin = "10", Units = "s"))
	float SaveSeconds = 300.f;
};
