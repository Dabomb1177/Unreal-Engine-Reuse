#pragma once

#include "Components/SceneComponent.h"
#include "CoreMinimal.h"
#include "HordeNavCommon.h"
#include "HordeNavLinkComponent.generated.h"

class APawn;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FHordeNavLinkUsed, APawn*, Pawn);

/**
 * A way through a window, over an obstacle or down a ledge. The component marks one end and End the
 * other; both have to be on the floor.
 *
 * It may appear at any time, by spawning or with a streamed level, and be moved: it counts where it rests.
 */
UCLASS(ClassGroup = "AI", meta = (BlueprintSpawnableComponent))
class HORDENAV_API UHordeNavLinkComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UHordeNavLinkComponent();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	EHordeNavCrossing Kind = EHordeNavCrossing::Window;

	/** The other end, relative to this component. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav", meta = (MakeEditWidget = true))
	FVector End = FVector(150, 0, 0);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	bool bTwoWay = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	bool bOpen = true;

	/** Agents crossing at the same time. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav", meta = (ClampMin = "1"))
	int32 MaxUsers = 1;

	/** Agents with a wider capsule go another way. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav", meta = (ClampMin = "1", Units = "cm"))
	float MaxRadius = 60.f;

	/** Makes the link seem longer: for the time a crossing takes, or boards that have to be torn off. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav", meta = (ClampMin = "0", Units = "cm"))
	float ExtraDistance = 300.f;

	/** How long a crossing takes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav", meta = (ClampMin = "0.05", Units = "s"))
	float Seconds = 1.f;

	/** How high the character is lifted on the way. Not used for drops. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav", meta = (ClampMin = "0", Units = "cm"))
	float ArcHeight = 60.f;

	/** Server. A closed link is used by nobody. Agents already crossing finish. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void SetOpen(bool bNewOpen);

	/** Server. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void SetExtraDistance(float NewExtraDistance);

	/** Server. Whether both ends are on walkable surface. */
	UFUNCTION(BlueprintPure, Category = "HordeNav")
	bool IsConnected() const;

	/** Server. */
	UPROPERTY(BlueprintAssignable, Category = "HordeNav")
	FHordeNavLinkUsed OnUsed;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	friend class UHordeNavSubsystem;

	void Place(class UHordeNavSubsystem& Horde);
	/** Counts at a new place once it rests there. */
	void Follow();
	void Update();

	uint32 Handle = 0;
	FVector PlacedAt = FVector::ZeroVector, PlacedEnd = FVector::ZeroVector, SeenAt = FVector::ZeroVector;
};
