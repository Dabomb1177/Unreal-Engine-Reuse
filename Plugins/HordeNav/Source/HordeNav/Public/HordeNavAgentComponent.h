#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "HordeNavCommon.h"
#include "HordeNavAgentComponent.generated.h"

class APawn;
class UHordeNavSubsystem;
class UPawnMovementComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FHordeNavReachChanged, bool, bInReach);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FHordeNavCrossingChanged, const FHordeNavCrossingMove&, Crossing);

/**
 * Add this to an AI character and it joins the horde: it chases targets through the character's own
 * movement component. Nothing else may move it while the horde does. While it is held, has no target or no
 * route, or a player controls it, others may.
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

	/** Server. What the horde asks of this character now. False while it is held, crossing, in reach, waiting or without a route. Velocity in cm/s; Next is the point on the floor to head for; Remaining is the way left in centimetres, negative without a route or when it is not in the horde. */
	UFUNCTION(BlueprintPure, Category = "Horde Nav")
	bool GetWantedMove(FVector& OutVelocity, FVector& OutNext, float& OutRemaining) const;

	/** Server. On while somebody else moves this character for a moment, for instance to free it. It keeps its target, others go round it, and nothing is stopped or warned about. */
	UFUNCTION(BlueprintCallable, Category = "Horde Nav")
	void SetMovedByOthers(bool bOthers);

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
	UFUNCTION()
	void OnRep_PassesPawns();

	void BeginCrossing(const FHordeNavCrossingMove& Move, float InArcHeight);
	/** Moves the character along its crossing, to a landing that may change meanwhile. False when the crossing is over. */
	bool AdvanceCrossing(const FVector& Landing, float DeltaTime);
	void EndCrossing();
	void SetPassesPawns(bool bPass);

	/** Whether the horde leaves it alone for now, because somebody else moves it. */
	bool IsMovedByOthers() const;
	bool HasOwnMove() const;
	void Drive(const FVector& Velocity, float DeltaTime);
	/** Another system moving the same character makes it stutter. */
	void StopOtherMovement();
	void FaceTarget(float DeltaTime);
	/** Logs what keeps characters of this kind from moving well. */
	void CheckSetup(float NavigationRadius) const;

	UPROPERTY(ReplicatedUsing = OnRep_Crossing)
	FHordeNavCrossingMove Crossing;

	/** During a crossing, and after it until nobody stands in the same place, players and others walk through it instead of being pushed. */
	UPROPERTY(ReplicatedUsing = OnRep_PassesPawns)
	bool bPassesPawns = false;

	UPROPERTY(Transient)
	TObjectPtr<APawn> Pawn;

	UPROPERTY(Transient)
	TObjectPtr<UPawnMovementComponent> Movement;

	/** Number of the agent in the subsystem, or 0. */
	uint32 Handle = 0;
	EHordeNavState State = EHordeNavState::Idle;
	bool bHeld = false;
	bool bMovedByOthers = false;
	/** The horde has asked for a velocity that the character may not have used yet. */
	bool bDriven = false;
	bool bWarned = false;
	/** This crossing is carried out here, with the character's own movement switched off. */
	bool bCarried = false;
	bool bPawnsIgnored = false;
	/** ECollisionResponse and EMovementMode before the crossing. */
	uint8 ResponseBefore = 0;
	uint8 ModeBefore = 0;
	float CrossingTime = 0.f;
	float ArcHeight = 0.f;
	/** Where its feet would be without the arc. */
	FVector CrossingAt = FVector::ZeroVector;
	/** From the feet to the actor's location. */
	FVector FeetToActor = FVector::ZeroVector;
	double NextMovementCheck = 0.0;
	/** World time since when it has been without a controller, or a negative number. */
	double AloneSince = -1.0;
	/** World time since when it has had no route. */
	double LostSince = -1.0;
};
