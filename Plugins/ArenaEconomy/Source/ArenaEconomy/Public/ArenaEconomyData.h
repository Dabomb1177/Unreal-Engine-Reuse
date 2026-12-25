#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Engine/DataTable.h"
#include "ArenaEconomyData.generated.h"

// Names ignore case. Formulas are texts such as "750 * round" or "open(lobby) && !owned(shotgun)", see README.md.

UENUM(BlueprintType)
enum class EArenaStacking : uint8
{
	/** Added to the base of the stat. */
	Add,
	/** All of them are added up, then multiply the result: 25 is a quarter more. */
	Percent,
	/** Each multiplies the result. */
	Multiply,
	/** Replaces the result. The largest wins. */
	Set
};

UENUM(BlueprintType)
enum class EArenaEffect : uint8
{
	/** To the buyer, or to everyone who paid for a shared offer. */
	GiveItem,
	/** To everyone who can hold it. */
	GiveItemToTeam,
	/** From the buyer. */
	TakeItem,
	/** One level for the item in the buyer's hands, which must be in the slot Target when that is set. */
	UpgradeHeld,
	/** Without a Target the door has the name of the offer. */
	OpenDoor,
	/** Back to its start after Seconds, when that is above 0. */
	SetVariable,
	AddVariable,
	RollBox
};

UENUM(BlueprintType)
enum class EArenaTrigger : uint8
{
	/** Paid by UArenaEconomyComponent::Earn. */
	Manual,
	Hit,
	Kill,
	/** To everyone who helped with a kill, except the killer. */
	Assist
};

