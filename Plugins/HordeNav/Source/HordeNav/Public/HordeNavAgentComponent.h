#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "HordeNavCommon.h"
#include "HordeNavAgentComponent.generated.h"

class APawn;
class UHordeNavSubsystem;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FHordeNavReachChanged, bool, bInReach);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FHordeNavCrossingChanged, const FHordeNavCrossingMove&, Crossing);

/**
 * Add this to an AI character and it joins the horde: it chases targets through the character's own
 * movement component. Nothing else may move it meanwhile, such as Move To.
 *
 * Runs on the server. Clients see the movement through normal replication and get the crossing events.
 */
UCLASS(ClassGroup = "AI", meta = (BlueprintSpawnableComponent))
class HORDENAV_API UHordeNavAgentComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UHordeNavAgentComponent();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	bool bCanDrop = true;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	bool bCanVault = true;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	bool bCanUseWindows = true;

	/** Turn to the target while standing next to it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HordeNav")
	bool bFaceTarget = true;

	/** Carry the character along an arc during a crossing. Off: move it yourself, for instance with root motion, and call Finish Crossing. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HordeNav")
	bool bMoveDuringCrossing = true;

	/** Join the horde when play begins. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	bool bAutoJoin = true;

	/** Server. In: the horde moves the character. Out: the game may use Move To, ragdoll or a pool. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void SetInHorde(bool bJoin);

	/** Server. Stand still and let others go round: while attacking, stunned or climbing out of the ground. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void SetHeld(bool bHold);

	/** Server. Chase only this target. None: choose freely again. False if it is not a target. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	bool ChaseOnly(AActor* Target);

	/** Server. Ends a crossing the game moves itself. The character continues from where it stands. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void FinishCrossing();

	/** Server. */
	UFUNCTION(BlueprintPure, Category = "HordeNav")
	EHordeNavState GetState() const { return State; }

	/** Server. Null when it has none. */
	UFUNCTION(BlueprintPure, Category = "HordeNav")
	AActor* GetTarget() const;

	/** Server. Length of the way that is left, in centimetres. */
	UFUNCTION(BlueprintPure, Category = "HordeNav")
	float GetRemainingDistance() const;

	UFUNCTION(BlueprintPure, Category = "HordeNav")
	const FHordeNavCrossingMove& GetCrossing() const { return Crossing; }

	/** Server. It got next to its target, or no longer is. */
	UPROPERTY(BlueprintAssignable, Category = "HordeNav")
	FHordeNavReachChanged OnReachChanged;

	/** Server and clients. Play the vault, window or drop animation. */
	UPROPERTY(BlueprintAssignable, Category = "HordeNav")
	FHordeNavCrossingChanged OnCrossingStarted;

	/** Server and clients. */
	UPROPERTY(BlueprintAssignable, Category = "HordeNav")
	FHordeNavCrossingChanged OnCrossingFinished;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	friend class UHordeNavSubsystem;

	UFUNCTION()
	void OnRep_Crossing(const FHordeNavCrossingMove& Previous);

	void BeginCrossing(const FHordeNavCrossingMove& Move, float InArcHeight);
	/** Moves the character along its crossing. True when it has arrived. */
	bool AdvanceCrossing(float DeltaTime);
	void EndCrossing();
	void Drive(const FVector& Velocity, float DeltaTime);
	/** Another system moving the same character makes it stutter. */
	void StopOtherMovement();

	UPROPERTY(ReplicatedUsing = OnRep_Crossing)
	FHordeNavCrossingMove Crossing;

	UPROPERTY(Transient)
	TObjectPtr<APawn> Pawn;

	/** Number of the agent in the subsystem, or 0. */
	uint32 Handle = 0;
	EHordeNavState State = EHordeNavState::Idle;
	bool bHeld = false;
	bool bWarned = false;
	uint8 ModeBefore = 0;
	float CrossingTime = 0.f;
	float ArcHeight = 0.f;
	/** From the feet to the actor's location. */
	FVector FeetToActor = FVector::ZeroVector;
	double NextMovementCheck = 0.0;
};
