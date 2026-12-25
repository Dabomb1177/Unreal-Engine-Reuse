#pragma once

#include "Components/ActorComponent.h"
#include "Core/Unsticker.h"
#include "CoreMinimal.h"
#include "AntiStuckComponent.generated.h"

class ACharacter;
class UAntiStuckComponent;
class UAntiStuckSubsystem;
class UPathFollowingComponent;
class UPrimitiveComponent;

/** Same values as reuse::antistuck::Motion. */
UENUM(BlueprintType)
enum class EAntiStuckMotion : uint8
{
	Standing, Airborne, Flowing, Slowed, Suspicious, Queued, Stuck, Jittering, Orbiting, Jammed
};

/** Same values as reuse::antistuck::Cause. */
UENUM(BlueprintType)
enum class EAntiStuckCause : uint8
{
	None, WallCorner, Wall, StepTooHigh, LowObstacle, NarrowGap, CrowdJam, GoalUnreachable,
	OffNavmesh, TargetAbove, TargetBelow, Embedded, Orbiting, Unexplained
};

/** Same values as reuse::antistuck::Action. */
UENUM(BlueprintType)
enum class EAntiStuckAction : uint8
{
	None, Slide, SteerClear, StepUp, Hop, Squeeze, BackOff, Detour, Relocate
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FAntiStuckEvent, UAntiStuckComponent*, Component, EAntiStuckCause, Cause,
	EAntiStuckAction, Action);

/**
 * Add it to an AI character that walks with ordinary path following. It notices when the character
 * is stuck, finds out why, and frees it. Works on the server only and needs no replication, because
 * it moves the character through its normal movement component.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class ANTISTUCK_API UAntiStuckComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UAntiStuckComponent();

	/** Seconds without progress before it counts as stuck. Places that are already known take 0.3 s. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck", meta = (ClampMin = "0.4", ClampMax = "3", Units = "s"))
	float ConfirmTime = 1.f;

	/** Highest ledge it is helped onto by raising the step height for a moment. 0 turns this off. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck", meta = (ClampMin = "0", ClampMax = "150", Units = "cm"))
	float MaxAssistedStep = 65.f;

	/** Highest obstacle it may hop over or onto. 0 turns hopping off. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck", meta = (ClampMin = "0", ClampMax = "250", Units = "cm"))
	float MaxHopHeight = 110.f;

	/** Longest walk around an obstacle that it plans without the navmesh. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck", meta = (ClampMin = "100", ClampMax = "1500", Units = "cm"))
	float MaxLocalWalk = 450.f;

	/** Deepest drop it may walk off while it frees itself. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck", meta = (ClampMin = "0", ClampMax = "1000", Units = "cm"))
	float MaxDrop = 150.f;

	/** In a jam it may pass through other AI characters for a moment. Never through players or walls. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck")
	bool bMaySqueeze = true;

	/** When everything else has failed, move it to a place further along, but only while no player can see either place. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck")
	bool bMayRelocate = true;

	/** It is never relocated from or to a place closer to a player than this. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck", meta = (ClampMin = "0", Units = "cm", EditCondition = "bMayRelocate"))
	float RelocatePlayerDistance = 800.f;

	/** Walk back when it stands idle off the navmesh for 3 s, where no path can start. Only if it has followed a path before. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "AntiStuck")
	bool bReturnToNavmesh = true;

	/** It has just been found stuck. Action is None. */
	UPROPERTY(BlueprintAssignable, Category = "AntiStuck")
	FAntiStuckEvent OnStuck;

	/** It begins to do something about it. */
	UPROPERTY(BlueprintAssignable, Category = "AntiStuck")
	FAntiStuckEvent OnRecoveryStarted;

	/** It is on its way again. Action is what helped, or None when something else did. */
	UPROPERTY(BlueprintAssignable, Category = "AntiStuck")
	FAntiStuckEvent OnFreed;

	/** Nothing helped. It tries again later by itself; the game may want to respawn the character instead. */
	UPROPERTY(BlueprintAssignable, Category = "AntiStuck")
	FAntiStuckEvent OnGaveUp;

	/** Pause while the game moves or holds the character itself, such as during a climb. */
	UFUNCTION(BlueprintCallable, Category = "AntiStuck")
	void SetPaused(bool bInPaused);

	UFUNCTION(BlueprintPure, Category = "AntiStuck")
	bool IsPaused() const { return bPaused; }

	/** True while it controls the movement instead of path following. */
	UFUNCTION(BlueprintPure, Category = "AntiStuck")
	bool IsRecovering() const { return Helper.IsRecovering(); }

	UFUNCTION(BlueprintPure, Category = "AntiStuck")
	bool HasGivenUp() const { return Helper.HasGivenUp(); }

	UFUNCTION(BlueprintPure, Category = "AntiStuck")
	EAntiStuckMotion GetMotion() const { return static_cast<EAntiStuckMotion>(Helper.GetMotion()); }

	/** Why it is stuck, or was the last time. */
	UFUNCTION(BlueprintPure, Category = "AntiStuck")
	EAntiStuckCause GetCause() const { return static_cast<EAntiStuckCause>(Helper.GetCause()); }

	UFUNCTION(BlueprintPure, Category = "AntiStuck")
	EAntiStuckAction GetAction() const { return static_cast<EAntiStuckAction>(Helper.GetAction()); }

	const reuse::antistuck::Unsticker& GetHelper() const { return Helper; }

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	bool IsMovedByTheGame() const;
	void FindPathFollowing();
	reuse::antistuck::Sample Observe();
	FVector TakeCarried(const FVector& Feet);
	void Apply(const reuse::antistuck::Command& Order);
	/** Pass 0 for the character's own step height. */
	void SetStepHeight(float Height);
	void PassThroughCharacters(bool bPass);
	void Report(const reuse::antistuck::Command& Order);
	/** Leave the character as the game had it. */
	void LetGo();

	reuse::antistuck::Unsticker Helper;

	UPROPERTY(Transient)
	TObjectPtr<ACharacter> Character;

	UPROPERTY(Transient)
	TObjectPtr<UAntiStuckSubsystem> Shared;

	TWeakObjectPtr<UPathFollowingComponent> PathFollowing;
	TWeakObjectPtr<UPrimitiveComponent> LastBase;
	FTransform LastBaseTransform;
	FVector LastFeet = FVector::ZeroVector;

	/** The other characters it does not collide with now, nor they with it. */
	TArray<TWeakObjectPtr<ACharacter>> Passing;
	/** The character's own step height while another one is in force, otherwise negative. */
	float OwnStepHeight = -1.f;
	bool bPaused = false;
};
