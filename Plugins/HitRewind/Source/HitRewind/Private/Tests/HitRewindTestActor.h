#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HitRewindShooterComponent.h"
#include "HitRewindTargetComponent.h"
#include "HitRewindTestActor.generated.h"

/** For the automation tests: shoots, is shot and counts what happens to it. */
UCLASS(NotBlueprintable, NotPlaceable, Transient)
class AHitRewindTestActor : public AActor
{
	GENERATED_BODY()

public:
	AHitRewindTestActor();

	/** A world without a game mode does not begin play for its actors. */
	void Begin();

	UFUNCTION()
	void HandleShot(const FHitRewindShot& Shot);

	UFUNCTION()
	void HandleResult(const FHitRewindResult& Result);

	virtual float TakeDamage(float Amount, const FDamageEvent& Event, AController* EventInstigator, AActor* Causer) override;

	UPROPERTY()
	TObjectPtr<UHitRewindShooterComponent> Shooter;

	UPROPERTY()
	TObjectPtr<UHitRewindTargetComponent> Target;

	UPROPERTY()
	FHitRewindShot LastShot;

	UPROPERTY()
	FHitRewindResult LastResult;

	int32 Shots = 0;
	int32 Results = 0;
	int32 TimesDamaged = 0;
	float DamageTaken = 0.f;
};
