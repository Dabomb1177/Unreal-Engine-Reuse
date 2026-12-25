#pragma once

#include "Components/ActorComponent.h"
#include "Core/ShotJudge.h"
#include "CoreMinimal.h"
#include "HitRewindTypes.h"
#include "HitRewindShooterComponent.generated.h"

class AController;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FHitRewindShotFired, const FHitRewindShot&, Shot);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FHitRewindShotResult, const FHitRewindResult&, Result);

/**
 * Lets a player or a bot shoot. Add it to the pawn (or to its controller, or to a weapon actor the pawn
 * owns) and call Fire on the machine that controls it.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class HITREWIND_API UHitRewindShooterComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UHitRewindShooterComponent();

	/** Up to 255 weapons, named by their place in this list. Starts with one rifle. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HitRewind")
	TArray<FHitRewindWeapon> Weapons;

	/** Deal damage with ApplyPointDamage. Off: do it yourself from OnShotResult on the server. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	bool bApplyDamage = true;

	/** Targets with the same team are not hit. 0 = no team. Set it on the server. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Replicated, Category = "HitRewind")
	uint8 Team = 0;

	/** Shoot, or for melee: the swing has just ended. Origin should be the pawn's eyes, the only place the
	 *  server accepts. Returns false when nothing was fired: too soon, no ammunition, not allowed or not
	 *  the machine that controls the pawn. Safe to call every frame while the trigger is held. */
	UFUNCTION(BlueprintCallable, Category = "HitRewind")
	bool Fire(int32 Weapon, FVector Origin, FVector Direction);

	/** Shoot from the eyes at what is in the middle of the screen, in first and in third person. */
	UFUNCTION(BlueprintCallable, Category = "HitRewind")
	bool FireFromView(int32 Weapon = 0);

	/** -1 when not counted. On the owning client this already includes shots still under way. */
	UFUNCTION(BlueprintPure, Category = "HitRewind")
	int32 GetAmmo(int32 Weapon) const;

	/** Server only. Reloads, pickups and weapons that were bought. Negative = stop counting. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "HitRewind")
	void SetAmmo(int32 Weapon, int32 Rounds);

	/** Server only. Forbid shooting while downed, dead or between rounds. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "HitRewind")
	void SetFiringAllowed(bool bAllowed);

	UFUNCTION(BlueprintPure, Category = "HitRewind")
	bool IsFiringAllowed() const { return bFiringAllowed; }

	/** Server only; empty elsewhere. */
	UFUNCTION(BlueprintPure, Category = "HitRewind")
	FHitRewindReport GetReport() const;

	/** For effects. On the shooter's machine at once, with the hits it sees; for others when they hear. */
	UPROPERTY(BlueprintAssignable, Category = "HitRewind")
	FHitRewindShotFired OnShotFired;

	/** The decision, on the server and on the shooter's machine. Show hit markers from this. */
	UPROPERTY(BlueprintAssignable, Category = "HitRewind")
	FHitRewindShotResult OnShotResult;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Network calls. Use Fire instead.

	/** Reliable: a lost shot would be a lost hit. */
	UFUNCTION(Server, Reliable)
	void ServerFire(const FHitRewindRequest& Request);

	UFUNCTION(Client, Reliable)
	void ClientResult(const FHitRewindResult& Result);

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastShot(uint8 Weapon, FVector_NetQuantize10 Origin, FVector_NetQuantizeNormal Direction, float CatchUpSeconds);

	UFUNCTION(Client, Unreliable)
	void ClientStamp(uint8 Id, double ServerTime, float RoundTrip);

	UFUNCTION(Server, Unreliable)
	void ServerEcho(uint8 Id);

	UFUNCTION(Client, Unreliable)
	void ClientDebug(const TArray<FHitRewindDebugShape>& Tested, FVector_NetQuantize10 Origin, FVector_NetQuantize10 End);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	friend class UHitRewindSubsystem;

	AController* FindController() const;
	/** The pawn that shoots, or the owner when there is none. */
	AActor* FindBody() const;
	/** A controller without a pawn cannot shoot: the client decides where a spectator is. */
	bool MayFire() const;
	/** On the server: a player on another machine controls this. */
	bool IsRemotePlayer() const;
	/** This machine calls Fire for this component. */
	bool IsControlledHere() const;

	void Update(double Now);
	/** Weapons can be added while playing. */
	void AddMissingAmmo();
	void PublishState();
	FHitRewindShot Describe(int32 Number, int32 Weapon, const FVector& Origin, const FVector& Direction, uint32 SpreadIndex) const;

	UPROPERTY(ReplicatedUsing = OnRep_State)
	FHitRewindShooterState State;

	UFUNCTION()
	void OnRep_State();

	UPROPERTY(Replicated)
	bool bFiringAllowed = true;

	/** Server. */
	reuse::hitrewind::Shooter Shooter;
	double NextStamp = 0;

	/** The machine that controls the pawn. */
	reuse::hitrewind::ShotPredictor Predictor;
	reuse::hitrewind::ClientClock Clock;
	struct FUnjudged
	{
		int32 Number = 0;
		int32 Weapon = 0;
	};
	TArray<FUnjudged> Unjudged;
	double PendingStamp = 0;
	float PendingRoundTrip = 0;
	bool bStampPending = false;
};
