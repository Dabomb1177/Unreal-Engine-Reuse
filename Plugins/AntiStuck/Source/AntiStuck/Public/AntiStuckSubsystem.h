#pragma once

#include "Core/PlaceMemory.h"
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TimerManager.h"
#include "AntiStuckSubsystem.generated.h"

/**
 * What all characters of a world learn about the places where they get stuck. Except in shipping
 * builds, it writes them to Saved/AntiStuck/<Map>.json for whoever repairs the map.
 */
UCLASS()
class ANTISTUCK_API UAntiStuckSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Number of places in this world where a character got stuck. */
	UFUNCTION(BlueprintPure, Category = "AntiStuck")
	int32 GetNumPlaces() const { return Places.Num(); }

	/** Write the report now instead of within ten seconds. Returns the full path, empty when that failed. */
	UFUNCTION(BlueprintCallable, Category = "AntiStuck")
	FString WriteReport();

	/** Called by every component that starts to work in this world. Returns a different number each time. */
	uint32 Join();
	/** Allows only a few expensive searches per frame. */
	bool MayPlanNow();
	void NoteChange() { bChanged = true; }

	reuse::antistuck::PlaceMemory Places;

	virtual void Deinitialize() override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	void WriteChanges();

	FTimerHandle WriteTimer;
	uint32 Members = 0;
	uint64 PlanFrame = 0;
	int32 PlansThisFrame = 0;
	bool bChanged = false;
};