/** A number shared by the team, such as power being on. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaVariable
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Start = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Lowest = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Highest = 1000000;
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaZone
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	/** Players can be here from the beginning. When no zone is a start, the first one is. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bStart = false;
};

/** Connects two zones, or stands alone when From and To are empty. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaDoor
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName From;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName To;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bOneWay = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bOpen = false;
};

/** A number of each player that items change, such as damage or weapon places. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaStat
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Base = 1;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Lowest = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Highest = 1000000;
};

/** The order is always Add, Percent, Multiply, Set, then the limits of the stat, whatever was bought first. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaModifier
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Stat;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	EArenaStacking How = EArenaStacking::Add;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Value = 0;

	/** Added to Value for every level above the first. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double PerLevel = 0;

	/** Of the modifiers with the same name here, only the strongest counts. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Exclusive;
};

/** Items in the same slot compete for places, such as two weapons or four perks. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaSlot
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 Places = 1;

	/** When set, this stat decides instead of Places. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName PlacesStat;

	/** When full, a new item replaces the held one. Otherwise it is refused. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bReplace = false;
};

/** A weapon, perk, key or anything else a player can have. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaItem
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Slot;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "1"))
	int32 MostPerPlayer = 1;

	/** 0 is unlimited. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 MostPerTeam = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "1"))
	int32 HighestLevel = 1;

	/** What a new player already has. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 StartCount = 0;

	/** Buying it again refills it, such as ammunition. Otherwise that is refused. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bRefill = false;

	/** How much it helps, on any scale. Only the balance report uses it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	double Power = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	TArray<FArenaModifier> Modifiers;
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaEffect
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	EArenaEffect Kind = EArenaEffect::GiveItem;

	/** The item, slot, door, variable or box. An item, door or variable that is not listed anywhere gets default settings. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Target;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	double Amount = 1;

	/** Only for SetVariable. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double Seconds = 0;
};

/** One thing that can be bought. All of its effects happen, or none and it costs nothing. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaOffer : public FTableRowBase
{
	GENERATED_BODY()

	/** In a data table the name of the row is used when this is empty. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	/** For the screen. The economy does not use it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FText Title;

	/** A formula. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FString Price = TEXT("0");

	/** A formula. Empty is always. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FString Condition;

	/** Where it is sold. Only the map check uses it, and an offer that opens a door does not need it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	TArray<FName> Zones;

	/** 0 is unlimited, for all limits. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 Stock = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bRestockEachRound = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 LimitPerPlayer = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 LimitPerTeam = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double PlayerCooldown = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double TeamCooldown = 0;

	/** Several players may each pay a part. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bShared = false;

	/** Sold in a menu, so nobody has to stand next to an ArenaPurchasableComponent. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bAnywhere = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	TArray<FArenaEffect> Effects;
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaBoxEntry
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Item;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 Weight = 1;

	/** A formula. Empty is always. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FString Condition;

	/** Counts for the protection against bad luck. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	bool bRare = false;
};

USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaBoxPlace
{
	GENERATED_BODY()

	/** The BoxPlace of the ArenaPurchasableComponent there. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	/** The box only moves to a place whose zone players can reach. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Zone;
};

/** Never offers what the player has or may not have. An offer with the effect RollBox sells the rolls. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaBox
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	TArray<FArenaBoxEntry> Entries;

	/** It starts at the first one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	TArray<FArenaBoxPlace> Places;

	/** Until the item can be taken. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double SpinSeconds = 4;

	/** After that, only the buyer may take it for this long. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double OwnerSeconds = 8;

	/** After that, anyone may for this long. Then it is gone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double TeamSeconds = 4;

	/** Rolls at one place before the box can move. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 MoveAfter = 4;

	/** For each later roll. The buyer gets the price back. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", ClampMax = "1"))
	double MoveChance = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double MoveSeconds = 10;

	/** From this many rolls in a row without a rare item, rare weights are multiplied by 2, 3, 4 and so on. 0 is never. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 LuckAfter = 0;

	/** After this many, the next item is rare. 0 is never. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 SureAfter = 0;
};

/** For a hit or kill, the first rule in the list with that trigger and a fitting tag pays. */
USTRUCT(BlueprintType)
struct ARENAECONOMY_API FArenaEarning
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Id;

	/** A formula. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FString Amount = TEXT("10");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	EArenaTrigger When = EArenaTrigger::Manual;

	/** Such as "headshot". Empty fits everything. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy")
	FName Tag;

	/** Times each player is paid for the same enemy. 0 is unlimited, for all limits. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 MostPerTarget = 0;

	/** For each player. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0"))
	int32 MostPointsPerRound = 0;

	/** Between two payments to the same player. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double MinSeconds = 0;

	/** Of the damage, 0 to 1, needed for an assist. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", ClampMax = "1"))
	double AssistShare = 0.2;

	/** Since the last hit, at most, for an assist. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena Economy", meta = (ClampMin = "0", Units = "s"))
	double AssistSeconds = 10;
};

/** The whole economy of an arena. An arena without one still sells what purchasable actors bring along. */
UCLASS(BlueprintType)
class ARENAECONOMY_API UArenaEconomyData : public UPrimaryDataAsset
{
	GENERATED_BODY()

public:
	/** With usual rules for hits, kills, headshots, assists and repairs. */
	UArenaEconomyData();

	/** Finds everything that is wrong with the data. The arena logs the same when it starts. */
	UFUNCTION(BlueprintCallable, Category = "Arena Economy")
	bool FindProblems(TArray<FString>& Problems) const;

	/** What can never be bought or reached, what can be locked for ever, and how prices keep up with income. Takes seconds. */
	UFUNCTION(BlueprintCallable, Category = "Arena Economy")
	FString MakeReport(int32 Players = 4, int32 Rounds = 30) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings", meta = (ClampMin = "0"))
	int32 StartingPoints = 500;

	/** Nobody can have more. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings", meta = (ClampMin = "1", ClampMax = "1000000000"))
	int32 MostPoints = 1000000000;

	/** For each player. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings", meta = (ClampMin = "0.1"))
	double RequestsPerSecond = 5;

	/** Requests a player can make at once after a pause. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings", meta = (ClampMin = "1"))
	int32 RequestBurst = 10;

	/** Players whose points and items are kept, connected or not. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings", meta = (ClampMin = "1"))
	int32 RememberedPlayers = 32;

	/** Enemies whose hits and helpers are remembered. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Settings", meta = (ClampMin = "1"))
	int32 RememberedTargets = 512;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaVariable> Variables;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaZone> Zones;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaDoor> Doors;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaStat> Stats;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaSlot> Slots;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaItem> Items;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaOffer> Offers;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaBox> Boxes;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Arena")
	TArray<FArenaEarning> Earnings;
};
