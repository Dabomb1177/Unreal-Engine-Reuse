#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace reuse::tacticalai
{
/** Up to 64 yes-or-no facts about the world. */
using FactSet = std::uint64_t;

/** Some facts and the values they must have, or will get. */
struct Condition
{
	FactSet Mask = 0;
	FactSet Value = 0;

	bool HoldsIn(FactSet Facts) const { return ((Facts ^ Value) & Mask) == 0; }
	FactSet ApplyTo(FactSet Facts) const { return (Facts & ~Mask) | (Value & Mask); }
	Condition& With(int Fact, bool bValue = true)
	{
		if (Fact >= 0 && Fact < 64)
		{
			Mask |= FactSet(1) << Fact;
			Value = bValue ? Value | (FactSet(1) << Fact) : Value & ~(FactSet(1) << Fact);
		}
		return *this;
	}
};

struct PlannerAction
{
	Condition Needs;
	Condition Gives;
	double Cost = 1.0;
	bool bUsable = true;
};

struct Plan
{
	static constexpr int MaxSteps = 10;
	std::array<std::int16_t, MaxSteps> Steps{}; // indexes of actions
	int Count = 0;
	double Cost = 0.0;
	int Expanded = 0;
	bool bFound = false;
	bool bOptimal = false; // false when the search was cut short and this is only the best plan it had
};

/** Finds the cheapest sequence of actions that reaches a goal: A* over sets of facts, with a hard limit on work. */
class Planner
{
public:
	Plan Find(std::span<const PlannerAction> Actions, FactSet Start, const Condition& Goal, int MaxExpanded = 400);

	/**
	 * The first step from which the rest of the plan still works given what is true now, or -1. Steps before it
	 * are no longer needed; -1 means a new plan is needed.
	 */
	static int Resume(std::span<const PlannerAction> Actions, const Plan& Old, FactSet Facts, const Condition& Goal);

private:
	struct Node
	{
		FactSet Facts;
		double Cost;
		std::int32_t Parent;
		std::int32_t SameFacts; // the previous node with these facts
		std::int16_t Action;
		std::int16_t Depth;
	};
	struct Open
	{
		double Estimate;
		std::int32_t Index;
	};
	std::vector<Node> Nodes;
	std::vector<Open> Queue;
	std::unordered_map<FactSet, std::int32_t> Known;
};
}
