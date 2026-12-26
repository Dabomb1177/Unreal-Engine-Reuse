#include "coretest.h"

#include "Core/TacticalDomain.h"

#include <algorithm>
#include <map>

using namespace reuse::tacticalai;

namespace
{
/** The cheapest cost by trying everything: relaxes all states over and over, MaxSteps times. */
double CheapestBruteForce(const std::vector<PlannerAction>& Actions, FactSet Start, const Condition& Goal)
{
	std::map<FactSet, double> Costs{{Start, 0.0}};
	double Best = Goal.HoldsIn(Start) ? 0.0 : Infinite;
	for (int Step = 0; Step < Plan::MaxSteps; ++Step)
	{
		std::map<FactSet, double> Next;
		for (const auto& [Facts, Cost] : Costs)
		{
			for (const PlannerAction& Action : Actions)
			{
				if (Action.bUsable && Action.Needs.HoldsIn(Facts))
				{
					const FactSet After = Action.Gives.ApplyTo(Facts);
					const auto Known = Next.try_emplace(After, Infinite).first;
					Known->second = std::min(Known->second, Cost + Action.Cost);
					Best = Goal.HoldsIn(After) ? std::min(Best, Known->second) : Best;
				}
			}
		}
		Costs = std::move(Next);
	}
	return Best;
}

Condition RandomCondition(Random& Dice, int Facts, int Size)
{
	Condition Made;
	for (int I = 0; I < Size; ++I)
	{
		Made.With(Dice.Below(Facts), Dice.Below(2) > 0);
	}
	return Made;
}
}

TEST(PlansAreAsCheapAsBruteForceSaysTheyCanBe)
{
	Planner Plans;
	int Found = 0;
	int Longest = 0;
	for (std::uint64_t Seed = 0; Seed < 1000; ++Seed)
	{
		Random Dice(Seed);
		constexpr int Facts = 8;
		std::vector<PlannerAction> Actions;
		for (int I = 0; I < 16; ++I)
		{
			Actions.push_back({RandomCondition(Dice, Facts, 2), RandomCondition(Dice, Facts, 1 + Dice.Below(2)), Dice.Range(0.2, 4.0), Dice.Below(8) > 0});
		}
		const FactSet Start = Dice.Next() & ((1u << Facts) - 1);
		const Condition Goal = RandomCondition(Dice, Facts, 4);
		const Plan Made = Plans.Find(Actions, Start, Goal, 100000);
		const double Best = CheapestBruteForce(Actions, Start, Goal);
		EXPECT_EQ(Made.bFound, Best < Infinite);
		if (!Made.bFound)
		{
			continue;
		}
		++Found;
		Longest = std::max(Longest, Made.Count);
		EXPECT(Made.bOptimal);
		EXPECT_NEAR(Made.Cost, Best, 1.0e-9);
		FactSet State = Start;
		for (int I = 0; I < Made.Count; ++I)
		{
			const PlannerAction& Step = Actions[std::size_t(Made.Steps[std::size_t(I)])];
			EXPECT(Step.bUsable && Step.Needs.HoldsIn(State));
			State = Step.Gives.ApplyTo(State);
		}
		EXPECT(Goal.HoldsIn(State));
	}
	EXPECT(Found > 300 && Found < 1000);
	EXPECT(Longest >= 6); // otherwise this proved little
}

TEST(PlanningStopsAtItsLimitAndSaysSo)
{
	// 20 independent facts: a million states, and only the full set satisfies the goal.
	std::vector<PlannerAction> Actions;
	Condition All;
	for (int I = 0; I < 20; ++I)
	{
		Actions.push_back({Condition(), Condition().With(I), 1.0});
		All.With(I);
	}
	Planner Plans;
	const Plan Hopeless = Plans.Find(Actions, 0, All, 300);
	EXPECT(!Hopeless.bFound && !Hopeless.bOptimal);
	EXPECT(Hopeless.Expanded <= 300);
	const Plan Trivial = Plans.Find(Actions, ~FactSet(0), All, 300);
	EXPECT(Trivial.bFound && Trivial.Count == 0);
}

