#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "PlaytestBotController.generated.h"

/**
 * A player without a person or a device, for bots that cannot be real local players: those of a dedicated server, and those
 * beyond the four the engine allows at one machine. The world lists it among the player controllers, so whatever looks for
 * players finds it. The input comes from the playtest subsystem.
 */
UCLASS(NotBlueprintable, NotPlaceable)
class PLAYTESTBOTS_API APlaytestBotController : public APlayerController
{
	GENERATED_BODY()

public:
	/** On a dedicated server too, where the pawn would otherwise wait for moves from a client. */
	virtual bool IsLocalController() const override { return true; }
	/** Turns the pawn to where the bot looks, which player controllers only do for people. */
	virtual void Tick(float DeltaSeconds) override;
};
