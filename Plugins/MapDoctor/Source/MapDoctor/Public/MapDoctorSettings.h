#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "MapDoctorReport.h"
#include "MapDoctorSettings.generated.h"

class AActor;
class ACharacter;

/** Project Settings > Game > Map Doctor. Set Character Class and one of the two spawn point options. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Map Doctor"))
class MAPDOCTOR_API UMapDoctorSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** The enemy that has to get around: its capsule, collision and movement limits are used. Take the widest one. */
	UPROPERTY(Config, EditAnywhere, Category = "Map")
	TSoftClassPtr<ACharacter> CharacterClass;

	/** Actors of this class mark where AI appears. */
	UPROPERTY(Config, EditAnywhere, Category = "Map")
	TSoftClassPtr<AActor> SpawnPointClass;

	/** Actors with this tag mark where AI appears, too. */
	UPROPERTY(Config, EditAnywhere, Category = "Map")
	FName SpawnPointTag = TEXT("AISpawn");

	/** Every map in this folder and below is examined by -MapDoctor=All. */
	UPROPERTY(Config, EditAnywhere, Category = "Map")
	FString MapFolder = TEXT("/Game/Maps");

	/** Doors and barricades that open in play. Their collision is off during a run. For the navmesh to lead through
	 *  them, it has to be built without them or with dynamic modifiers: see the README. */
	UPROPERTY(Config, EditAnywhere, Category = "Map")
	TArray<TSoftClassPtr<AActor>> OpenClasses;

	/** Actors with this tag count as open, too. */
	UPROPERTY(Config, EditAnywhere, Category = "Map")
	FName OpenTag = TEXT("OpensInPlay");

	/** Added to the name of every map that -MapDoctor=... opens. The default is a game mode without rules, so that no
	 *  round starts and no menu appears. Empty: the map's own game mode. */
	UPROPERTY(Config, EditAnywhere, Category = "Map")
	FString TravelOptions = TEXT("game=/Script/Engine.GameModeBase");

	/** Characters sent across the map to confirm the findings. They ignore each other. 0: only examine. */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = "0", ClampMax = "256"))
	int32 Walkers = 64;

	/** Distance between samples. Never more than three quarters of the character's radius. */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = "10", ClampMax = "50", Units = "cm"))
	float CellSize = 25.f;

	/** A narrow place is a choke point when this many characters... */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = "1"))
	int32 HordeSize = 24;

	/** ...need longer than this to pass. */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = "1", Units = "s"))
	float MaxHordeSeconds = 15.f;

	/** Spawn points that a player start sees from closer than this are reported. 0: never. */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = "0", Units = "cm"))
	float ViewDistance = 3000.f;

	/** A map fails on findings at least this bad. */
	UPROPERTY(Config, EditAnywhere, Category = "Gate")
	EMapDoctorSeverity FailAt = EMapDoctorSeverity::Major;

	/** Folder in the project with accepted reports. With one, a map only fails on findings it does not list. */
	UPROPERTY(Config, EditAnywhere, Category = "Gate")
	FString BaselineFolder = TEXT("MapDoctor");

	virtual FName GetCategoryName() const override { return TEXT("Game"); }
};
