#pragma once

#include "ArenaEconomyTypes.h"
#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "ArenaPlayerComponent.generated.h"

class UArenaEconomyComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FArenaPointsChanged, int32, Points, int32, Change);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FArenaPlayerChanged);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FArenaAnswer, const FArenaResult&, Result);

/**
 * Points and items of one player, on the player state. The arena adds it to every player. The owning
 * client asks with Buy, Withdraw and PickUp. The server decides, and nothing is shown before it did.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class ARENAECONOMY_API UArenaPlayerComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UArenaPlayerComponent();

	/** Player is a player state, controller or pawn. Null until the arena has added the component and it has replicated. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	static UArenaPlayerComponent* Get(const AActor* Player);

	/**
	 * On the machine of the player, or on the server for any player or bot. Returns whether the request was
	 * sent, the answer comes with OnAnswer. Whoever asks, the server checks the distance and MayBuy.
	 * Offered is 0 to pay the price that is shown: if it has risen meanwhile, the answer is PriceChanged. For a
	 * shared offer, Offered is the part to pay.
	 */
	UFUNCTION(BlueprintCallable, Category = "Arena Economy")
	bool Buy(FName Offer, int32 Offered = 0);

	/** Takes back everything this player paid towards a shared offer that is not complete. */
	UFUNCTION(BlueprintCallable, Category = "Arena Economy")
	bool Withdraw(FName Offer);

	/** Takes the item that waits in a box. */
	UFUNCTION(BlueprintCallable, Category = "Arena Economy")
	bool PickUp(FName Box);

	/** A request for this offer or box has no answer yet. Another one would not be sent. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool IsWaitingFor(FName What) const;

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	int32 GetPoints() const { return Points; }

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	const TArray<FArenaItemState>& GetItems() const { return Items; }

	/** 0 when the player does not have it. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	int32 GetItemCount(FName Item) const;

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	int32 GetItemLevel(FName Item) const;

	/** With the modifiers of all items. IfUnknown is returned for a stat the data does not have. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	double GetStat(FName Stat, double IfUnknown = 1) const;

	/** What an offer costs this player now and whether it would be sold. Only known on the server and to the player. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool GetQuote(FName Offer, FArenaQuote& Quote) const;

	/** A sentence for the screen, such as "Not enough points". */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	static FText Describe(EArenaRefusal Why);

	/** On the server and on every client. */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaPointsChanged OnPointsChanged;

	/** Items or stats, on the server and on every client. UArenaEconomyComponent::OnItemChanged tells what changed. */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaPlayerChanged OnItemsChanged;

	/** On the server and on the client of the player. */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaPlayerChanged OnQuotesChanged;

	/** On the machine of the player, for each request. For a bot, on the server. Points and items follow separately. */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaAnswer OnAnswer;

	/** What Buy, Withdraw and PickUp send. The server carries out each Request number of a player only once. */
	UFUNCTION(Server, Reliable)
	void ServerAsk(EArenaAsk Ask, FName What, int32 Offered, int32 Request);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	friend UArenaEconomyComponent;

	bool Send(EArenaAsk Ask, FName What, int32 Offered);
	void Decide(EArenaAsk Ask, FName What, int32 Offered, int32 Request);

	UFUNCTION(Client, Reliable)
	void ClientAnswer(const FArenaResult& Result);

	UFUNCTION()
	void OnRep_Points(int32 Before);

	UFUNCTION()
	void OnRep_Items(const TArray<FArenaItemState>& Before);

	UFUNCTION()
	void OnRep_Stats();

	UFUNCTION()
	void OnRep_Quotes();

	UPROPERTY(ReplicatedUsing = OnRep_Points)
	int32 Points = 0;

	UPROPERTY(ReplicatedUsing = OnRep_Items)
	TArray<FArenaItemState> Items;

	UPROPERTY(ReplicatedUsing = OnRep_Stats)
	TArray<FArenaStatState> Stats;

	UPROPERTY(ReplicatedUsing = OnRep_Quotes)
	TArray<FArenaQuote> Quotes;

	/** Request numbers go on from here after a reconnect. */
	UPROPERTY(Replicated)
	int32 LastRequest = 0;

	int32 LastSent = 0;
	TMap<int32, FName> Waiting; // for each request without an answer, what it is for

	int32 Number = INDEX_NONE; // of this player in the economy, on the server
	bool bReplaced = false;    // by a newer connection of the same player
	bool bGuest = false;       // nobody knows who this is, so nobody can come back as them
};
