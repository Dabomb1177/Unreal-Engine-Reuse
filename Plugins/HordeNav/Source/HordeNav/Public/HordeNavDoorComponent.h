#pragma once

#include "Components/BoxComponent.h"
#include "CoreMinimal.h"
#include "HordeNavDoorComponent.generated.h"

/**
 * A doorway that can close. Size the box so that it fills the opening, on a part of the door that does
 * not swing. Call Set Open on the server whenever the door, barricade or gate changes.
 *
 * It may appear at any time, by spawning or with a streamed level, and be moved: it counts where it rests.
 */
UCLASS(ClassGroup = "AI", meta = (BlueprintSpawnableComponent))
class HORDENAV_API UHordeNavDoorComponent : public UBoxComponent
{
	GENERATED_BODY()

public:
	UHordeNavDoorComponent();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav")
	bool bOpen = true;

	/** Makes the way through seem longer. For a barricade that agents can break but would rather avoid: leave it open and set this. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HordeNav", meta = (ClampMin = "0", Units = "cm"))
	float ExtraDistance = 0.f;

	/** Server. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void SetOpen(bool bNewOpen);

	/** Server. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void SetExtraDistance(float NewExtraDistance);

	/** Server. Whether there is walkable surface on both sides, so that the door makes a difference. */
	UFUNCTION(BlueprintPure, Category = "HordeNav")
	bool IsConnected() const;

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
	bool bWarned = false;
	FVector PlacedAt = FVector::ZeroVector, PlacedAlong = FVector::ZeroVector, SeenAt = FVector::ZeroVector;
};
