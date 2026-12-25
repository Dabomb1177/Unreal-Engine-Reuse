#pragma once

#include "Core/Ledger.h"

#include <cstdint>
#include <string>
#include <vector>

/**
 * The whole economy as data. Things refer to each other by name, without regard to case. Formulas
 * are texts, see Expression.h. An effect may name an item, door or variable that is not listed: it
 * then exists with default settings. A formula may only name things that exist.
 */
namespace reuse::arenaeconomy
{
struct SettingsDef
{
	Points StartingPoints = 500;
	Points MostPoints = HighestPoints;
	double RequestsPerSecond = 5;
	std::int32_t RequestBurst = 10;
	std::int32_t RememberedPlayers = 32; // connected or not
	std::int32_t RememberedTargets = 512; // enemies whose hits and helpers are remembered
};

/** A number shared by the team, such as power being on. */
struct VariableDef
{
	std::string Id;
	double Start = 0;
	double Lowest = 0;
	double Highest = 1'000'000;
};

struct ZoneDef
{
	std::string Id;
	bool bStart = false; // when no zone is a start, the first one is
};

/** Connects two zones, or stands alone when From and To are empty. */
struct DoorDef
{
	std::string Id;
	std::string From;
	std::string To;
	bool bOneWay = false;
	bool bOpen = false;
};

struct StatDef
{
	std::string Id;
	double Base = 1;
	double Lowest = 0;
	double Highest = 1'000'000;
};

/**
 * In this order, whatever order the items were bought in: Base, plus the sum of Add, times one plus
 * the sum of Percent / 100, times every Multiply, then the largest Set replaces the result, then the
 * limits of the stat apply.
 */
enum class Stacking : std::uint8_t { Add, Percent, Multiply, Set };

struct ModifierDef
{
	std::string Stat;
	Stacking How = Stacking::Add;
	double Value = 0;
	double PerLevel = 0;    // added to Value for every level above the first
	std::string Exclusive;  // of the modifiers with the same name here, only the strongest counts
};

/** Items in the same slot compete for places, such as two weapons or four perks. */
struct SlotDef
{
	std::string Id;
	std::int32_t Places = 1;
	std::string PlacesStat; // when set, the stat decides instead of Places
	bool bReplace = false;  // when full, a new item replaces the held one instead of being refused
};

struct ItemDef
{
	std::string Id;
	std::string Slot;
	std::int32_t MostPerPlayer = 1;
	std::int32_t MostPerTeam = 0; // 0 is unlimited
	std::int32_t HighestLevel = 1;
	std::int32_t StartCount = 0; // what a new player already has
	bool bRefill = false; // buying it again refills it, such as ammunition, instead of being refused
	double Power = 0;     // how much it helps, for the balance report only
	std::vector<ModifierDef> Modifiers;
};

enum class EffectKind : std::uint8_t
{
	GiveItem,       // to the buyer, or to everyone who paid for a shared offer
	GiveItemToTeam, // to everyone who can hold it
	TakeItem,       // from the buyer
	UpgradeHeld,    // one level for the held item, which must be in the slot Target when that is set
	OpenDoor,
	SetVariable,    // back to its start after Seconds when that is above 0
	AddVariable,
	RollBox,
};

struct EffectDef
{
	EffectKind Kind = EffectKind::GiveItem;
	std::string Target;
	double Amount = 1;
	double Seconds = 0;
	bool operator==(const EffectDef&) const = default;
};

struct OfferDef
{
	std::string Id;
	std::string Price = "0";
	std::string Condition;          // empty is always
	std::vector<std::string> Zones; // where it can be bought, for the planner. Doors know their own zones
	std::int32_t Stock = 0;         // these limits are off at 0
	bool bRestockEachRound = false;
	std::int32_t LimitPerPlayer = 0;
	std::int32_t LimitPerTeam = 0;
	double PlayerCooldown = 0;
	double TeamCooldown = 0;
	bool bShared = false; // several players may each pay a part
	std::vector<EffectDef> Effects;
	bool operator==(const OfferDef&) const = default;
};

struct BoxEntryDef
{
	std::string Item;
	std::int32_t Weight = 1;
	std::string Condition;
	bool bRare = false; // counts for the protection against bad luck
};

struct BoxPlaceDef
{
	std::string Id;
	std::string Zone; // the box only moves to a place whose zone can be reached
};

struct BoxDef
{
	std::string Id;
	std::vector<BoxEntryDef> Entries;
	std::vector<BoxPlaceDef> Places; // it starts at the first one
	double SpinSeconds = 4;   // until the item can be taken
	double OwnerSeconds = 8;  // after that, only the buyer may take it
	double TeamSeconds = 4;   // after that, anyone may, and then it is gone
	std::int32_t MoveAfter = 4;    // rolls at one place before it can move
	double MoveChance = 0;    // 0 to 1, for each later roll. The buyer gets the price back
	double MoveSeconds = 10;
	std::int32_t LuckAfter = 0; // from this many rolls in a row without a rare item, rare weights are multiplied by 2, 3, 4...
	std::int32_t SureAfter = 0; // after this many, the next item is rare. 0 is never, for both
};

enum class Trigger : std::uint8_t { Manual, Hit, Kill, Assist };

/** For a hit or kill, the first rule in the list with that trigger and a fitting tag pays. */
struct EarnDef
{
	std::string Id;
	std::string Amount = "10";
	Trigger When = Trigger::Manual;
	std::string Tag;                  // such as "headshot". Empty fits everything
	std::int32_t MostPerTarget = 0;   // times each player is paid for the same target. 0 is unlimited
	Points MostPointsPerRound = 0;    // for each player. 0 is unlimited
	double MinSeconds = 0;            // between two payments to the same player
	double AssistShare = 0.2;         // of the damage, needed for an assist
	double AssistSeconds = 10;        // since the last hit, at most
};

struct Definition
{
	SettingsDef Settings;
	std::vector<VariableDef> Variables;
	std::vector<ZoneDef> Zones;
	std::vector<DoorDef> Doors;
	std::vector<StatDef> Stats;
	std::vector<SlotDef> Slots;
	std::vector<ItemDef> Items;
	std::vector<OfferDef> Offers;
	std::vector<BoxDef> Boxes;
	std::vector<EarnDef> Earnings;
};
}
