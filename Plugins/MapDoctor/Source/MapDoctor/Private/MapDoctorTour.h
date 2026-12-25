#pragma once

#include "Containers/Ticker.h"
#include "CoreMinimal.h"
#include "MapDoctorReport.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "MapDoctorTour.generated.h"

class FJsonValue;
class UMapDoctorSubsystem;

/**
 * Runs the examination from the command line, one map after the other, and ends the game.
 *   -MapDoctor          the map that the game was started with
 *   -MapDoctor=All      every map in the folder from the settings
 *   -MapDoctor=A+B      these maps or folders, by package name
 */
UCLASS()
class UMapDoctorTour : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Deinitialize() override;

	void MapStarted(UMapDoctorSubsystem& Doctor);

private:
	UFUNCTION()
	void MapFinished(const FMapDoctorReport& Report);

	void Next();
	void SaveIndex() const;
	bool IsStillTravelling(float DeltaTime);

	struct FVisit
	{
		FString Map;
		/** Why there is no report. */
		FString Problem;
		int32 Findings = 0, Starts = 0;
		bool bDone = false, bPassed = false;
	};
	TArray<FVisit> Visits;
	int32 Current = INDEX_NONE;
	/** Frames since a map was asked for that has not started yet. */
	int32 FramesWaited = 0;
	FTSTicker::FDelegateHandle Watchdog;
};
