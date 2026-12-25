#include "HitRewindTestActor.h"

#include "Components/SceneComponent.h"
#include "GameFramework/Controller.h"

AHitRewindTestActor::AHitRewindTestActor()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Shooter = CreateDefaultSubobject<UHitRewindShooterComponent>(TEXT("Shooter"));
	Target = CreateDefaultSubobject<UHitRewindTargetComponent>(TEXT("Target"));
}

void AHitRewindTestActor::Begin()
{
	Shooter->OnShotFired.AddDynamic(this, &AHitRewindTestActor::HandleShot);
	Shooter->OnShotResult.AddDynamic(this, &AHitRewindTestActor::HandleResult);
	DispatchBeginPlay();
}

void AHitRewindTestActor::HandleShot(const FHitRewindShot& Shot)
{
	++Shots;
	LastShot = Shot;
}

void AHitRewindTestActor::HandleResult(const FHitRewindResult& Result)
{
	++Results;
	LastResult = Result;
}

float AHitRewindTestActor::TakeDamage(float Amount, const FDamageEvent& Event, AController* EventInstigator, AActor* Causer)
{
	++TimesDamaged;
	DamageTaken += Amount;
	return Amount;
}
