#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "HordeNavSettings.generated.h"

/** Project Settings > Game > Horde Nav. The defaults suit human-sized enemies. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Horde Nav"))
class HORDENAV_API UHordeNavSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** Chase every pawn that belongs to a player, without calls to Add Target. */
	UPROPERTY(Config, EditAnywhere, Category = "Targets")
	bool bTargetPlayers = true;

	/** An agent changes target only for one that is closer by this much. */
	UPROPERTY(Config, EditAnywhere, Category = "Targets", meta = (ClampMin = "0", Units = "cm"))
	float SwitchAdvantage = 400.f;

	/** And not again within this time. */
	UPROPERTY(Config, EditAnywhere, Category = "Targets", meta = (ClampMin = "0", Units = "s"))
	float SwitchDelay = 2.f;

	/** A target with the average number of pursuers seems this much further away than one with none. 0: always the nearest. */
	UPROPERTY(Config, EditAnywhere, Category = "Targets", meta = (ClampMin = "0", Units = "cm"))
	float Sharing = 500.f;

	/** How strongly queues send agents another way. 0: always the shortest way. */
	UPROPERTY(Config, EditAnywhere, Category = "Routes", meta = (ClampMin = "0", ClampMax = "5"))
	float Congestion = 1.f;

	/** Cells of route work per tick, about 0.1 ms per 1000. Less means routes follow moving targets later. */
	UPROPERTY(Config, EditAnywhere, Category = "Routes", meta = (ClampMin = "200"))
	int32 RouteWorkPerTick = 6000;

	/** One route field to the nearest target instead of one per target. For many targets; agents are not shared out. */
	UPROPERTY(Config, EditAnywhere, Category = "Routes")
	bool bSharedField = false;

	/** Use the point links of Nav Link Proxies: as drops where they lead down more than a metre, else as vaults. */
	UPROPERTY(Config, EditAnywhere, Category = "Routes")
	bool bUseNavLinkProxies = true;

	/** Space agents like to leave to walls, beyond their capsule. */
	UPROPERTY(Config, EditAnywhere, Category = "Movement", meta = (ClampMin = "0", Units = "cm"))
	float WallMargin = 8.f;

	/** How far to either side of the best line agents spread, where there is room. */
	UPROPERTY(Config, EditAnywhere, Category = "Movement", meta = (ClampMin = "0", Units = "cm"))
	float LaneSpread = 150.f;

	/** Within this distance and in plain view, agents take a place around their target. */
	UPROPERTY(Config, EditAnywhere, Category = "Surround", meta = (ClampMin = "0", Units = "cm"))
	float EngageDistance = 700.f;

	/** From the middle of the target to the middle of an agent next to it. Keep it within the reach of an attack. */
	UPROPERTY(Config, EditAnywhere, Category = "Surround", meta = (ClampMin = "20", Units = "cm"))
	float SurroundDistance = 110.f;

	/** How much higher or lower than an agent its target may stand and still be in reach. Jumps do not count. */
	UPROPERTY(Config, EditAnywhere, Category = "Surround", meta = (ClampMin = "0", Units = "cm"))
	float ReachHeight = 150.f;

	/** Between two places. More than twice the capsule radius. */
	UPROPERTY(Config, EditAnywhere, Category = "Surround", meta = (ClampMin = "20", Units = "cm"))
	float PlaceSpacing = 85.f;

	/** Smaller cells follow the surface more closely and cost more. */
	UPROPERTY(Config, EditAnywhere, Category = "Surface", meta = (ClampMin = "20", ClampMax = "200", Units = "cm"))
	float CellSize = 50.f;

	/** Game thread time per tick for reading the navigation mesh, when it has changed. */
	UPROPERTY(Config, EditAnywhere, Category = "Surface", meta = (ClampMin = "0.1", Units = "ms"))
	float ReadMsPerTick = 2.f;

	/** A crossing nobody finished is given up after this time. */
	UPROPERTY(Config, EditAnywhere, Category = "Surface", meta = (ClampMin = "1", Units = "s"))
	float CrossingTimeout = 30.f;

	virtual FName GetCategoryName() const override;
};
