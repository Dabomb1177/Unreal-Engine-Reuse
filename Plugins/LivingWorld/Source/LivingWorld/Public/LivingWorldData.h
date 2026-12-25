#pragma once

#include "CoreMinimal.h"
#include "LivingWorldData.generated.h"

UENUM(BlueprintType)
enum class ELivingWorldGood : uint8
{
	Food,
	Medicine,
	Materials,
	Arms,
	Comforts
};

/** What a faction has declared about a player. */
UENUM(BlueprintType)
enum class ELivingWorldStanding : uint8
{
	Outlaw,
	Stranger,
	Honoured
};

UENUM(BlueprintType)
enum class ELivingWorldPact : uint8
{
	None,
	Truce,
	Trade,
	Alliance,
	War
};

UENUM(BlueprintType)
enum class ELivingWorldQuestKind : uint8
{
	FeedTheHungry UMETA(ToolTip = "Bring Amount measures of food to Region. Report it with GiveGoods."),
	TurnTheArmy UMETA(ToolTip = "Stop Party, an army on its way to Region. DestroyParty."),
	GuardCaravan UMETA(ToolTip = "Keep Party safe until it arrives. SecureRegion makes its road safer."),
	Avenge UMETA(ToolTip = "The giver wants justice for Event. KillPerson with AgainstPerson. If that is 0, another player is to blame."),
	MakePeace UMETA(ToolTip = "End the war of Faction and AgainstFaction. MakePeace."),
	RestoreExile UMETA(ToolTip = "The people of Region want their old rulers back. RaiseRebellion there."),
	RevealTruth UMETA(ToolTip = "AgainstFaction blames Faction for Event, wrongly. RevealTruth to AgainstFaction."),
	ClearRoad UMETA(ToolTip = "Region is dangerous. SecureRegion until its Danger is below 0.48.")
};

UENUM(BlueprintType)
enum class ELivingWorldPartyKind : uint8
{
	Caravan,
	Convoy UMETA(ToolTip = "Food for a hungry ally or a region of its own"),
	Army,
	Raiders,
	Migrants,
	Settlers,
	Troops UMETA(ToolTip = "Moving between regions of the same faction")
};

UENUM(BlueprintType)
enum class ELivingWorldRole : uint8
{
	Leader,
	Commander,
	Envoy,
	Steward
};

UENUM(BlueprintType)
enum class ELivingWorldStoryKind : uint8
{
	Feud,
	Revenge,
	RiseAndFall,
	Betrayal
};

/** What players did. The comment says which fields of the deed are used. */
UENUM(BlueprintType)
enum class ELivingWorldDeedKind : uint8
{
	GiveGoods UMETA(ToolTip = "Region, Good, Amount"),
	TakeGoods UMETA(ToolTip = "Region, Good, Amount"),
	KillSoldiers UMETA(ToolTip = "Region, Amount; Faction to hit the attackers of a battle there"),
	KillPerson UMETA(ToolTip = "Person"),
	SavePerson UMETA(ToolTip = "Person"),
	SecureRegion UMETA(ToolTip = "Region, Amount: tenths of a percent of danger removed, to 1000"),
	DestroyParty UMETA(ToolTip = "Party. Its cargo goes to the players"),
	RevealTruth UMETA(ToolTip = "Event, Faction: tell that faction who really did it"),
	MakePeace UMETA(ToolTip = "Faction, OtherFaction. Refused if one of them does not want it"),
	RaiseRebellion UMETA(ToolTip = "Region: call its people to arms against their rulers. Refused if Unrest is below 0.25, if they are fighting already, or if almost nobody is left")
};

UENUM(BlueprintType)
enum class ELivingWorldDeedResult : uint8
{
	Done,
	NoSuchPlayer,
	NoSuchTarget,
	BadAmount,
	Refused,
	NotRunning
};

USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldDeed
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	ELivingWorldDeedKind Kind = ELivingWorldDeedKind::GiveGoods;

	/** -1: where the player is. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	int32 Region = INDEX_NONE;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	int32 Faction = INDEX_NONE;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	int32 OtherFaction = INDEX_NONE;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	int64 Person = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	int64 Party = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	int64 Event = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	ELivingWorldGood Good = ELivingWorldGood::Food;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	int64 Amount = 0;

	/** False if nobody saw it. Others then guess who did it, and are often wrong. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Living World")
	bool bWitnessed = true;
};

USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldDeedReport
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	ELivingWorldDeedResult Result = ELivingWorldDeedResult::NotRunning;

	/** Pass it to Explain, or look for it among the causes of later events. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Event = 0;

	/** What really changed hands or died, which can be less than was asked for. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Amount = 0;
};

/** A region, as it is or as a player last knew it. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldPlace
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Region = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Name;

	/** The faction that controls it, or -1. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Owner = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString OwnerName;

	/** Whether it is a place on this map. If not, it exists only in the simulation. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	bool bOnMap = false;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FVector Location = FVector::ZeroVector;

	/** cm */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	float Radius = 0.f;

	/** The game day this was seen on. -1: never been there, only heard who holds it. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 SeenDay = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 People = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Soldiers = 0;

	/** 0 to 1. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	float Danger = 0.f;

	/** 0 to 1. Above 0.55 people may rebel. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	float Unrest = 0.f;

	/** 0 to 1: the part of the food people need that they do not get. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	float Hunger = 0.f;

	/** One for each ELivingWorldGood, in measures of food at an ordinary time. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<float> Prices;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	bool bUnderAttack = false;

	/** The last event the player heard of that changed who holds it, or 0. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 OwnerEvent = 0;

	bool operator==(const FLivingWorldPlace&) const = default;
};

USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldFaction
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Faction = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Leader;

	/** For deeds. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 LeaderPerson = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	bool bAlive = false;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<int32> Enemies;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<int32> Allies;

	/** What it thinks of the player, from -1000 to 1000. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Opinion = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	ELivingWorldStanding Standing = ELivingWorldStanding::Stranger;

	bool operator==(const FLivingWorldFaction&) const = default;
};

/** What people say about something that happened. It can be exaggerated, or blame the wrong side. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldNews
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Event = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Text;

	/** Where it happened, or -1. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Region = INDEX_NONE;

	/** The game day it was heard on. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Day = 0;

	/** How many roads the story has travelled. 0: it is known first hand. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Hops = 0;

	/** 0 to 1: how much it matters to history. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	float Weight = 0.f;

	bool operator==(const FLivingWorldNews&) const = default;
};

/** The beginning of a quest: somebody who really exists wants something for a real reason. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldQuest
{
	GENERATED_BODY()

	/** The same quest keeps the same key for as long as its reason exists. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Key = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	ELivingWorldQuestKind Kind = ELivingWorldQuestKind::FeedTheHungry;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Title;

	/** What moves the giver. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Motivation;

	/** What happens if nobody helps. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Consequence;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Giver;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 GiverPerson = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 GiverRegion = INDEX_NONE;

	/** On whose behalf. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Faction = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Region = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Against;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 AgainstFaction = INDEX_NONE;

	/** Who must die (Avenge) or leads the army (TurnTheArmy), or 0. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 AgainstPerson = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Party = 0;

	/** The event behind it. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Event = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Amount = 0;

	/** The day a party arrives, for the quests about one. Otherwise -1: open until its reason is gone. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 LastDay = INDEX_NONE;

	/** 0 to 1. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	float Stakes = 0.f;

	bool operator==(const FLivingWorldQuest&) const = default;
};

/** People on the road between two regions. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldParty
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Party = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	ELivingWorldPartyKind Kind = ELivingWorldPartyKind::Caravan;

	/** A faction, or -1. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Owner = INDEX_NONE;

	/** The road it is on. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 From = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 To = INDEX_NONE;

	/** Where it is going in the end. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Goal = INDEX_NONE;

	/** 0 to 1, along the road. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	float Progress = 0.f;

	/** Whether both ends of the road are on this map. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	bool bOnMap = false;

	/** On the straight line between the two places. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FVector Location = FVector::ZeroVector;

	/** Soldiers not included. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 People = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Soldiers = 0;

	/** One for each ELivingWorldGood. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<int64> Cargo;

	/** Who leads it, or 0. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Commander = 0;
};

/** Somebody with a name. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldPerson
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Person = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Name;

	/** -1: in exile. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Faction = INDEX_NONE;

	/** The faction somebody in exile has lost, or -1. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 LostFaction = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Region = INDEX_NONE;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	ELivingWorldRole Role = ELivingWorldRole::Steward;

	/** Years of life. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Age = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	bool bAlive = false;

	/** The event of the death, for Explain, or 0. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int64 Death = 0;

	/** From -100 to 100, like all five. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Aggression = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Greed = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Honour = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Caution = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Kindness = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<int64> Kin;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<int64> Friends;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<int64> Rivals;

	/** What they feel about the player for what was done to them and theirs, from -1000 to 1000. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Feeling = 0;
};

/** A chain of events that belong together. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldStory
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	ELivingWorldStoryKind Kind = ELivingWorldStoryKind::Feud;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Title;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Hero;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	FString Rival;

	/** Oldest first. Each one can be passed to Explain. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<int64> Events;

	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	bool bOngoing = false;
};

/** Everything one player knows. */
USTRUCT(BlueprintType)
struct LIVINGWORLD_API FLivingWorldKnowledge
{
	GENERATED_BODY()

	/** Another number for another world, after StartWorld or a loaded save. 0 before the world has reached this player. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 World = 0;

	/** The game day. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Day = INDEX_NONE;

	/** Where the player is. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	int32 Region = INDEX_NONE;

	/** Up to date for this region and its neighbours, and as last seen for all others. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<FLivingWorldPlace> Places;

	/** The factions that hold a known place, as they were when the player was last near one of theirs. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<FLivingWorldFaction> Factions;

	/** Newest last. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<FLivingWorldNews> News;

	/** What people in this region and next door ask for, and what the player has heard of before, until its reason is gone. */
	UPROPERTY(BlueprintReadOnly, Category = "Living World")
	TArray<FLivingWorldQuest> Quests;

	bool operator==(const FLivingWorldKnowledge&) const = default;
};
