#pragma once

#include "AIController.h"
#include "CoreMinimal.h"
#include "PlaytestBotController.generated.h"

/** Holds the pawn and player state of a bot. The input comes from the playtest subsystem; there is no AI in here. */
UCLASS(NotBlueprintable, NotPlaceable)
class PLAYTESTBOTS_API APlaytestBotController : public AAIController
{
	GENERATED_BODY()

public:
	APlaytestBotController();
	virtual void UpdateControlRotation(float DeltaTime, bool bUpdatePawn = true) override;
};
