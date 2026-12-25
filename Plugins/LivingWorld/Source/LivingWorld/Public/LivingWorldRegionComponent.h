#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "LivingWorldData.h"
#include "LivingWorldRegionComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLivingWorldOwnerChanged, int32, OldFaction, int32, NewFaction);

/**
 * Makes the place where its actor stands a region of the living world. Every point of the map
 * belongs to the region whose distance, divided by its Radius, is the smallest.
 */
UCLASS(ClassGroup = (LivingWorld), meta = (BlueprintSpawnableComponent))
class LIVINGWORLD_API ULivingWorldRegionComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	/** Empty: a name is made up. Saves find the region by this name, or else by the name of the actor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Living World")
	FString RegionName;

	/** About how large the place is. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Living World", meta = (ClampMin = "1", Units = "cm"))
	float Radius = 5000.f;

	/** Who lives here when a new world begins. 0: by seed. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Living World", meta = (ClampMin = "0"))
	int32 People = 0;

	/** On the server when it happens; on a client when its player learns of it. For banners, guards and music. */
	UPROPERTY(BlueprintAssignable, Category = "Living World")
	FLivingWorldOwnerChanged OnOwnerChanged;

	/** The region, or -1 while it is not known. On a client only places its player knows have one. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	int32 GetRegion() const { return Region; }

	/** The faction that controls this place, or -1. On a client, as far as its player knows. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	int32 GetOwnerFaction() const { return OwnerFaction; }

	/** What saves know this place by. */
	FString GetKey() const;
	FVector GetPlaceLocation() const;
	void Bind(int32 InRegion) { Region = InRegion; }
	void SetOwnerFaction(int32 Faction);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	int32 Region = INDEX_NONE;
	int32 OwnerFaction = INDEX_NONE;
};
