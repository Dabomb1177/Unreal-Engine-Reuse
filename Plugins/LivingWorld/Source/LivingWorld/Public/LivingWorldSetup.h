#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "LivingWorldData.h"
#include "LivingWorldSetup.generated.h"

/** Multipliers from 0 to 4. 1 is a lively world that neither freezes nor falls to one power. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldTuning
{
	GENERATED_BODY()

	/** Eagerness for war, raids and revenge. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0", ClampMax = "4"))
	float Aggression = 1.f;

	/** How much moves between places. Near 0, places that cannot feed themselves starve. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0", ClampMax = "4"))
	float Trade = 1.f;

	/** Blight and plague. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0", ClampMax = "4"))
	float Calamities = 1.f;

	/** Unrest, rebellion and fear of the strong. At 0 nobody rebels, and one power often takes half of the world. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0", ClampMax = "4"))
	float Resistance = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0", ClampMax = "4"))
	float RumourSpeed = 1.f;

	/** How fast stories grow and go wrong. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0", ClampMax = "4"))
	float RumourError = 1.f;

	/** Game days in a year of somebody's life. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "4", ClampMax = "400"))
	int32 DaysPerYear = 60;
};

USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldRegionSetup
{
	GENERATED_BODY()

	/** A region component with the same Region Name is this place. Empty: a name is made up. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FString Name;

	/** In metres on the map; only used for travel times. If two regions are at the same place, all are scattered instead. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FVector2D Position = FVector2D(0, 0);

	/** 0: by seed. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0"))
	int32 People = 0;

	/** What 1000 workers make in a day. Empty: by seed. 6000 food feeds a place well. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	TMap<ELivingWorldGood, int32> Output;

	/** The name of a faction in this asset. If no region has one, the factions spread out by themselves. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FString Owner;
};

USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldRoadSetup
{
	GENERATED_BODY()

	/** Names of regions in this asset. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FString From;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FString To;

	/** Game hours on the road. 0: by distance; neighbours are about 12 hours apart. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "0", ClampMax = "240"))
	int32 Hours = 0;
};

USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldFactionSetup
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FString Name;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FString Leader;

	/** The name of a region in this asset. Empty: far from the other capitals. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	FString Capital;

	/** Off: the first leader has the character below. Later leaders have their own. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	bool bRandomCharacter = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "-100", ClampMax = "100", EditCondition = "!bRandomCharacter"))
	int32 Aggression = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "-100", ClampMax = "100", EditCondition = "!bRandomCharacter"))
	int32 Greed = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "-100", ClampMax = "100", EditCondition = "!bRandomCharacter"))
	int32 Honour = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "-100", ClampMax = "100", EditCondition = "!bRandomCharacter"))
	int32 Caution = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World", meta = (ClampMin = "-100", ClampMax = "100", EditCondition = "!bRandomCharacter"))
	int32 Kindness = 0;
};

/** A starting world. Everything left empty is generated from the seed. */
UCLASS(BlueprintType)
class LIVINGWORLD_API ULivingWorldSetup : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Writes the generated regions, roads and factions into this asset, so that they can be changed by hand. */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Generate")
	void Generate();

	/** 0: the seed in the project settings. Generate then makes a different world every time. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World")
	int32 Seed = 0;

	/** Lands generated beyond Regions and the region components on the map. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World", meta = (ClampMin = "0", ClampMax = "250"))
	int32 MoreRegions = 16;

	/** Used if Factions is empty. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World", meta = (ClampMin = "1", ClampMax = "32"))
	int32 FactionCount = 6;

	/** The average, where Regions does not say. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World", meta = (ClampMin = "50", ClampMax = "100000"))
	int32 PeoplePerRegion = 800;

	/** Simulated before the world begins, so that it has a past. It takes about 0.1 ms a day for 24 regions, spread over frames. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World", meta = (ClampMin = "0", ClampMax = "3650"))
	int32 HistoryDays = 240;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World")
	FLivingWorldTuning Tuning;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World")
	TArray<FLivingWorldRegionSetup> Regions;

	/** Empty: places next to each other are joined. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World")
	TArray<FLivingWorldRoadSetup> Roads;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World")
	TArray<FLivingWorldFactionSetup> Factions;
};
