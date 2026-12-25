#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "UObject/SoftObjectPtr.h"

#include "BlackBoxSettings.generated.h"

class AActor;

/** Project Settings > Game > Black Box. Changes count from the next recording. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Black Box"))
class BLACKBOX_API UBlackBoxSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** The command line switch -NoBlackBox turns recording off for one run. */
	UPROPERTY(Config, EditAnywhere, Category = "Recording")
	bool bEnabled = true;

	/** Follow every pawn: when it appears and disappears, where it is, and the damage it takes. */
	UPROPERTY(Config, EditAnywhere, Category = "Recording")
	bool bTrackPawns = true;

	/** Follow actors of these classes too, for example doors and power-ups. */
	UPROPERTY(Config, EditAnywhere, Category = "Recording")
	TArray<TSoftClassPtr<AActor>> AlsoTrack;

	/** For each tracked actor that moves. */
	UPROPERTY(Config, EditAnywhere, Category = "Recording", meta = (ClampMin = 0, ClampMax = 30, Units = "Hertz"))
	float PositionsPerSecond = 2;

	/** Frames that take longer also become an important "hitch" event. */
	UPROPERTY(Config, EditAnywhere, Category = "Recording", meta = (ClampMin = 1, Units = "Milliseconds"))
	float HitchMilliseconds = 100;

	UPROPERTY(Config, EditAnywhere, Category = "Recording")
	bool bRecordLogErrors = true;

	UPROPERTY(Config, EditAnywhere, Category = "Recording")
	bool bRecordLogWarnings = false;

	/** Above this rate, an event type that is not important is sampled. Counts and sums stay right on average. */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = 1))
	int32 MaxEventsPerSecond = 2000;

	/** All recordings in Saved/BlackBox together. Details are deleted first, then the oldest recordings. */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = 16, Units = "Megabytes"))
	int32 MaxFolderMegabytes = 1024;

	/** Recent events kept in memory for questions inside the game. */
	UPROPERTY(Config, EditAnywhere, Category = "Limits", meta = (ClampMin = 1, ClampMax = 256, Units = "Megabytes"))
	int32 MemoryMegabytes = 6;
};
