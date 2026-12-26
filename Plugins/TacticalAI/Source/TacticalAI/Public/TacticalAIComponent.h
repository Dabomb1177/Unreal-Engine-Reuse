#pragma once

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "TacticalAITypes.h"
#include "TacticalAIComponent.generated.h"

class AController;
class UDamageType;
class UTacticalAIComponent;
class UTacticalAISubsystem;
class UTacticalArchetype;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FTacticalOrderEvent, UTacticalAIComponent*, Component, const FTacticalOrder&, Order);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FTacticalCalloutEvent, UTacticalAIComponent*, Component, ETacticalCallout, Callout);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FTacticalStateEvent, UTacticalAIComponent*, Component, const FTacticalState&, State);

/**
 * Add it to a character with an AI controller. It moves and turns the character, and asks the game through OnOrder to
 * shoot, strike, reload, throw and revive. Decisions are made on the server.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent, DisplayName = "Tactical AI"))
class TACTICALAI_API UTacticalAIComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTacticalAIComponent();

	// ---------------------------------------------------------------- set up before play

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	ETacticalPreset Preset = ETacticalPreset::Soldier;

	/** Used instead of the preset when set. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	TObjectPtr<UTacticalArchetype> Archetype;

	/** Agents with the same number fight together. -1: alone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "-1"))
	int32 Squad = 0;

	/** Off: call Join when the fight begins, for example for a character from a pool. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	bool bAutoJoin = true;

	/** Walks, turns and ducks by the AI controller. Off: the game follows the order itself. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	bool bMoveCharacter = true;

	/** Stops the behavior tree while there is something tactical to do, and restarts it afterwards. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	bool bPauseBehaviorTree = true;

	/** Damage, as Apply Damage counts it, that would kill a healthy agent. Says how frightening a hit is; it kills nobody. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0.01"))
	float HealthPoints = 100.f;

	// ---------------------------------------------------------------- what the game does, on the server

	/** Keep it up to date for better decisions. An agent whose health is set to 0 leaves the fight as dead. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	FTacticalStatus Status;

	/** Something about the order changed. Order.Serial differs when a new action begins. */
	UPROPERTY(BlueprintAssignable, Category = "Tactical AI")
	FTacticalOrderEvent OnOrder;

	/** The action of the order with this serial was carried out, or could not be. False: too late, or not the server. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool FinishAction(int32 Serial, bool bSuccess = true);

	/** False when it is not possible: on a client, twice, before BeginPlay, or on something that is not a pawn. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool Join();

	/**
	 * Call it with bDied when the character dies: comrades who see it lose heart. Happens by itself when the actor is
	 * destroyed, when its controller is gone, or when Status.Health is 0. Without bDied it only stops fighting.
	 */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool Leave(bool bDied);

	/** Only for games that do not use Apply Damage. Damage is a share of full health. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool ReportHit(float Damage, AActor* Attacker);

	/** Tells the agent where a target is, for example because of an alarm. Error in cm. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool TellAbout(AActor* Target, FVector Location, float Error = 300.f);

	/** Sets a fact that an action or goal of the archetype names. False when none does. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool SetFact(FName Fact, bool bValue);

	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	bool IsInFight() const { return AgentId >= 0; }

	/** Server only. AimAt and Destination are as new as the last step. */
	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	const FTacticalOrder& GetOrder() const
	{
		bOrderRead = true;
		return Order;
	}

	/** Why it does what it does, in words. */
	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	FString Explain() const;

	// ---------------------------------------------------------------- others who look after the character, on the server
	// Plugins such as AntiStuck and RoundDirector find these two by their names.

	/**
	 * What the agent asks of the character now. True while it walks: Velocity in cm/s, Next is the point on the floor to
	 * head for, Remaining the way left in cm. False while it holds a position, waits or acts, and then Remaining is 0;
	 * negative when it cannot get any closer, or when somebody else decides where it goes.
	 */
	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	bool GetWantedMove(FVector& OutVelocity, FVector& OutNext, float& OutRemaining) const;

	/** On while somebody else moves this character for a moment, for instance to free it. The agent keeps its plan. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	void SetMovedByOthers(bool bOthers);

	// ---------------------------------------------------------------- what everybody sees

	UPROPERTY(BlueprintAssignable, Category = "Tactical AI")
	FTacticalStateEvent OnStateChanged;

	/** The agent says something out loud. On every machine near enough to know the agent. */
	UPROPERTY(BlueprintAssignable, Category = "Tactical AI")
	FTacticalCalloutEvent OnCallout;

	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	const FTacticalState& GetState() const { return State; }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	friend UTacticalAISubsystem;

	bool HasLostController();
	void CheckAnswers(const FTacticalOrder& NewOrder, int32 Unanswered);
	/** Whether path following was asked to go where the order says. */
	bool IsOnTheWay() const;
	/** Takes over what the subsystem decided. */
	void Follow(const FTacticalOrder& NewOrder, const FTacticalState& NewState, const FVector& LookAt);
	void Move(const FVector& LookAt);
	void StopMoving();
	void Duck(bool bDown);
	void PauseBehaviorTree(bool bPause);

	UFUNCTION()
	void HandleDamage(AActor* DamagedActor, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser);

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastCallout(ETacticalCallout Callout);

	UFUNCTION()
	void OnRep_State();

	UPROPERTY(ReplicatedUsing = OnRep_State)
	FTacticalState State;

	UPROPERTY(Transient)
	FTacticalOrder Order;

	int32 AgentId = -1; // in the subsystem
	int32 Kind = -1;
	bool bMoving = false;
	bool bDucking = false;
	bool bTreePaused = false;
	bool bMovedByOthers = false;
	bool bHadController = false;
	float WayLeft = 0.f;     // see Order::WayLeft of the core
	float DamageTaken = 0.f; // since it joined

	// To find out whether the game does its part. Each warning comes once.
	mutable bool bOrderRead = false;
	bool bWarnedAboutOrders = false;
	bool bWarnedAboutAnswers = false;
	bool bWarnedAboutDeath = false;
	FVector MovingTo = FVector::ZeroVector;
	double MoveAskedAt = 0.;
};
