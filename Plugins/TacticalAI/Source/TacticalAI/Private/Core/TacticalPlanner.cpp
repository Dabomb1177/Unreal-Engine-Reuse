#include "Core/TacticalPlanner.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace reuse::tacticalai
{
Plan Planner::Find(std::span<const PlannerAction> Actions, FactSet Start, const Condition& Goal, int MaxExpanded)
{
	const auto IsAllowed = [](const PlannerAction& Action) { return Action.bUsable && std::isfinite(Action.Cost); };
	const auto CostOf = [](const PlannerAction& Action) { return std::max(1.0e-3, Action.Cost); };

	// Admissible: every action fixes at most MostFixed goal facts and costs at least Cheapest.
	int MostFixed = 1;
	double Cheapest = std::numeric_limits<double>::max();
	for (const PlannerAction& Action : Actions)
	{
		if (IsAllowed(Action))
		{
			const FactSet Fixes = Action.Gives.Mask & Goal.Mask & ~(Action.Gives.Value ^ Goal.Value);
			MostFixed = std::max(MostFixed, std::popcount(Fixes));
			Cheapest = std::min(Cheapest, CostOf(Action));
		}
	}
	const auto Remaining = [&](FactSet Facts)
	{ return double((std::popcount((Facts ^ Goal.Value) & Goal.Mask) + MostFixed - 1) / MostFixed) * Cheapest; };
	const auto Later = [](const Open& A, const Open& B)
	{ return A.Estimate != B.Estimate ? A.Estimate > B.Estimate : A.Index > B.Index; };

	Plan Result;
	Nodes.clear();
	Queue.clear();
	Known.clear();
	Nodes.push_back({Start, 0.0, -1, -1, -1, 0});
	Known.emplace(Start, 0);
	Queue.push_back({Goal.HoldsIn(Start) ? 0.0 : Remaining(Start), 0});
	std::int32_t Final = -1;
	while (!Queue.empty())
	{
		std::pop_heap(Queue.begin(), Queue.end(), Later);
		const std::int32_t Index = Queue.back().Index;
		Queue.pop_back();
		const Node Here = Nodes[std::size_t(Index)];
		if (Goal.HoldsIn(Here.Facts))
		{
			Final = Index;
			Result.bOptimal = true;
			break;
		}
		if (Result.Expanded >= MaxExpanded)
		{
			// Out of time: settle for the cheapest complete plan among those not looked at yet.
			for (std::int32_t I = 0; I < std::int32_t(Nodes.size()); ++I)
			{
				if (Goal.HoldsIn(Nodes[std::size_t(I)].Facts) && (Final < 0 || Nodes[std::size_t(I)].Cost < Nodes[std::size_t(Final)].Cost))
				{
					Final = I;
				}
			}
			break;
		}
		++Result.Expanded;
		if (Here.Depth >= Plan::MaxSteps)
		{
			continue;
		}
		for (std::size_t I = 0; I < Actions.size(); ++I)
		{
			const PlannerAction& Action = Actions[I];
			const FactSet Facts = Action.Gives.ApplyTo(Here.Facts);
			if (!IsAllowed(Action) || !Action.Needs.HoldsIn(Here.Facts) || Facts == Here.Facts)
			{
				continue;
			}
			const double Cost = Here.Cost + CostOf(Action);
			const std::int16_t Depth = std::int16_t(Here.Depth + 1);
			const auto [Entry, bNew] = Known.try_emplace(Facts, -1);
			bool bWorse = false;
			for (std::int32_t Other = Entry->second; Other >= 0 && !bWorse; Other = Nodes[std::size_t(Other)].SameFacts)
			{
				// A dearer way still matters when it is shorter, because plans have a maximum length.
				bWorse = Nodes[std::size_t(Other)].Cost <= Cost && Nodes[std::size_t(Other)].Depth <= Depth;
			}
			if (!bWorse)
			{
				const std::int32_t Added = std::int32_t(Nodes.size());
				Nodes.push_back({Facts, Cost, Index, Entry->second, std::int16_t(I), Depth});
				Entry->second = Added;
				Queue.push_back({Cost + Remaining(Facts), Added});
				std::push_heap(Queue.begin(), Queue.end(), Later);
			}
		}
	}
	if (Final >= 0)
	{
		Result.bFound = true;
		Result.Cost = Nodes[std::size_t(Final)].Cost;
		Result.Count = Nodes[std::size_t(Final)].Depth;
		for (std::int32_t I = Final, Step = Result.Count; Step > 0; I = Nodes[std::size_t(I)].Parent)
		{
			Result.Steps[std::size_t(--Step)] = Nodes[std::size_t(I)].Action;
		}
	}
	return Result;
}

int Planner::Resume(std::span<const PlannerAction> Actions, const Plan& Old, FactSet Facts, const Condition& Goal)
{
	for (int First = Old.Count - 1; First >= 0; --First)
	{
		FactSet State = Facts;
		bool bWorks = true;
		for (int I = First; I < Old.Count && bWorks; ++I)
		{
			const std::size_t Index = std::size_t(Old.Steps[std::size_t(I)]);
			bWorks = Index < Actions.size() && Actions[Index].bUsable && Actions[Index].Needs.HoldsIn(State);
			State = bWorks ? Actions[Index].Gives.ApplyTo(State) : State;
		}
		if (bWorks && Goal.HoldsIn(State))
		{
			return First;
		}
	}
	return -1;
}
}
