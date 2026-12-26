#include "Core/TacticalDomain.h"

#include <algorithm>

namespace reuse::tacticalai
{
namespace
{
Condition Facts(std::initializer_list<Fact> True, std::initializer_list<Fact> False = {})
{
	Condition Result;
	for (const Fact Each : True)
	{
		Result.With(int(Each));
	}
	for (const Fact Each : False)
	{
		Result.With(int(Each), false);
	}
	return Result;
}
}

double Consideration::Evaluate(double Value) const
{
	const double Size = To - From;
	const double Share = std::fabs(Size) > 1.0e-9 ? Bound01((Value - From) / Size) : (Value >= To ? 1.0 : 0.0);
	const double Low = Bound01(Floor);
	return Low + (1.0 - Low) * Share;
}

double GoalDef::Utility(const std::array<double, std::size_t(Axis::Count)>& Axes) const
{
	double Product = 1.0;
	for (const Consideration& Each : Inputs)
	{
		Product *= Each.Evaluate(Axes[std::size_t(Each.Input)]);
	}
	if (Inputs.size() > 1)
	{
		// Without this, goals with more considerations would score lower simply for having more factors.
		Product += (1.0 - Product) * (1.0 - 1.0 / double(Inputs.size())) * Product;
	}
	double Factor = 1.0;
	for (const Term& Each : Terms)
	{
		Factor += Each.Weight * Axes[std::size_t(Each.Input)];
	}
	return Bound(Weight * Product * std::max(0.0, Factor), 0.0, 10.0);
}

Domain Domain::Standard()
{
	using enum Fact;
	Domain D;
	D.Actions = {
		{"FireFromCover", Facts({HasGun, Loaded, TargetRecent, InRange, InCover}), Facts({TargetDown}), 1.0, {{Axis::FlankRole, 1.5}}, Spot::Here, Verb::Fire, 0.0, 15.0, 2.0},
		{"FireFromFlank", Facts({HasGun, Loaded, TargetRecent, OnFlank}), Facts({TargetDown}), 0.6, {}, Spot::Here, Verb::Fire, 0.0, 10.0, 3.0},
		{"FireInOpen", Facts({HasGun, Loaded, TargetVisible, InRange}), Facts({TargetDown}), 3.0,
			{{Axis::Engaged, -0.5}, {Axis::Danger, 1.0}, {Axis::RushRole, -0.3}}, Spot::Here, Verb::Fire, 0.0, 8.0, 1.0},
		{"TakeCover", Facts({HasGun, TargetKnown}), Facts({InCover, InRange}), 0.8,
			{{Axis::TargetDistance, 1.0}, {Axis::RushRole, 0.6}}, Spot::Cover, Verb::None, 0.0, 12.0, 3.0},
		{"Approach", Facts({HasGun, TargetKnown}), Facts({TargetRecent, TargetVisible, InRange}), 1.5,
			{{Axis::Danger, 1.0}, {Axis::RushRole, -0.6}, {Axis::PostRole, 0.5}}, Spot::Attack, Verb::None, 0.0, 12.0, 3.0},
		{"CloseIn", Facts({HasGun, TargetKnown}), Facts({TargetRecent, TargetVisible, InRange, Close}), 1.5, {{Axis::Danger, 1.0}}, Spot::Attack, Verb::None, 0.0, 12.0, 4.0},
		{"Flank", Facts({TargetKnown}), Facts({TargetRecent, OnFlank}), 4.0,
			{{Axis::FlankRole, -0.8}, {Axis::Camping, -0.25}, {Axis::Danger, 0.5}, {Axis::PostRole, 1.0}}, Spot::Flank, Verb::None, 0.0, 25.0, 6.0},
		{"Reload", Facts({HasGun, HasReserve, InCover}), Facts({Loaded, ToppedUp}), 0.5, {}, Spot::Here, Verb::Reload, 0.0, 6.0, 0.5},
		{"ReloadInOpen", Facts({HasGun, HasReserve}), Facts({Loaded, ToppedUp}), 1.2, {{Axis::Exposed, 1.5}}, Spot::Here, Verb::Reload, 0.0, 6.0, 0.5},
		{"SuppressTarget", Facts({HasGun, Loaded, TargetKnown, InCover}), Facts({TargetPinned}), 1.0, {}, Spot::Here, Verb::Suppress, 0.0, 15.0, 2.0},
		{"SuppressInOpen", Facts({HasGun, Loaded, TargetVisible, InRange}), Facts({TargetPinned}), 2.5, {}, Spot::Here, Verb::Suppress, 0.0, 8.0, 2.0},
		{"Throw", Facts({HasThrowable, TargetRecent}), Facts({TargetPinned}), 1.6, {{Axis::Camping, -0.7}}, Spot::Here, Verb::Throw, 0.0, 4.0, 8.0},
		{"Charge", Facts({HasMelee, TargetKnown}), Facts({InMelee}), 1.5, {{Axis::TargetDistance, 2.0}}, Spot::Melee, Verb::None, 0.0, 20.0, 2.0},
		{"Strike", Facts({HasMelee, InMelee}), Facts({TargetDown}), 0.4, {}, Spot::Here, Verb::Melee, 0.0, 4.0, 0.3},
		{"StrikeFromFlank", Facts({HasMelee, OnFlank}), Facts({InMelee}), 0.3, {}, Spot::Melee, Verb::None, 0.0, 10.0, 2.0},
		{"Search", Facts({}), Facts({AreaSearched}), 1.0, {}, Spot::Search, Verb::None, 0.0, 20.0, 2.0},
		{"FallBack", Facts({}), Facts({Safe}), 1.0, {}, Spot::Retreat, Verb::None, 0.0, 15.0, 3.0},
		{"Recover", Facts({Safe}), Facts({Recovered}), 1.0, {}, Spot::Here, Verb::None, 4.0, 10.0, 0.0},
		{"ReachAlly", Facts({AllyDown}), Facts({AtAlly}), 1.0, {}, Spot::Ally, Verb::None, 0.0, 20.0, 5.0},
		{"Revive", Facts({AllyDown, AtAlly}), Facts({AllyHelped}), 1.0, {}, Spot::Here, Verb::Revive, 0.0, 10.0, 5.0},
		{"Regroup", Facts({}), Facts({WithSquad}), 1.0, {}, Spot::Leader, Verb::None, 0.0, 20.0, 4.0},
		{"TakePost", Facts({TargetKnown}), Facts({AtPost}), 1.0, {}, Spot::Post, Verb::None, 0.0, 15.0, 3.0},
		{"StandWatch", Facts({AtPost}), Facts({PostHeld}), 1.0, {}, Spot::Here, Verb::None, 0.0, 30.0, 0.0},
	};
	D.Goals = {
		{"Eliminate", Facts({TargetDown}), 0.65,
			{{Axis::Confidence, 0.2, 0.6, 0.0}, {Axis::Recency, 0.0, 0.6, 0.3}, {Axis::Health, 0.0, 0.35, 0.5}}, {{Axis::FlankRole, 0.3}}, 0.0},
		{"CloseIn", Facts({Close}), 1.0, {{Axis::RushRole, 0.0, 1.0, 0.0}, {Axis::Confidence, 0.2, 0.5, 0.0}}, {}, 0.0},
		{"Suppress", Facts({TargetPinned}), 0.85,
			{{Axis::SuppressRole, 0.0, 1.0, 0.0}, {Axis::Confidence, 0.2, 0.5, 0.0}, {Axis::Recency, 0.0, 0.5, 0.2}}, {}, 0.0},
		{"HoldPost", Facts({PostHeld}), 0.8, {{Axis::PostRole, 0.0, 1.0, 0.0}, {Axis::Confidence, 0.1, 0.3, 0.0}, {Axis::Engaged, 1.0, 0.0, 0.4}}, {}, 0.0},
		{"Survive", Facts({Recovered}), 1.0, {{Axis::Danger, 0.45, 0.85, 0.0}}, {}, 6.0},
		{"Search", Facts({AreaSearched}), 0.45, {{Axis::Confidence, 0.05, 0.2, 0.0}, {Axis::Recency, 0.65, 0.2, 0.0}}, {}, 0.0},
		{"Rescue", Facts({AllyHelped}), 0.95, {{Axis::AllyDown, 0.0, 1.0, 0.0}, {Axis::RescueRole, 0.0, 1.0, 0.35}}, {}, 5.0},
		{"Rearm", Facts({ToppedUp}), 0.8, {{Axis::Ammo, 0.6, 0.1, 0.0}, {Axis::TargetVisible, 1.0, 0.0, 0.45}}, {}, 0.0},
		{"Regroup", Facts({WithSquad}), 0.35, {{Axis::Strayed, 0.0, 0.6, 0.0}, {Axis::Recency, 0.5, 0.0, 0.0}}, {}, 0.0},
	};
	return D;
}

std::vector<std::string> Domain::Problems() const
{
	std::vector<std::string> Found;
	FactSet MadeTrue = 0;
	FactSet MadeFalse = 0;
	for (const ActionDef& Action : Actions)
	{
		MadeTrue |= Action.Gives.Mask & Action.Gives.Value;
		MadeFalse |= Action.Gives.Mask & ~Action.Gives.Value;
	}
	for (std::size_t I = 0; I < Actions.size(); ++I)
	{
		const ActionDef& Action = Actions[I];
		if (Action.Name.empty() || FindAction(Action.Name) != int(I))
		{
			Found.push_back("action \"" + Action.Name + "\" needs a name of its own");
		}
		if (!(Action.Cost > 0.0) || !std::isfinite(Action.Cost) || !(Action.Timeout > 0.0) || !(Action.Duration >= 0.0) || !(Action.RetryAfter >= 0.0))
		{
			Found.push_back("action \"" + Action.Name + "\" needs a cost and a timeout above zero, and no negative times");
		}
		if (!Action.Gives.Mask)
		{
			Found.push_back("action \"" + Action.Name + "\" changes nothing, so no plan will use it");
		}
	}
	for (std::size_t I = 0; I < Goals.size(); ++I)
	{
		const GoalDef& Goal = Goals[I];
		if (Goal.Name.empty() || FindGoal(Goal.Name) != int(I))
		{
			Found.push_back("goal \"" + Goal.Name + "\" needs a name of its own");
		}
		if (!Goal.Wants.Mask)
		{
			Found.push_back("goal \"" + Goal.Name + "\" wants nothing");
		}
		if ((Goal.Wants.Mask & Goal.Wants.Value & ~MadeTrue) || (Goal.Wants.Mask & ~Goal.Wants.Value & ~MadeFalse))
		{
			Found.push_back("goal \"" + Goal.Name + "\" wants something no action brings about");
		}
		if (!(Goal.Weight >= 0.0) || !std::isfinite(Goal.Weight))
		{
			Found.push_back("goal \"" + Goal.Name + "\" has an unusable weight");
		}
	}
	return Found;
}

int Domain::FindAction(std::string_view Name) const
{
	const auto It = std::find_if(Actions.begin(), Actions.end(), [&](const ActionDef& Each) { return Each.Name == Name; });
	return It == Actions.end() ? -1 : int(It - Actions.begin());
}

int Domain::FindGoal(std::string_view Name) const
{
	const auto It = std::find_if(Goals.begin(), Goals.end(), [&](const GoalDef& Each) { return Each.Name == Name; });
	return It == Goals.end() ? -1 : int(It - Goals.begin());
}

Archetype Archetype::Soldier() { return {}; }

Archetype Archetype::Brute()
{
	Archetype A;
	A.Name = "Brute";
	A.bHasGun = false;
	A.bHasMelee = true;
	A.ReactionTime = 0.6;
	A.MeleeRange = 250.0;
	A.RunSpeed = 380.0;
	A.Bravery = 1.0;
	A.HintEvery = 8.0;
	A.RoleFit = {1.0, 0.0, 0.2, 0.3, 1.0, 0.1, 0.0, 0.0};
	return A;
}

Archetype Archetype::Stalker()
{
	Archetype A;
	A.Name = "Stalker";
	A.bHasGun = false;
	A.bHasMelee = true;
	A.ReactionTime = 0.25;
	A.FieldOfView = 160.0;
	A.Hearing = 1.4;
	A.RunSpeed = 600.0;
	A.Bravery = 0.4;
	A.HintEvery = 8.0;
	A.RoleFit = {1.0, 0.0, 1.0, 0.2, 0.4, 1.0, 0.5, 0.0};
	const int Flank = A.Rules.FindAction("Flank");
	A.Rules.Actions[std::size_t(Flank)].Cost = 0.8; // comes from the side even when nobody tells it to
	return A;
}

const char* NameOf(Fact Value)
{
	constexpr const char* Names[] = {"TargetKnown", "TargetRecent", "TargetVisible", "InRange", "Close", "InMelee", "InCover", "OnFlank", "Loaded",
		"ToppedUp", "HasReserve", "HasGun", "HasMelee", "HasThrowable", "Safe", "AllyDown", "AtAlly", "AtPost", "WithSquad",
		"TargetDown", "TargetPinned", "AreaSearched", "AllyHelped", "PostHeld", "Recovered"};
	static_assert(std::size(Names) == std::size_t(Fact::Count));
	return Value < Fact::Count ? Names[std::size_t(Value)] : "Custom";
}

const char* NameOf(Axis Value)
{
	constexpr const char* Names[] = {"Health", "Ammo", "Morale", "Suppression", "Danger", "Confidence", "Recency", "TargetDistance", "TargetVisible",
		"Engaged", "Exposed", "Allies", "Outnumbered", "AllyDown", "Strayed", "Camping", "Rushing", "SuppressRole", "FlankRole", "RushRole",
		"RescueRole", "PostRole"};
	static_assert(std::size(Names) == std::size_t(Axis::Count));
	return Value < Axis::Count ? Names[std::size_t(Value)] : "?";
}

const char* NameOf(Role Value)
{
	constexpr const char* Names[] = {"None", "Suppress", "Flank", "Hold", "Rush", "Retreat", "Rescue", "Overwatch"};
	static_assert(std::size(Names) == std::size_t(Role::Count));
	return Value < Role::Count ? Names[std::size_t(Value)] : "?";
}

const char* NameOf(Verb Value)
{
	constexpr const char* Names[] = {"Move", "Fire", "Suppress", "Reload", "Throw", "Melee", "Revive", "Custom"};
	return Value <= Verb::Custom ? Names[std::size_t(Value)] : "?";
}
}
