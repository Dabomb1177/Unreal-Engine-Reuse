#pragma once

#include "BlackBox.h"
#include "Containers/Ticker.h"
#include "Core/BlackBoxMotion.h"
#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "UObject/ObjectKey.h"
#include "UObject/WeakObjectPtr.h"

#include "BlackBoxSubsystem.generated.h"

class ABlackBoxClock;
class AActor;
class AController;
class UDamageType;
class UWorld;
struct FBlackBoxNumber;
struct FBlackBoxReading;

/**
 * Starts by itself, records the basics and keeps the recording that FBlackBox::For finds. Joining or hosting a
 * game starts a new recording, so each one is from a server, a client or a game without a network.
 */
UCLASS()
class BLACKBOX_API UBlackBoxSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Game thread. */
	FBlackBox Current();
	void Track(AActor* Actor);
	FString Ask(const FString& Question);
	/** Folder and start of the names of this recording's files. */
	FString GetRecordingPath() const;

	/** Runs every frame by itself. */
	bool Update(float DeltaSeconds);
	/** The server said what its recording is, what time it shows there, and what it calls the actors. */
	void HearServer(const FBlackBoxReading& Reading, const TArray<FBlackBoxNumber>& Numbers);

private:
	struct FTracked
	{
		TWeakObjectPtr<AActor> Actor;
		TObjectKey<AActor> Key;
		uint64 Entity = 0;
		reuse::blackbox::MotionFilter Motion;
	};

	/** Starts a recording if there is none for this world and role. */
	void Follow(UWorld& World);
	void LeaveWorld();
	void OnActorSpawned(AActor* Actor);
	void Follow(AActor& Actor, bool bPlaced);
	void LookAround(UWorld& World);
	void RecordPositions(double Seconds);
	TArray<FBlackBoxNumber> NumbersForClients() const;
	void Stop();

	UFUNCTION()
	void OnActorDamaged(AActor* Damaged, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser);
	UFUNCTION()
	void OnActorEnded(AActor* Actor, EEndPlayReason::Type EndPlayReason);

	UPROPERTY()
	TArray<TObjectPtr<UClass>> TrackedClasses;

	TSharedPtr<FBlackBoxSession> Session;
	FTSTicker::FDelegateHandle Ticker;
	TWeakObjectPtr<UWorld> Observed;
	FDelegateHandle SpawnHandle;
	TWeakObjectPtr<ABlackBoxClock> Clock;
	TArray<FTracked> Tracked;
	TSet<TObjectKey<AActor>> TrackedKeys;
	/** On a client: actors whose number on the server is already noted. */
	TSet<TObjectKey<AActor>> Matched;
	int32 NextPosition = 0;
	double PositionsDue = 0;
	double LastFrame = 0;
	double NextLook = 0;
	int32 Players = -1;
};
