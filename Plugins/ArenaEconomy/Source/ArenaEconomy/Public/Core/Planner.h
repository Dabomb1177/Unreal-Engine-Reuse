#pragma once

#include "Core/Rules.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

/**
 * Plans purchases and proves what purchases can do. One player buys everything, points are never a
 * problem unless a price is above the most anyone can have, and rounds pass when that helps.
 *
 * A goal is a formula, such as "reachable(lab) && owned(key)". Every answer is either proven or
 * Unknown with the reason: nothing that was not looked at is called impossible or safe.
 */
namespace reuse::arenaeconomy
{
enum class Verdict : std::uint8_t { Yes, No, Unknown };

enum class Doubt : std::uint8_t
{
	None,
	CutShort,       // there were more than MostStates
	LaterRounds,    // true until LastRound, but something it depends on still changes after that
	SeveralPlayers, // true for one player alone, but limits for each player let a team do more
};

struct PlannerSettings
{
	std::int32_t Players = 1; // when there are several, what only holds for one of them is not called proven
	std::int32_t FirstRound = 1;
	std::int32_t LastRound = 50; // that is searched
	std::int32_t LongestMatch = 1000; // rounds. What only changes after this does not matter
	std::size_t MostStates = 20'000; // for each question
	std::int32_t MostRepeats = 10;   // purchases of one offer whose number matters and has no limit
	bool bUseShortcuts = true;       // false searches every order of purchases. Only for tests
};

struct PlanStep
{
	std::int32_t Offer = -1;   // -1 waits: for Round to start, or for a timed variable to end
	std::int32_t BoxItem = -1; // the item that has to come out of the box. -1 leaves whatever it is
	std::int32_t Held = -1;    // the item to hold, because it is upgraded or replaced
	std::int32_t Ends = -1;    // the timed variable to wait for
	std::int32_t Round = 1;
	Points Cost = 0;           // for a box item, the price times the rolls it takes on average for someone who owns none of its items
};

struct Route
{
	Verdict Possible = Verdict::Unknown;
	Doubt Why = Doubt::CutShort; // when it is unknown
	bool bCheapest = false; // proven
	bool bNeedsLuck = false;
	Points Cost = 0;
	Points AtLeast = 0;     // nothing cheaper exists, even when bCheapest is false
	std::vector<PlanStep> Steps;
	std::size_t States = 0;
};

struct Trap
{
	Verdict Exists = Verdict::Unknown;
	Doubt Why = Doubt::CutShort; // when it is unknown. SeveralPlayers also when it is only certain for one player alone
	std::vector<PlanStep> Steps; // after these purchases the goal can never be reached
	std::size_t States = 0;
};

class Planner
{
public:
	Planner(const Rules& InRules, const PlannerSettings& InSettings);

	/** The cheapest purchases that reach the goal. */
	Route FindRoute(const Expression& Goal);
	/** Purchases that make a goal impossible which was possible before. */
	Trap FindTrap(const Expression& Goal);

private:
	struct Push { std::int32_t Fact; Slope Way; };
	/** An offer, for a box also which item comes out and is taken, and for an upgrade which item it is for and from which level. */
	struct Choice { std::int32_t Offer; std::int32_t Entry; std::int32_t Item; std::int32_t Held; std::int32_t Level; double Rolls; };
	struct Must { std::vector<std::int32_t> AnyOf; double Cost; };
	struct About
	{
		std::vector<Push> Pushes;     // what it changes
		std::vector<Push> RouteNeeds; // what helps to make it, or to make it for less
		std::vector<Push> TrapNeeds;  // what can prevent it
		std::vector<Push> CountNeeds; // what leaves something for it to do
		double LeastCost = 0;
		bool bPriceCanPrevent = true;
		bool bSettled = true; // whether it is available does not change any more only because of the round
	};
	struct Slice;
	struct Bounds;
	struct Nodes;

	/** SettledFrom is the round from which on About::bSettled counts. */
	Planner(const Rules& InRules, const PlannerSettings& InSettings, std::int32_t SettledFrom);

	std::int32_t CountFact(std::int32_t I) const { return I; }
	std::int32_t LevelFact(std::int32_t I) const { return NumItems + I; }
	std::int32_t VariableFact(std::int32_t V) const { return 2 * NumItems + V; }
	std::int32_t DoorFact(std::int32_t D) const { return VariableFact(NumVariables) + D; }
	std::int32_t BoughtFact(std::int32_t O) const { return DoorFact(NumDoors) + O; }
	std::int32_t RoundFact() const { return BoughtFact(NumOffers); }
	std::int32_t ZoneFact(std::int32_t Z) const { return RoundFact() + 1 + Z; } // follows from the doors

