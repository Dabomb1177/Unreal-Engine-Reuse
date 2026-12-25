#pragma once

#include "Core/CrowdManager.h"
#include "CoreMinimal.h"
#include "CrowdBudgetTypes.h"
#include "Engine/EngineBaseTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "CrowdBudgetSubsystem.generated.h"

class APawn;
class UCrowdBudgetComponent;

/** Shares out the budgets between all characters with a Crowd Budget component in this world. */
UCLASS()
class CROWDBUDGET_API UCrowdBudgetSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintPure, Category = "CrowdBudget")
	FCrowdBudgetChannelReport GetChannelReport(ECrowdBudgetChannel Channel) const;

	/** What the console command CrowdBudget.Summary prints. */
	UFUNCTION(BlueprintPure, Category = "CrowdBudget")
	FString GetSummary() const;

	UFUNCTION(BlueprintPure, Category = "CrowdBudget")
	int32 GetNumCharacters() const { return Manager.Num(); }

	/**
	 * Call it after changing the settings while playing, for example in a graphics menu. They are used from the
	 * next frame on. Clears overrides.
	 */
	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	void ApplySettings() { bNewSettings = true; }

	/** Shows the summary on the screen in every frame. */
	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	void ShowSummary(bool bShow) { bShowSummary = bShow; }
	bool IsSummaryShown() const { return bShowSummary; }

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	friend UCrowdBudgetComponent;

	reuse::crowdbudget::CharacterId Register(UCrowdBudgetComponent* Component);
	void Unregister(reuse::crowdbudget::CharacterId Id);
	UCrowdBudgetComponent* Find(reuse::crowdbudget::CharacterId Id) const;
	bool IsEnabled(ECrowdBudgetChannel Channel) const;
	bool MayChangeShadows() const { return bManageShadows; }

	void Configure();
	void BeforeActors(UWorld* World, ELevelTick TickType, float DeltaSeconds);
	void AfterActors(UWorld* World, ELevelTick TickType, float DeltaSeconds);
	void FindViewers();
	void TestSight();
	void RunUpdates(int32 Channel);

	reuse::crowdbudget::CrowdManager Manager;
	TArray<TWeakObjectPtr<UCrowdBudgetComponent>> Components; // by CharacterId::Slot
	TArray<reuse::crowdbudget::Viewer> Viewers;
	TArray<TWeakObjectPtr<const APawn>> ViewerPawns; // same order
	TArray<reuse::crowdbudget::SightTest> SightTests;
	uint8 Enabled = 0; // bit N: channel N
	bool bManageShadows = true;
	bool bConfigured = false;
	bool bNewSettings = false;
	bool bShowSummary = false;

	bool bInFrame = false;
	uint64 FrameStart = 0;
	double UpdatesMs = 0; // in this frame
	double ActorsMs = 0;  // of the last frame, everything from the start of this budget to the end of all actors
	FDelegateHandle BeforeActorsHandle;
	FDelegateHandle AfterActorsHandle;
};
