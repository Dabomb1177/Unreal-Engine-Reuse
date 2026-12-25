#pragma once

#include "ArenaEconomyTypes.h"
#include "Components/ActorComponent.h"
#include "Core/Economy.h"
#include "CoreMinimal.h"
#include "UObject/ObjectKey.h"
#include "UObject/WeakObjectPtr.h"
#include "ArenaEconomyComponent.generated.h"

class UArenaEconomyData;
class UArenaPlayerComponent;
struct FArenaOffer;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FArenaItemChanged, APlayerState*, Player, FName, Item, EArenaItemChange, Change, int32, Amount);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FArenaPurchased, APlayerState*, Player, FName, Offer, int32, Price);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FArenaDoorChanged, FName, Door, bool, bOpen);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FArenaZoneReached, FName, Zone);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FArenaVariableChanged, FName, Variable, double, Value);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FArenaBoxChanged, const FArenaBoxState&, Box);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FArenaOfferChanged, const FArenaOfferState&, Offer);

/**
 * The economy of the match, on the game state. The server decides everything and clients see the result.
 * It gives every player a UArenaPlayerComponent. A Player argument is a player state, controller or pawn.
 */
UCLASS(Blueprintable, ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class ARENAECONOMY_API UArenaEconomyComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UArenaEconomyComponent();

	/** Null on a client until the game state has replicated. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy", meta = (WorldContext = "WorldContext"))
	static UArenaEconomyComponent* Get(const UObject* WorldContext);

	/** Set it before play begins, on the server and on clients. Without it only purchasable actors sell something. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	TObjectPtr<UArenaEconomyData> Data;

	/** For the box. 0 is different every time. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	int32 Seed = 0;

	/** Added to the Reach of a purchasable on the server, because it sees players where they were a moment ago. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "cm"))
	float ExtraReach = 100;

	/** Bots with a player state get points too, and count for prices. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bIncludeBots = true;

	// ------------------------------------------------ what the game reports. Only on the server.

	/** Restocks offers and begins the limits for each round again. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	void StartRound(int32 Round);

	/** Damage is what the enemy really lost. Returns the points paid. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	int32 ReportHit(const AActor* Player, const AActor* Enemy, float Damage, FName Tag);

	/** Pays the killer and everyone who helped. Player can be null. Returns the points paid to Player. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	int32 ReportKill(const AActor* Player, const AActor* Enemy, FName Tag);

	/** Pays a Manual earning rule, such as a repair. Target can be null. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	int32 Earn(const AActor* Player, FName Earning, const AActor* Target);

	/** Only for pooled enemies: call it when an actor is used again for a new enemy. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	void ForgetEnemy(const AActor* Enemy);

	/** Upgrades are for the held item. Returns false when the player does not have it. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	bool SetHeldItem(const AActor* Player, FName Item);

	// ------------------------------------------------ what the game changes. Only on the server.

	/** Returns how many points fitted under the limit. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	int32 GivePoints(const AActor* Player, int32 Points, FName Reason);

	/** Takes what is there, up to Points, and returns it. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	int32 TakePoints(const AActor* Player, int32 Points, FName Reason);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	EArenaRefusal GiveItem(const AActor* Player, FName Item, int32 Count = 1);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	EArenaRefusal TakeItem(const AActor* Player, FName Item, int32 Count = 1);

	/** Buys for a script: all rules apply except distance and MayBuy. Points is 0 for any price. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	FArenaResult Purchase(const AActor* Player, FName Offer, int32 Points = 0);

	/** Gives the price back, once, to everyone who paid. What was bought stays. Returns the points. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	int32 Refund(int64 PurchaseId);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	bool OpenDoor(FName Door);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	bool SetVariable(FName Variable, double Value);

	/** The arena finds everyone in the game state by itself. Null when the player cannot take part. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	UArenaPlayerComponent* AddPlayer(APlayerState* Player);

	/** Everything, including players who left, except guests. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	TArray<uint8> Save();

	/** Returns false and changes nothing when the bytes are damaged. The data may have changed since: names decide. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	bool Load(const TArray<uint8>& Bytes);

	/** The exact odds of the next roll of a player. MoveChance is that of the box moving away instead. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	TArray<FArenaOdds> GetOdds(const AActor* Player, FName Box, double& MoveChance);

	/** Like UArenaEconomyData::MakeReport, with everything that purchasable actors brought along, and the current state. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Arena Economy")
	FString MakeReport(int32 NumPlayers = 4, int32 Rounds = 30);

	/** Override it to refuse for a reason of the game, such as a player who is down. Seller can be null. Only asked on the server. */
	UFUNCTION(BlueprintNativeEvent, Category = "Arena Economy")
	bool MayBuy(APlayerState* Player, FName OfferOrBox, AActor* Seller);

	/**
	 * Who a player is. Whoever comes back with the same key has the same points and items, also when their old
	 * connection has not timed out yet. Without a key a player is a guest: what they have is gone when they leave, and
	 * nobody else gets it. By default the online id, else "local-0" and so on for players on the machine of the server.
	 * Never return something that a client can choose, such as the player name: it would hand over what another has.
	 * It is asked once, right after the login, so the answer must be known by then.
	 */
	UFUNCTION(BlueprintNativeEvent, Category = "Arena Economy")
	FString GetPlayerKey(APlayerState* Player);

	// ------------------------------------------------ what everyone can see

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool IsDoorOpen(FName Door) const { return OpenDoors.Contains(Door); }

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool IsZoneReached(FName Zone) const { return ReachedZones.Contains(Zone); }

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	double GetVariable(FName Variable) const;

	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool GetBox(FName Box, FArenaBoxState& State) const;

	/** Only for offers that have a stock or are shared. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	bool GetOfferState(FName Offer, FArenaOfferState& State) const;

	/** The clock for all times here, in seconds. */
	UFUNCTION(BlueprintPure, Category = "Arena Economy")
	double GetServerTime() const;

	/**
	 * On the server and on every client. Give or remove the actual weapon or ability here, on the server. Listen in
	 * BeginPlay at the latest, for all delegates here: whoever does is also told what is already so.
	 */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaItemChanged OnItemChanged;

	/** Only on the server. */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaPurchased OnPurchased;

	/** This and the following are on the server and on every client. */
	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaDoorChanged OnDoorChanged;

	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaZoneReached OnZoneReached;

	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaVariableChanged OnVariableChanged;

	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaBoxChanged OnBoxChanged;

	UPROPERTY(BlueprintAssignable, Category = "Arena Economy")
	FArenaOfferChanged OnOfferChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	friend UArenaPlayerComponent;
	friend class UArenaPurchasableComponent;
	friend class UArenaEconomySubsystem;

	/** Each player gets a list with a quote for every offer, and Unreal cannot send one of any size. */
	static constexpr int32 MostQuotes = 1000;

	struct FNewOffer
	{
		reuse::arenaeconomy::OfferDef Offer;
		FString From;
	};

	/** False with a warning on a client or before BeginPlay. Otherwise everything that is sold is known. */
	bool CanDecide(const TCHAR* Action);
	double Now() const;
	int32 NumberOf(const AActor* Player) const;
	UArenaPlayerComponent* FindByKey(const std::string& Key) const;
	uint64 TargetOf(const AActor* Actor);
	void FindPlayers();
	void RemovePlayer(UArenaPlayerComponent& Player);
	bool IsOwnPlayerMissing(float DeltaTime);

	const FArenaOffer* FindOffer(FName Offer) const;
	void AddOffer(const FArenaOffer& Offer, const AActor* From);
	void UseNewOffers();
	void SellerLeft(FName Offer);
	void ReturnUnsoldParts();
	void RefreshNames();

	FArenaResult Answer(UArenaPlayerComponent& Player, EArenaAsk Ask, FName What, int32 Offered, int32 Request);
	bool FindSeller(const AActor* Pawn, EArenaAsk Ask, FName What, AActor*& Seller) const;
	FArenaResult ToResult(const reuse::arenaeconomy::Outcome& Outcome) const;

	/** Copies the state of the economy to the replicated properties and tells everyone what changed. */
	void Publish();
	void PublishArena();
	void PublishPlayer(int32 Number);
	void Show(UArenaPlayerComponent& Player, int32 Points, const TArray<FArenaItemState>& Items, const TArray<FArenaStatState>& Stats, const TArray<FArenaQuote>& Quotes);
	void TellClient();
	void TellItemChanges(APlayerState* Player, const TArray<FArenaItemState>& Before, const TArray<FArenaItemState>& After);

	UFUNCTION()
	void OnRep_OpenDoors(const TArray<FName>& Before);

	UFUNCTION()
	void OnRep_ReachedZones(const TArray<FName>& Before);

	UFUNCTION()
	void OnRep_Variables(const TArray<FArenaVariableState>& Before);

	UFUNCTION()
	void OnRep_Boxes(const TArray<FArenaBoxState>& Before);

	UFUNCTION()
	void OnRep_Offers(const TArray<FArenaOfferState>& Before);

	UPROPERTY(ReplicatedUsing = OnRep_OpenDoors)
	TArray<FName> OpenDoors;

	UPROPERTY(ReplicatedUsing = OnRep_ReachedZones)
	TArray<FName> ReachedZones;

	UPROPERTY(ReplicatedUsing = OnRep_Variables)
	TArray<FArenaVariableState> Variables;

	UPROPERTY(ReplicatedUsing = OnRep_Boxes)
	TArray<FArenaBoxState> Boxes;

	UPROPERTY(ReplicatedUsing = OnRep_Offers)
	TArray<FArenaOfferState> Offers;

	reuse::arenaeconomy::Economy Economy;
	reuse::arenaeconomy::Events Happened;

	// The names of everything by its number in the economy.
	TArray<FName> ItemNames, DoorNames, ZoneNames, VariableNames, StatNames, OfferNames, BoxNames;

	TArray<FNewOffer> NewOffers; // collected and added together, because each addition rebuilds the economy
	TArray<FNewOffer> BadOffers; // cannot be added. They are tried again with new ones, which can be what they need
	TMap<FName, reuse::arenaeconomy::OfferDef> OffersOfActors;
	TSet<FName> SoldAnywhere;
	TSet<FName> LostSellers; // offers whose actor went away since the last tick
	TArray<TWeakObjectPtr<UArenaPlayerComponent>> Players; // by number
	TMap<TObjectKey<AActor>, uint64> Targets;
	uint64 LastTarget = 0;
	int32 CleanTargetsAt = 1024;

	uint64 Published = 0;   // the revision of the economy that everyone has seen
	double QuotesUntil = 0; // when a cooldown ends, which changes quotes without a new revision
	bool bPublishing = false;
	bool bStarted = false;
	bool bTelling = false; // whether anyone is told about changes
	bool bToldFull = false;
	bool bToldTooMany = false;
	float Waited = 0; // seconds on a client, for the component of its own player
};
