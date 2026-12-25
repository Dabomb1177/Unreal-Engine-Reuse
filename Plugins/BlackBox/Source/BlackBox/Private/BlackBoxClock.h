#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Info.h"
#include "UObject/ObjectPtr.h"

#include "BlackBoxClock.generated.h"

USTRUCT()
struct FBlackBoxReading
{
	GENERATED_BODY()

	UPROPERTY()
	FString Session;
	/** Microseconds in the server's recording when this was sent. */
	UPROPERTY()
	int64 Time = 0;
};

/** What the server's recording calls an actor. */
USTRUCT()
struct FBlackBoxNumber
{
	GENERATED_BODY()

	/** Null on a client that does not have it now. */
	UPROPERTY()
	TObjectPtr<AActor> Actor;
	UPROPERTY()
	int64 Number = 0;
};

/**
 * Tells clients which recording the server is making, what its clock shows and what it calls the actors, so that
 * the files can be aligned and compared.
 */
UCLASS(NotPlaceable, NotBlueprintable, Transient)
class ABlackBoxClock : public AInfo
{
	GENERATED_BODY()

public:
	ABlackBoxClock();
	void Show(const FBlackBoxReading& Now, TArray<FBlackBoxNumber>&& Tracked);
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	UFUNCTION()
	void OnRep_Reading();

	/** Changes every second, so its notification also finds actors that arrived later than their numbers. */
	UPROPERTY(ReplicatedUsing = OnRep_Reading)
	FBlackBoxReading Reading;
	UPROPERTY(Replicated)
	TArray<FBlackBoxNumber> Numbers;
};