	/** The choice is the one the formula belongs to, or null for a goal. */
	void AddNeeds(const Expression& Formula, const Choice* C, bool bForTruth, bool bWantLow, std::vector<Push>& Needs) const;
	void AddItemNeeds(std::int32_t Item, bool bOnlyEffect, bool bWithOthers, std::vector<Push>& Needs, std::vector<Push>& ForTraps) const;
	void AddItemPushes(std::int32_t Item, Slope Way, std::vector<Push>& Result) const;
	void AddInputs(const Expression& Formula, const Choice& C, std::vector<std::int32_t>& Facts) const;
	void FindWays();
	void Describe(std::int32_t SettledFrom);
	bool IsSettled(const Expression& Formula, const Choice* C, std::int32_t From, bool bPrice) const;
	Points CostOf(const Choice& C, Points Price) const;
	/** Finds the members of a slice. Cut adds everything else about it. */
	Slice Collect(const Expression& Goal, bool bForRoute, std::vector<Push>& Needs) const;
	Slice Cut(const Expression& Goal, bool bForRoute) const;
	/** Whether what is true until LastRound may be over after it, and what matters then. */
	bool ChangesLater(const Expression& Goal, bool bForRoute, Slice& S) const;
	void FindHarmless(Slice& S, const std::vector<Push>& GoalNeeds) const;

	Bounds BoundsOf(const World& W, const Slice* S) const;
	Range RangeFor(const Bounds& B, const Choice* C, Symbol What) const;
	bool MayBeBought(const Bounds& B, std::int32_t Index) const;
	void Reach(Bounds& B, std::int32_t DoorIndex) const;
	void Widen(Bounds& B, const Choice& C) const;
	/** A cost that no route from W can beat, or infinity when there provably is none. */
	double LeastCost(const World& W, const Slice& S, const Expression& Goal) const;
	template <class TFree> bool Spread(Bounds& B, const Slice& S, const Expression& Goal, TFree&& IsFree, std::vector<std::int32_t>& Edge) const;
	std::vector<Must> FindMusts(const Slice& S, const Expression& Goal) const;
	bool CanBeMet(const Expression& Goal, const Bounds& B) const;

	bool IsMet(const Expression& Goal, const World& W) const;
	bool IsRepeatedTooOften(const World& W, std::int32_t Offer) const;
	template <class TVisit> void VisitChoice(const World& W, std::int32_t Index, TVisit&& Visit) const;
	std::int32_t NextRound(const World& W, const Slice& S) const;
	template <class TVisit> void VisitNext(const World& W, const Slice& S, TVisit&& Visit) const;
	World Repeat(std::vector<PlanStep>& Steps) const;
	void Search(const Expression& Goal, const Slice& S, const std::vector<Must>& Musts, double Eagerness, Route& Result) const;

	const Rules& R;
	PlannerSettings Settings;
	World First;
	std::int32_t NumItems, NumVariables, NumDoors, NumOffers;
	std::vector<std::vector<std::int32_t>> DoorsAt; // for each zone
	std::vector<std::vector<std::int32_t>> DoorsTo; // for each zone, those that can help to reach it
	std::vector<Choice> Choices;
	std::vector<About> Known;                       // for each choice
	std::vector<std::vector<std::int32_t>> Readers; // for each fact, the choices whose availability can depend on it
	std::vector<Range> Widest;                      // every value each fact can ever take
	std::vector<std::uint8_t> WidestReach;
	std::unique_ptr<Planner> LongMatch; // the same for the longest match. It never searches
};

struct MapFinding
{
	std::string Goal;
	bool bNever = false;         // it can never be reached. Otherwise it can, but Steps make it impossible
	Doubt Why = Doubt::None;     // when this is not certain. Without Steps nothing is known then
	std::vector<PlanStep> Steps;
};

/**
 * Checks that every zone and every offer can be reached, that no purchases can lock a zone away, and
 * both for every extra goal. An empty result means that all of it is proven.
 */
std::vector<MapFinding> CheckMap(const Rules& R, const PlannerSettings& Settings, const std::vector<std::string>& Goals, std::vector<std::string>& Problems);

/** The findings in words, with what was checked and what was not. */
std::string ToText(const Rules& R, const PlannerSettings& Settings, const std::vector<MapFinding>& Findings);

/** Such as "door_lab (750), round 5, box -> ray_gun (9500)". */
std::string ToText(const Rules& R, const std::vector<PlanStep>& Steps);
}