TEST(BrokenPlannerInputGivesNoPlanRatherThanABadOne)
{
	const Condition Goal = Condition().With(1);
	Planner Plans;
	EXPECT(!Plans.Find({}, 0, Goal).bFound);
	const std::vector<PlannerAction> Broken{
		{Condition(), Goal, std::nan(""), true}, {Condition(), Goal, Infinite, true}, {Condition(), Goal, 1.0, false}};
	EXPECT(!Plans.Find(Broken, 0, Goal).bFound);
	const std::vector<PlannerAction> Free{{Condition(), Goal, -5.0, true}};
	EXPECT(Plans.Find(Free, 0, Goal).Cost > 0.0); // no reward for running in circles
	EXPECT_EQ(Condition().With(64).With(-1).Mask, FactSet(0));
	Plan Stale;
	Stale.bFound = true;
	Stale.Count = 1;
	Stale.Steps[0] = 99;
	EXPECT_EQ(Planner::Resume(Free, Stale, 0, Goal), -1);
}

TEST(AnInterruptedPlanIsPickedUpWhereItStillWorks)
{
	using enum Fact;
	const Domain Rules = Domain::Standard();
	EXPECT(Rules.Problems().empty());
	std::vector<PlannerAction> Actions;
	for (const ActionDef& Each : Rules.Actions)
	{
		Actions.push_back({Each.Needs, Each.Gives, Each.Cost});
	}
	const Condition Down = Condition().With(int(TargetDown));
	const auto Facts = [](std::initializer_list<Fact> True)
	{
		FactSet Set = 0;
		for (const Fact Each : True) { Set |= FactSet(1) << int(Each); }
		return Set;
	};
	// In cover with an empty gun: reload, then fire.
	Planner Plans;
	const Plan Made = Plans.Find(Actions, Facts({HasGun, HasReserve, TargetKnown, TargetRecent, InRange, InCover}), Down);
	REQUIRE(Made.bFound && Made.Count == 2);
	EXPECT_EQ(Rules.Actions[std::size_t(Made.Steps[0])].Name, std::string("Reload"));
	EXPECT_EQ(Rules.Actions[std::size_t(Made.Steps[1])].Name, std::string("FireFromCover"));
	EXPECT_EQ(Planner::Resume(Actions, Made, Facts({HasGun, HasReserve, TargetKnown, TargetRecent, InRange, InCover}), Down), 0);
	EXPECT_EQ(Planner::Resume(Actions, Made, Facts({HasGun, HasReserve, Loaded, TargetKnown, TargetRecent, InRange, InCover}), Down), 1);
	// Flushed out of cover: neither step works any more.
	EXPECT_EQ(Planner::Resume(Actions, Made, Facts({HasGun, HasReserve, Loaded, TargetKnown, TargetRecent, InRange}), Down), -1);
}

TEST(MistakesInRulesAreReported)
{
	Domain Rules = Domain::Standard();
	Rules.Goals.push_back({"Impossible", Condition().With(FirstCustomFact), 1.0, {}, {}, 0.0});
	Rules.Actions.push_back(Rules.Actions[0]);
	Rules.Actions.push_back({"Nothing", Condition(), Condition(), -1.0, {}, Spot::Here, Verb::Custom});
	EXPECT_EQ(Rules.Problems().size(), std::size_t(4)); // the goal, the duplicate name, and twice for Nothing

	// An action that brings it about makes the goal possible.
	Domain Fixed = Domain::Standard();
	Fixed.Goals.push_back({"Possible", Condition().With(FirstCustomFact), 1.0, {}, {}, 0.0});
	Fixed.Actions.push_back({"Roar", Condition(), Condition().With(FirstCustomFact), 1.0, {}, Spot::Here, Verb::Custom});
	EXPECT(Fixed.Problems().empty());
}
