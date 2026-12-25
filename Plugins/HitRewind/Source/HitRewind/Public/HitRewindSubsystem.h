#pragma once

#include "Core/ShotJudge.h"
#include "CoreMinimal.h"
#include "HitRewindTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "HitRewindSubsystem.generated.h"

class AController;
class UHitRewindShooterComponent;
class UHitRewindTargetComponent;

/** A projectile on the server. */
USTRUCT()
struct FHitRewindFlight
{
	GENERATED_BODY()

	UPROPERTY()
	FHitRewindWeapon Weapon;

	reuse::hitrewind::Projectile Core;
	TWeakObjectPtr<UHitRewindShooterComponent> By;
	TWeakObjectPtr<AController> Instigator;
	TWeakObjectPtr<AActor> Body;
	int32 Number = 0;
	int32 WeaponIndex = 0;
	bool bDealsDamage = true;
};

/**
 * Remembers where every target was and judges shots. The components use it; games rarely need to.
 *
 * It ticks after actors have moved (all but those in the tick groups after physics) and before the network
 * sends, so a sample is what clients are about to receive.
 */
UCLASS()
class HITREWIND_API UHitRewindSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UHitRewindSubsystem* Get(const UObject* WorldContext);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Record every tick even without remote players. Servers with remote players always do. */
	bool bAlwaysRecord = false;

	/** Time of this world. It stops in a pause and slows down in slow motion, like everything that moves. */
	double Now() const;
	bool IsServer() const;

	/** One line per shooter, for a log. */
	FString DescribeShooters() const;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	friend class UHitRewindShooterComponent;
	friend class UHitRewindTargetComponent;

	bool IsRecording() const;
	void AddTarget(UHitRewindTargetComponent& Target);
	/** Its shapes have changed. False when that is not possible while keeping its past. */
	bool ReshapeTarget(UHitRewindTargetComponent& Target);
	/** Reads where every target is now. Bones only for those near the shot. */
	void SampleFor(const FHitRewindWeapon& Weapon, const FVector& Origin, const FVector& Direction);
	void SampleAll(double Time, float DeltaTime);
	/** Once in a while. Actors kept during seamless travel arrive here without another BeginPlay. */
	void AdoptTravellers();
	/** Once in a while: which targets need animating. */
	void ReviewTargets();

	/** Server. */
	void JudgeShot(UHitRewindShooterComponent& By, const FHitRewindRequest& Request, bool bLocal);
	void AdvanceFlights(double Time);
	void Deal(const FHitRewindWeapon& Weapon, const TArray<FHitRewindHit>& Hits, const TArray<FVector>& Directions,
		AController* Instigator, AActor* Causer);
	void SendDebug(UHitRewindShooterComponent& By, const FHitRewindRequest& Request, double Time);

	/** The shooter's machine: what the shot hits on this screen, and what to claim. */
	void Predict(UHitRewindShooterComponent& By, const FHitRewindWeapon& Weapon, FHitRewindRequest& Request,
		TArray<FHitRewindHit>& OutHits);
	/** What a camera ray meets first. */
	FVector FindAimPoint(UHitRewindShooterComponent& By, const FHitRewindWeapon& Weapon, const FVector& From, const FVector& Direction);

	void Convert(const std::vector<reuse::hitrewind::ShotHit>& From, float Damage, TArray<FHitRewindHit>& OutHits,
		TArray<FVector>* OutDirections) const;
	reuse::hitrewind::Friends SparedBy(const UHitRewindShooterComponent& By) const;

	reuse::hitrewind::PoseHistory History;
	reuse::hitrewind::ShotJudge Judge;
	reuse::hitrewind::ShotResult Scratch;
	std::vector<reuse::hitrewind::Hit> ScratchHits;

	TArray<TWeakObjectPtr<UHitRewindTargetComponent>> Targets;
	/** By history slot, to find the target of a hit. */
	TArray<TWeakObjectPtr<UHitRewindTargetComponent>> TargetOfSlot;
	TArray<TWeakObjectPtr<UHitRewindShooterComponent>> Shooters;

	UPROPERTY(Transient)
	TArray<FHitRewindFlight> Flights;

	double NextReview = 0;
	float PoseInterval = 1.f / 30;
};
