#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Info.h"
#include "LivingWorldData.h"
#include "LivingWorldView.generated.h"

class APlayerController;

/**
 * What one player knows about the world. The server makes one for each player and sends it to
 * nobody else. User interfaces read this, also on a listen server, whose host would otherwise see
 * everything.
 */
UCLASS(NotPlaceable, Transient)
class LIVINGWORLD_API ALivingWorldView : public AInfo
{
	GENERATED_BODY()

public:
	ALivingWorldView();

	UFUNCTION(BlueprintPure, Category = "Living World")
	const FLivingWorldKnowledge& GetKnowledge() const { return Known; }

	/** Returns false if the player has never heard of that region. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetPlace(int32 Region, FLivingWorldPlace& Place) const;

	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetCurrentPlace(FLivingWorldPlace& Place) const { return GetPlace(Known.Region, Place); }

	/** Returns false if the player does not know that faction. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetFaction(int32 Faction, FLivingWorldFaction& Info) const;

	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetQuest(int64 Key, FLivingWorldQuest& Quest) const;

	/** Null on clients other than the one that owns it. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	APlayerController* GetPlayer() const;

	/** Server only, for the subsystem. */
	void SetKnowledge(const FLivingWorldKnowledge& New);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
	UFUNCTION()
	void OnRep_Known(const FLivingWorldKnowledge& Old);

	UPROPERTY(ReplicatedUsing = OnRep_Known)
	FLivingWorldKnowledge Known;
};
