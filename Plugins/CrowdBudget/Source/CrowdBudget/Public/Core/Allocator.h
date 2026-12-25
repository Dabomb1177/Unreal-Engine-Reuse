#pragma once

#include "Core/CrowdConfig.h"

#include <span>
#include <vector>

namespace reuse::crowdbudget
{
/** One character that needs a level. */
struct Candidate
{
	float Value = 0;          // what level 0 is worth to the players
	float Weight = 1;         // its cost relative to an ordinary character
	float Keep = 1;           // above 1, prefers what it already has over an equal new claim
	std::uint8_t Best = 0;    // it may not get a better (lower) level than this
	std::uint8_t Worst = 0;   // nor a worse one than this, whatever the budget says
	std::uint8_t Current = 0;
	std::uint8_t Chosen = 0;  // the answer
};

struct Allocation
{
	double Cost = 0;            // per frame, in the unit of FrameCost
	bool Overcommitted = false; // the cheapest permitted levels alone exceed the budget
};

/**
 * Chooses one level for every character so that the total of value times quality is as high as
 * possible within the budget (a multiple-choice knapsack). All characters share one table of levels,
 * so the best mix is found by giving out upgrades in order of value per cost. Instead of sorting all
 * upgrades they are counted into buckets, and only those near the limit are sorted, which makes the
 * time linear in the number of characters. The result misses the best possible value by less than
 * one upgrade of one character.
 */
class Allocator
{
public:
	Allocation Solve(std::span<Candidate> Characters, std::span<const float> FrameCost,
		std::span<const float> Quality, double Budget);

private:
	/** The levels worth using between two limits, from cheapest to best, each step giving less per cost. */
	struct Ladder
	{
		std::array<std::uint8_t, MaxLevels> Level{};
		std::array<float, MaxLevels> StepCost{};
		std::array<float, MaxLevels> StepRate{}; // quality per cost
		int Count = 0;

		void Build(std::span<const float> Cost, std::span<const float> Quality, int Best, int Worst);
	};

	struct Upgrade
	{
		float Efficiency = 0;
		float Cost = 0;
		float Gain = 0;
		std::uint32_t Character = 0;
		std::uint8_t Step = 0;
		std::uint8_t Before = 0; // the level it had before the upgrade was taken
	};

	const Ladder& LadderOf(const Candidate& Each) const { return Ladders[Each.Best][Each.Worst]; }
	/** Takes back less valuable upgrades when that pays for a more valuable one. */
	bool MakeRoom(const Upgrade& For, std::span<Candidate> Characters, double& Cost, double Budget);

	std::array<std::array<Ladder, MaxLevels>, MaxLevels> Ladders;
	std::vector<double> BucketCost;
	std::vector<std::uint32_t> BucketSize;
	std::vector<std::uint8_t> Rung; // where each character stands on its ladder
	std::vector<Upgrade> NearLimit;
	std::vector<Upgrade> Taken;
};
}
