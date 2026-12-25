#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectPtr.h"
#include "ArenaEconomyTypes.generated.h"

class APlayerState;

/** Why a request was refused. UArenaPlayerComponent::Describe turns it into a sentence. */
UENUM(BlueprintType)
enum class EArenaRefusal : uint8
{
	None,
	UnknownPlayer,
	UnknownOffer,
	BadRequest,
	StaleRequest,
	RequestReused,
	TooFast,
	NotEnoughPoints,
	PriceChanged,
	PriceInvalid,
	ConditionNotMet,
	SoldOut,
	PlayerLimit,
	TeamLimit,
	CoolingDown,
	AlreadyOwned,
	SlotsFull,
	MissingItem,
	NothingHeld,
	FullyUpgraded,
	AlreadyOpen,
	NothingToGain,
	BoxBusy,
	BoxMoving,
	BoxEmpty,
	BoxNotReady,
	NotYours,
	NothingThere,
	NothingPaid,
	TooFar,
	GameRefused
};

UENUM(BlueprintType)
enum class EArenaItemChange : uint8
{
	/** Amount is how many more there are. */
	Given,
	/** Amount is how many fewer there are. */
	Removed,
	/** Amount is the new level. A new item has level 1 without being told. */
	LevelChanged,
	/** Bought again, such as ammunition. Only the server is told. */
	Refilled
};

UENUM(BlueprintType)
enum class EArenaBoxPhase : uint8
{
	Ready,
	/** An item was rolled and waits to be taken. */
	Rolled,
	Moving
};

/** What a client may ask the server for. */
UENUM()
enum class EArenaAsk : uint8
{
	Buy,
	Withdraw,
	PickUp
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaItemState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Item;

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Count = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Level = 1;

	bool operator==(const FArenaItemState& Other) const { return Item == Other.Item && Count == Other.Count && Level == Other.Level; }
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaStatState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Stat;

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double Value = 0;

	bool operator==(const FArenaStatState& Other) const { return Stat == Other.Stat && Value == Other.Value; }
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaVariableState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Variable;

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double Value = 0;

	/** Server time in seconds at which it goes back to its start, or 0. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double EndsAt = 0;

	bool operator==(const FArenaVariableState& Other) const { return Variable == Other.Variable && Value == Other.Value && EndsAt == Other.EndsAt; }
};

/** What everyone can see about an offer that has a stock or that players pay together. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaOfferState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Offer;

	/** -1 is unlimited. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Stock = -1;

	/** What the players have paid together so far. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Paid = 0;

	bool operator==(const FArenaOfferState& Other) const { return Offer == Other.Offer && Stock == Other.Stock && Paid == Other.Paid; }
};

/** Times are in seconds of server time, see UArenaEconomyComponent::GetServerTime. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaBoxState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Box;

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	EArenaBoxPhase Phase = EArenaBoxPhase::Ready;

	/** Where it is. While it moves, where it was. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Place;

	/** Where it is going while it moves. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName NextPlace;

	/** What was rolled. It is known when the box starts to spin, so that the animation can end on it. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Item;

	/** Who paid for it. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	TObjectPtr<APlayerState> Player;

	/** When the spin ends and Player can take the item. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double TakeFrom = 0;

	/** When everyone else can take it too. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double TeamFrom = 0;

	/** When the item is gone, or the box has moved. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double EndsAt = 0;

	bool operator==(const FArenaBoxState& Other) const
	{
		return Box == Other.Box && Phase == Other.Phase && Place == Other.Place && NextPlace == Other.NextPlace && Item == Other.Item &&
			Player.Get() == Other.Player.Get() && TakeFrom == Other.TakeFrom && TeamFrom == Other.TeamFrom && EndsAt == Other.EndsAt;
	}
};

/** What one offer costs one player now, and whether the server would sell it. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaQuote
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Offer;

	/** None when it would be sold. Distance is not part of it. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	EArenaRefusal Why = EArenaRefusal::None;

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Price = 0;

	/** Less than Price when others have paid a part. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Remaining = 0;

	/** Server time at which a cooldown ends, or 0. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double ReadyAt = 0;

	bool operator==(const FArenaQuote& Other) const
	{
		return Offer == Other.Offer && Why == Other.Why && Price == Other.Price && Remaining == Other.Remaining && ReadyAt == Other.ReadyAt;
	}
};

/** The answer to a request. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaResult
{
	GENERATED_BODY()

	/** The offer, or the box for a pick up. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName What;

	/** None when it was done. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	EArenaRefusal Why = EArenaRefusal::None;

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Price = 0;

	/** What this request took from the player, or gave back when it was a withdrawal. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int32 Paid = 0;

	/** For UArenaEconomyComponent::Refund. 0 when nothing was bought yet. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	int64 Purchase = 0;

	/** What the box rolled or handed over. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName BoxItem;

	/** The box moved away instead of giving an item, and the price was returned. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	bool bBoxLeft = false;

	UPROPERTY()
	int32 Request = 0;
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaOdds
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	FName Item;

	/** 0 to 1, for a roll that gives an item. */
	UPROPERTY(BlueprintReadOnly, Category = "Arena Economy")
	double Chance = 0;
};
