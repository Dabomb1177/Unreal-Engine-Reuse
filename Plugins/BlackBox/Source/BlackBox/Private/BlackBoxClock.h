#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Info.h"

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

/** Tells clients which recording the server is making and what its clock shows, so that the files can be aligned. */
UCLASS(NotPlaceable, NotBlueprintable, Transient)
class ABlackBoxClock : public AInfo
{
	GENERATED_BODY()

public:
	ABlackBoxClock();
	void Show(const FBlackBoxReading& Now);
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	UFUNCTION()
	void OnRep_Reading();

	UPROPERTY(ReplicatedUsing = OnRep_Reading)
	FBlackBoxReading Reading;
};
