#pragma once

#include "Core/Planner.h"

#include <cstdint>
#include <string>
#include <vector>

/**
 * Plays whole matches with simple player models through the real economy, to see when things can be
 * bought, whether prices keep up with income and whether one way to spend is always the best.
 */
namespace reuse::arenaeconomy
{
struct PlayerModel
{
	std::string Name = "average";
	double KillShare = 1;       // compared to the other players
	double HitsPerKill = 5;
	double HeadshotShare = 0.25;
	double HelpShare = 0.3;     // of the enemies someone else kills
	double RepairsPerRound = 10; // times the first Manual earning rule applies
};

enum class Habit : std::uint8_t
{
	SaveUp,    // buys nothing
	Cheapest,  // whatever costs least
	Strongest, // saves for whatever adds the most Power
	BestValue, // the most Power for the points
	Box,       // only offers that roll a box, and what leads there
	InOrder,   // the offers in Wants, one after another
};

struct Strategy
{
	std::string Name;
	Habit How = Habit::BestValue;
	std::vector<std::string> Wants;
};

struct BalanceSettings
{
	std::int32_t Rounds = 30;
	std::int32_t Runs = 5;
	std::uint64_t Seed = 1;
	std::string EnemiesPerRound = "6 + 3 * round * players";
	double SecondsPerRound = 90;
	std::vector<PlayerModel> Players = {PlayerModel{}};
	std::vector<Strategy> Strategies = {{"cheapest first", Habit::Cheapest, {}}, {"strongest first", Habit::Strongest, {}},
		{"best value", Habit::BestValue, {}}, {"box only", Habit::Box, {}}};
};

struct BalanceReport
{
	/** Averages for one player, for each round. */
	struct Played
	{
		std::string Name;
		std::vector<double> Income, Unspent, Power;
		std::vector<double> BoughtShare; // for each offer: the share of matches in which it was bought
		std::vector<double> BoughtRound; // and the average round, when it was
	};
	struct OfferLine
	{
		std::string Id;
		Verdict Reachable = Verdict::Unknown; // for one player alone, within the simulated rounds
		Points RouteCost = 0;            // with everything needed first, when it is cheapest
		bool bCheapest = false;          // otherwise RouteCost is the cheapest way that was found
		std::int32_t AffordableRound = 0; // for someone who saves for it alone. 0 is never
		double Power = 0;
		std::string WorseThan;           // an offer for the same slot that is at least as strong and never costs more
	};

	std::vector<OfferLine> Offers;
	std::vector<double> Income;     // for someone who buys nothing, in each round
	std::vector<double> PriceLevel; // the sum of all prices compared to the first round
	std::vector<Played> Strategies;
	std::int32_t Dominant = -1;     // a strategy that is never weaker than another and clearly stronger overall
	std::vector<std::string> Findings;
};

bool Simulate(const Definition& Def, const BalanceSettings& Settings, BalanceReport& Report, std::vector<std::string>& Problems);
std::string ToText(const BalanceReport& Report);
}
