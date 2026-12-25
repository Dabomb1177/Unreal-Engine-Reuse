#pragma once

#include "CoreMinimal.h"
#include "PlaytestGameTypes.h"
#include "PlaytestValue.h"
#include "PlaytestGameAdapter.generated.h"

class AController;
class APawn;
class UInputAction;

/**
 * What the bots need to know about a game and can do in it. The defaults go by the names in the project settings. Subclass it
 * in Blueprint or C++, override what does not fit, and choose the subclass as Adapter in the settings.
 */
UCLASS(Blueprintable)
class PLAYTESTBOTS_API UPlaytestGameAdapter : public UObject
{
	GENERATED_BODY()

public:
	virtual void PostInitProperties() override;
	virtual UWorld* GetWorld() const override;

	/** Asked ten times a second for every player. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	FPlaytestPlayer DescribePlayer(APawn* Pawn);

	/** Whether this pawn hurts players. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	bool IsEnemy(APawn* Pawn);

	/** Everything that hurts players right now, ten times a second. Default: living, visible pawns for which IsEnemy is true. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void GatherThreats(TArray<FPlaytestThreat>& Threats);

	/** Everything players may want, every ten seconds. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void GatherInterests(TArray<FPlaytestInterest>& Interests);

	/** Default: without a stage on the game state or game mode there is no progress; with one, every change of it, of a score or of the number of enemies counts. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	FPlaytestProgress GetProgress();

	/** Walk this way, called every frame. Default: movement input, as a player's stick would give. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void Move(APawn* Pawn, FVector Direction);

	/** Look this way. Default: the control rotation. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void Look(APawn* Pawn, FRotator Rotation);

	/** Called ten times a second while the button is held; bFirst is true the first time. Default: the input action or function the settings name for it. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void PressButton(APawn* Pawn, EPlaytestButton Button, bool bFirst);

	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void ReleaseButton(APawn* Pawn, EPlaytestButton Button);

	/** Give this player a new body. Server only. Default: removes the old one and lets the game mode restart the player. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void Respawn(AController* Player);

	/** Playing is over and recordings are about to be replayed. Damage to the bots is off already; stop anything else that would get in the way. */
	UFUNCTION(BlueprintNativeEvent, Category = "Playtest Bots")
	void PrepareReplays();

	/** Which values were found where, for the log and the report. */
	virtual FString DescribeSources() const;

	/** What these defaults looked for in vain during the run: ids like "no-health", with what that means and what to do about it. The report lists them as not judged. */
	virtual void DescribeGaps(TMap<FString, FString>& Gaps) const;

	/** Keeps the input actions down that belong to held buttons. Called every frame. */
	void HoldActions();

protected:
	/** Value as a share of Maximum, or of the highest value seen when the game has no maximum. */
	static float ShareOf(FPlaytestValue& Value, FPlaytestValue& Maximum, double& Highest, const AActor* Actor, float IfUnknown);

	FPlaytestValue Health, MaxHealth, Ammo, MaxAmmo, Dead, Down, EnemyHealth, EnemyDead, Stage;

private:
	/** An input action held down for a button. */
	struct FHeld
	{
		TWeakObjectPtr<APawn> Pawn;
		EPlaytestButton Button;
		TWeakObjectPtr<const UInputAction> Action;
	};
	TArray<FHeld> Held;
	TSet<EPlaytestButton> Pressed, Working; // Buttons used so far, and those that did something.
	bool bAskedHealth = false;
	double HighestHealth = 0., HighestAmmo = 0.;
	double LastStage = 0., LastScore = 0.;
	int32 Enemies = 0, LastEnemies = 0;
	int32 Achievements = 0;
};
