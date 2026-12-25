#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Engine/EngineTypes.h"
#include "HitRewindSettings.generated.h"

/** Project Settings > Game > Hit Rewind. The defaults suit a game that uses Unreal's own movement. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Hit Rewind"))
class HITREWIND_API UHitRewindSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** The server never looks further back than this. Round trip plus interpolation delay should fit. */
	UPROPERTY(Config, EditAnywhere, Category = "Time", meta = (ClampMin = "0", ClampMax = "1", Units = "s"))
	float MaxRewindSeconds = 0.5f;

	/** How far behind the newest update clients draw other actors. The default is what the smoothing of
	 *  Character Movement costs. Use the buffer length if you interpolate between snapshots yourself. */
	UPROPERTY(Config, EditAnywhere, Category = "Time", meta = (ClampMin = "0", ClampMax = "0.5", Units = "s"))
	float InterpolationDelaySeconds = 0.02f;

	/** How often bones are read for each target. Its position is recorded every tick. */
	UPROPERTY(Config, EditAnywhere, Category = "Time", meta = (ClampMin = "5", ClampMax = "120", Units = "Hz"))
	float PoseSamplesPerSecond = 30.f;

	/** A hit on a player is refused once the player has been behind cover for longer than this. */
	UPROPERTY(Config, EditAnywhere, Category = "Fairness", meta = (ClampMin = "0", ClampMax = "1", Units = "s"))
	float PlayerCoverGraceSeconds = 0.15f;

	/** Projectiles start up to this far along their way, to make up for the shooter's delay. */
	UPROPERTY(Config, EditAnywhere, Category = "Fairness", meta = (ClampMin = "0", ClampMax = "1", Units = "s"))
	float MaxProjectileCatchUpSeconds = 0.35f;

	/** A target the shooter saw being hit may be missed by this much, because its animation is never
	 *  exactly the same on both sides. */
	UPROPERTY(Config, EditAnywhere, Category = "Fairness", meta = (ClampMin = "0", ClampMax = "50", Units = "cm"))
	float SeenHitToleranceCm = 6.f;

	/** How far a shot may start from where the server had the shooter's eyes during the last moments. */
	UPROPERTY(Config, EditAnywhere, Category = "Validation", meta = (ClampMin = "1", Units = "cm"))
	float OriginToleranceCm = 80.f;

	/** Whatever blocks this channel stops shots, except pawns and targets. */
	UPROPERTY(Config, EditAnywhere, Category = "Validation")
	TEnumAsByte<ECollisionChannel> WorldChannel = ECC_Visibility;

	/** A server draws nothing and so skips bones. Targets this close to a player, and those farther away that
	 *  a player looks at, are animated anyway. */
	UPROPERTY(Config, EditAnywhere, Category = "Server", meta = (ClampMin = "0", Units = "cm"))
	float AnimateWithinCm = 4000.f;

	virtual FName GetCategoryName() const override;
};
