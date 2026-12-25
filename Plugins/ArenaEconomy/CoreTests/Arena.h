// Short ways to write definitions, and a complete example arena.
#pragma once

#include "Core/Economy.h"
#include "coretest.h"

#include <chrono>
#include <string>
#include <vector>

#if defined(__SANITIZE_ADDRESS__)
inline constexpr int Heavy = 1; // sanitizers are about ten times slower
#else
inline constexpr int Heavy = 10;
#endif

namespace reuse::arenaeconomy
{
inline std::ostream& operator<<(std::ostream& S, Refusal Why) { return S << ToText(Why); }
}

namespace arena
{
using namespace reuse::arenaeconomy;

inline EffectDef Give(std::string Item, double Count = 1) { return {EffectKind::GiveItem, std::move(Item), Count, 0}; }
inline EffectDef TeamGive(std::string Item) { return {EffectKind::GiveItemToTeam, std::move(Item), 1, 0}; }
inline EffectDef Take(std::string Item, double Count = 1) { return {EffectKind::TakeItem, std::move(Item), Count, 0}; }
inline EffectDef Open(std::string Door) { return {EffectKind::OpenDoor, std::move(Door), 1, 0}; }
inline EffectDef Set(std::string Variable, double Value, double Seconds = 0) { return {EffectKind::SetVariable, std::move(Variable), Value, Seconds}; }
inline EffectDef Add(std::string Variable, double Value) { return {EffectKind::AddVariable, std::move(Variable), Value, 0}; }
inline EffectDef Upgrade(std::string Slot) { return {EffectKind::UpgradeHeld, std::move(Slot), 1, 0}; }
inline EffectDef RollBox(std::string Box) { return {EffectKind::RollBox, std::move(Box), 1, 0}; }

inline OfferDef& Offer(Definition& D, std::string Id, std::string Price, std::vector<EffectDef> Effects, std::vector<std::string> Zones = {})
{
	OfferDef O;
	O.Id = std::move(Id);
	O.Price = std::move(Price);
	O.Effects = std::move(Effects);
	O.Zones = std::move(Zones);
	D.Offers.push_back(std::move(O));
	return D.Offers.back();
}

inline void Door(Definition& D, std::string Id, std::string From, std::string To, std::string Price)
{
	DoorDef New;
	New.Id = Id;
	New.From = std::move(From);
	New.To = std::move(To);
	D.Doors.push_back(std::move(New));
	Offer(D, Id, std::move(Price), {Open(Id)});
}

inline ItemDef& Item(Definition& D, std::string Id, std::string Slot = "", int Most = 1)
{
	ItemDef I;
	I.Id = std::move(Id);
	I.Slot = std::move(Slot);
	I.MostPerPlayer = Most;
	D.Items.push_back(std::move(I));
	return D.Items.back();
}

inline SlotDef& Slot(Definition& D, std::string Id, int Places, bool bReplace)
{
	SlotDef S;
	S.Id = std::move(Id);
	S.Places = Places;
	S.bReplace = bReplace;
	D.Slots.push_back(std::move(S));
	return D.Slots.back();
}

inline EarnDef& Earning(Definition& D, std::string Id, std::string Amount, Trigger When, std::string Tag = "")
{
	EarnDef E;
	E.Id = std::move(Id);
	E.Amount = std::move(Amount);
	E.When = When;
	E.Tag = std::move(Tag);
	D.Earnings.push_back(std::move(E));
	return D.Earnings.back();
}

inline VariableDef Variable(std::string Id, double Start = 0) { return {std::move(Id), Start, 0, 1'000'000}; }

/** Eight zones, power, wall weapons, perks, a box, upgrades and a trap. */
inline Definition Classic()
{
	Definition D;
	D.Variables = {Variable("power"), Variable("trap")};
	D.Stats = {{"weapon_places", 2, 0, 5}, {"earn", 1, 0, 100}, {"damage", 1, 0, 100}};
	Slot(D, "weapon", 2, true).PlacesStat = "weapon_places";
	Slot(D, "perk", 4, false);

	const auto Weapon = [&D](const char* Id, double Power)
	{
		ItemDef& I = Item(D, Id, "weapon");
		I.bRefill = true;
		I.HighestLevel = 3;
		I.Power = Power;
	};
	Weapon("pistol", 1);
	Weapon("carbine", 3);
	Weapon("shotgun", 4);
	Weapon("smg", 5);
	Weapon("rifle", 6);
	Weapon("lmg", 9);
	Weapon("sniper", 5);
	Weapon("ray_gun", 20);
	Weapon("arc_gun", 25);
	const auto Perk = [&D](const char* Id, double Power) { Item(D, Id, "perk").Power = Power; };
	Perk("health", 8);
	Perk("reload", 4);
	Perk("speed", 3);
	Perk("revive", 2);
	Perk("carry", 3);
	D.Items.back().Modifiers = {{"weapon_places", Stacking::Add, 1, 0, ""}};
	Item(D, "monkey", "", 3).Power = 1;

	Door(D, "door_lobby", "spawn", "lobby", "750");
	Door(D, "door_yard", "spawn", "yard", "750");
	Door(D, "door_garage", "yard", "garage", "1000");
	Door(D, "door_stairs", "lobby", "upstairs", "1000");
	Door(D, "door_bridge", "upstairs", "garage", "1250");
	Door(D, "door_power", "garage", "power_room", "1250");
	Door(D, "door_cellar", "power_room", "cellar", "1500");
	Door(D, "door_lab", "cellar", "lab", "2000");
	D.Zones = {{"spawn", true}};
	Offer(D, "power_switch", "0", {Set("power", 1)}, {"power_room"});

	const auto Wall = [&D](const char* Id, int Price, const char* Zone)
	{
		Offer(D, std::string("wall_") + Id, "owned(" + std::string(Id) + ") ? " + std::to_string(Price / 2) + " : " + std::to_string(Price), {Give(Id)}, {Zone});
	};
	Wall("carbine", 600, "spawn");
	Wall("shotgun", 1500, "lobby");
	Wall("smg", 1200, "yard");
	Wall("rifle", 1800, "upstairs");
	const auto Machine = [&D](const char* PerkName, int Price, const char* Zone)
	{
		Offer(D, std::string("perk_") + PerkName, std::to_string(Price), {Give(PerkName)}, {Zone}).Condition = "power";
	};
	Machine("health", 2500, "garage");
	Machine("reload", 3000, "upstairs");
	Machine("speed", 2000, "yard");
	Machine("revive", 1500, "spawn");
	Machine("carry", 4000, "cellar");
	Offer(D, "upgrade", "5000 * pow(3, held_level - 1)", {Upgrade("weapon")}, {"lab"}).Condition = "power";
	OfferDef& Trap = Offer(D, "trap_yard", "1000", {Set("trap", 1, 30)}, {"yard"});
	Trap.Condition = "power";
	Trap.TeamCooldown = 60;

	BoxDef Box;
	Box.Id = "box";
	const auto Entry = [&Box](const char* Name, int Weight, bool bRare) { Box.Entries.push_back({Name, Weight, "", bRare}); };
	Entry("carbine", 20, false);
	Entry("shotgun", 20, false);
	Entry("smg", 20, false);
	Entry("rifle", 15, false);
	Entry("sniper", 15, false);
	Entry("lmg", 10, false);
	Entry("monkey", 5, false);
	Entry("ray_gun", 3, true);
	Entry("arc_gun", 1, true);
	Box.Places = {{"box_lobby", "lobby"}, {"box_garage", "garage"}, {"box_lab", "lab"}};
	Box.MoveChance = 0.15;
	Box.LuckAfter = 10;
	Box.SureAfter = 25;
	D.Boxes.push_back(Box);
	Offer(D, "box", "950", {RollBox("box")});

	Earning(D, "hit", "10 * stat(earn)", Trigger::Hit).MostPerTarget = 10;
	Earning(D, "headshot_kill", "100 * stat(earn)", Trigger::Kill, "headshot");
	Earning(D, "kill", "60 * stat(earn)", Trigger::Kill);
	Earning(D, "assist", "25 * stat(earn)", Trigger::Assist);
	Earning(D, "repair", "10 * stat(earn)", Trigger::Manual).MostPointsPerRound = 100;
	return D;
}

/** A configured economy. Definition problems fail the test and are printed. */
struct Match
{
	explicit Match(const Definition& D, std::uint64_t Seed = 1) : E(Seed)
	{
		std::vector<std::string> Problems;
		EXPECT(E.Configure(D, Problems));
		for (const std::string& P : Problems)
		{
			std::printf("%s\n", P.c_str());
		}
	}
	std::int32_t Offer(std::string_view Name) const { return E.GetRules().Find(Reading::Bought, Name); }
	std::int32_t Item(std::string_view Name) const { return E.GetRules().Find(Reading::Owned, Name); }
	std::int32_t Stat(std::string_view Name) const { return E.GetRules().Find(Reading::Stat, Name); }
	Points Balance(std::int32_t Who) const { return E.GetLedger().Balance(Who); }
	std::int32_t Count(std::int32_t Who, std::string_view Name) const { return E.GetBuyer(Who).Items[std::size_t(Item(Name))].Count; }
	std::int32_t Level(std::int32_t Who, std::string_view Name) const { return E.GetBuyer(Who).Items[std::size_t(Item(Name))].Level; }
	bool IsOpen(std::string_view Name) const { return E.GetState().Open[std::size_t(E.GetRules().Find(Reading::Open, Name))] != 0; }
	Refusal Buy(std::int32_t Who, std::string_view Name, double Now = 0, Points Offered = 0) { return E.Purchase(Who, Offer(Name), Offered, 0, Now).Why; }
	std::int32_t Join(std::string_view Key, Points Money, double Now = 0)
	{
		const std::int32_t Who = E.AddPlayer(Key, Now);
		E.TakePoints(Who, HighestPoints, "test", Now);
		E.GivePoints(Who, Money, "test", Now);
		return Who;
	}

	Economy E;
};

inline double Milliseconds(std::chrono::steady_clock::time_point Since)
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Since).count();
}
}
