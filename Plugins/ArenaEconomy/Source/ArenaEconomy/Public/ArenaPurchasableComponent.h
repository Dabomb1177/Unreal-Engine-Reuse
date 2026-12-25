#pragma once

#include "ArenaEconomyData.h"
#include "ArenaEconomyTypes.h"
#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "ArenaPurchasableComponent.generated.h"

class UArenaEconomyComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FArenaPurchasableDoorChanged, bool, bOpen);

/**
 * Makes an actor sell one offer: a door, a weapon on a wall, a perk machine, one place of a box. The
 * offer comes from a data table, from Offer, or from the data of the arena when only Offer.Id is set.
 * An actor that is part of the level does not have to replicate. One that the server spawns while playing does.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class ARENAECONOMY_API UArenaPurchasableComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UArenaPurchasableComponent();

	/** A row of a data table with the row type ArenaOffer. Used instead of Offer when set. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (RowType = "/Script/ArenaEconomy.ArenaOffer"))
	FDataTableRowHandle Row;

	/**
	 * Without an Id it is named after the actor, so many doors can share one Blueprint. In a level other than the
	 * main one, the name of that level comes first: "Cellar.BP_Door_2". Set the Id to mention it in the data or in a
	 * formula. Actors that sell the same offer must agree about it.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FArenaOffer Offer;

	/** For a box: the Id of its place here. It only sells while the box is at this place. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName BoxPlace;

	/** From the pawn to the bounding box of this actor. The server allows the ExtraReach of the arena on top. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "cm"))
	float Reach = 250;

	/** Hides the actor and turns off its collision while its door is open. Turn it off to animate with OnDoorChanged. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bHideWhenOpen = true;

	/** On the server and on every client, also for a door that was opened before this actor or client was there. */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaPurchasableDoorChanged OnDoorChanged;

	/**
	 * What pressing the use key does: buys, or takes the item that waits in the box. Player is the player state,
	 * controller or pawn. Call it on the machine of the player or on the server, see UArenaPlayerComponent::Buy.
	 */
	UFUNCTION(BlueprintCallable, Category = "Arena Economy")
	bool Interact(const AActor* Player, int32 Offered = 0);

	/** For the text on the screen. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool GetQuote(const AActor* Player, FArenaQuote& Quote) const;

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool IsInReach(const AActor* Pawn, float Extra = 0) const;

	/** False while the box that is sold here is somewhere else. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool IsSelling() const;

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool IsDoorOpen() const { return bOpen; }

	/** The complete offer. Only valid after BeginPlay. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	const FArenaOffer& GetOffer() const { return Sold; }

	/** The first thing the offer does this to, such as the door it opens, or None. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	FName GetTarget(EArenaEffect Kind) const;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	friend class UArenaEconomySubsystem;
	friend UArenaEconomyComponent;

	FArenaOffer FindSold() const;
	void Announce();
	void Connect(UArenaEconomyComponent& InArena);
	void Refresh();

	UFUNCTION()
	void OnRep_Sold();

	/** Actors that are spawned while playing need it from the server: their names differ between machines. */
	UPROPERTY(Transient, ReplicatedUsing = OnRep_Sold)
	FArenaOffer Sold;

	TWeakObjectPtr<UArenaEconomyComponent> Arena;
	bool bOpen = false;
};
