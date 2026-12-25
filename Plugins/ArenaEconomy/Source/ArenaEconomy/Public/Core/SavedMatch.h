#pragma once

#include "Core/Ledger.h"

#include <cstdint>
#include <string>
#include <vector>

namespace reuse::arenaeconomy
{
/**
 * The state of a match with names instead of numbers, so it survives a change of the definition.
 * Times are the seconds that are left. Used for saves and for changing the definition while playing.
 */
struct SavedMatch
{
	struct Named { std::string Name; std::int64_t Value = 0; };
	struct Timed { std::string Name; double Value = 0; double Left = 0; };
	struct Item { std::string Name; std::int32_t Count = 0; std::int32_t Level = 0; std::uint32_t Order = 0; };
	struct Player
	{
		std::string Key; // empty when this player was forgotten
		Points Balance = 0;
		std::uint32_t LastRequest = 0;
		std::string Held;
		std::vector<Item> Items;
		std::vector<Named> Bought, Earned, Dry;
		std::vector<Timed> Cooldowns, EarnCooldowns;
	};
	struct Part { std::string Offer; std::uint32_t Player = 0; Points Paid = 0; };
	struct Offer { std::string Name; std::int32_t Bought = 0; std::int32_t Sold = 0; double Cooldown = 0; };
	struct Box
	{
		std::string Name, Place, NextPlace, Item;
		std::uint8_t Phase = 0;
		std::uint32_t Owner = 0;
		std::int32_t RollsHere = 0;
		double TakeLeft = 0, TeamLeft = 0, EndLeft = 0;
	};

	std::int32_t Round = 1;
	std::uint64_t Dice = 0;
	std::vector<Timed> Variables;
	std::vector<Named> Doors;
	std::vector<Offer> Offers;
	std::vector<Player> Players;
	std::vector<Part> Parts;
	std::vector<Box> Boxes;
};
}
