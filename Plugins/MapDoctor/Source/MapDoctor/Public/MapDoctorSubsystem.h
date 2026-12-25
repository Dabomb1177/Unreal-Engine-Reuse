#pragma once

#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"
#include "MapDoctorReport.h"
#include "MapDoctorWalkers.h"
#include "Subsystems/WorldSubsystem.h"
#include "MapDoctorSubsystem.generated.h"

class AActor;
class ACharacter;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FMapDoctorFinished, const FMapDoctorReport&, Report);

/**
 * Examines the loaded map, sends walkers across it and writes a report to Saved/MapDoctor.
 * Does nothing until it is asked to: by StartRun, by the console or by the command line.
 */
UCLASS()
class MAPDOCTOR_API UMapDoctorSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Starts a run. False on a client, outside play, and while a run is going on. The game stands still
	 *  for some seconds while the map is examined. */
	UFUNCTION(BlueprintCallable, Category = "Map Doctor")
	bool StartRun();

	UFUNCTION(BlueprintPure, Category = "Map Doctor")
	bool IsRunning() const { return Phase != EPhase::Idle; }

	/** The report of this map, from this session or from an earlier one. False if there is none. */
	UFUNCTION(BlueprintCallable, Category = "Map Doctor")
	bool GetReport(FMapDoctorReport& Report) const;

	/** Draws the findings of GetReport into the world. Works in the editor's viewport as well. */
	UFUNCTION(BlueprintCallable, Category = "Map Doctor")
	bool DrawFindings(float Seconds = 60.f) const;

	/** The report is complete and saved. */
	UPROPERTY(BlueprintAssignable, Category = "Map Doctor")
	FMapDoctorFinished OnFinished;

	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual bool IsTickable() const override { return IsRunning(); }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual TStatId GetStatId() const override;

private:
	enum class EPhase : uint8 { Idle, Opening, Settling, Walking };

	void OpenDoors();
	bool HasSettled(float DeltaTime);
	void ExamineMap();
	void Finish();

	EPhase Phase = EPhase::Idle;
	float SettledFor = 0.f;
	double StartedAt = 0;

	UPROPERTY(Transient)
	TSubclassOf<ACharacter> CharacterClass;

	/** Actors whose collision is off during the run. */
	TArray<TWeakObjectPtr<AActor>> Opened;

	reuse::mapdoctor::Survey Survey;
	FMapDoctorWalkers Walkers;
};
