#pragma once

#include "Core/TacticalPlanner.h"
#include "Core/TacticalTypes.h"

#include <string>
#include <string_view>

namespace reuse::tacticalai
{
/** What agents reason about. Facts from FirstCustomFact on belong to the game. */
enum class Fact : std::uint8_t
{
	TargetKnown,   // believed to be somewhere in particular
	TargetRecent,  // seen, heard or reported in the last few seconds
	TargetVisible,
	InRange,
	Close,         // in view and well within the best range of a gun
	InMelee,
	InCover,       // at a place that protects from the target and from which it can be shot
	OnFlank,
	Loaded,
	ToppedUp,      // has most of a magazine
	HasReserve,
	HasGun,
	HasMelee,
	HasThrowable,  // has one, and the target is at a suitable distance
	Safe,          // out of sight of every known enemy
	AllyDown,
	AtAlly,
	AtPost,
	WithSquad,
	// Goals that are never simply true: agents work on them for as long as they matter.
	TargetDown,
	TargetPinned,
	AreaSearched,
	AllyHelped,
	PostHeld,
	Recovered,
	Count
};
inline constexpr int FirstCustomFact = 32;

/** Inputs from 0 to 1 that weigh goals and costs. */
enum class Axis : std::uint8_t
{
	Health, Ammo, Morale, Suppression,
	Danger,        // low health, fire received, broken morale, or an order to retreat
	Confidence,    // in the position of the target
	Recency,       // 1 when just observed, 0 after 10 s
	TargetDistance, // 1 at 40 m
	TargetVisible,
	Engaged,       // the target is in view and at fighting distance
	Exposed,       // in view of a known enemy
	Allies,        // 1 with three or more nearby
	Outnumbered,
	AllyDown,
	Strayed,       // distance from the leader
	Camping,       // how much the target tends to stay put
	Rushing,       // how much the target tends to charge
	SuppressRole, FlankRole,
	RushRole,      // from the moment that was agreed on
	RescueRole,
	PostRole,      // told to wait in position
	Count
};

enum class Role : std::uint8_t { None, Suppress, Flank, Hold, Rush, Retreat, Rescue, Overwatch, Count };
enum class Verb : std::uint8_t { None, Fire, Suppress, Reload, Throw, Melee, Revive, Custom };
/** Where an action takes place. */
enum class Spot : std::uint8_t { Here, Cover, Attack, Flank, Melee, Search, Retreat, Ally, Leader, Post };

struct Term
{
	Axis Input = Axis::Health;
	double Weight = 0.0;
};

struct ActionDef
{
	std::string Name;
	Condition Needs;
	Condition Gives;
	double Cost = 1.0;
	std::vector<Term> Terms;  // the cost is multiplied by 1 plus each weight times its input
	Spot Where = Spot::Here;
	Verb Do = Verb::None;
	double Duration = 0.0;    // above zero: done after this many seconds
	double Timeout = 12.0;    // counts as failed after this many seconds
	double RetryAfter = 3.0;  // seconds before a failed action is considered again
};

/** Maps an input to 0..1: From gives Floor, To gives 1. */
struct Consideration
{
	Axis Input = Axis::Health;
	double From = 0.0;
	double To = 1.0;
	double Floor = 0.0;

	double Evaluate(double Value) const;
};

struct GoalDef
{
	std::string Name;
	Condition Wants;
	double Weight = 0.5;
	std::vector<Consideration> Inputs; // multiplied together
	std::vector<Term> Terms;           // then multiplied by 1 plus each weight times its input
	double Rest = 0.0;                 // seconds during which a completed goal matters less

	double Utility(const std::array<double, std::size_t(Axis::Count)>& Axes) const;
};

/** Everything an agent can do and want. */
struct Domain
{
	std::vector<ActionDef> Actions;
	std::vector<GoalDef> Goals;

	static Domain Standard();
	/** Goals no action can reach, needs nothing can satisfy, duplicate names and unusable numbers. */
	std::vector<std::string> Problems() const;
	int FindAction(std::string_view Name) const;
	int FindGoal(std::string_view Name) const;
};

struct Archetype
{
	std::string Name = "Soldier";
	Domain Rules = Domain::Standard();
	bool bHasGun = true;
	bool bHasMelee = false;
	double SightRange = 4000.0;
	double FieldOfView = 130.0;  // degrees, side to side
	double ReactionTime = 0.35;  // seconds to notice someone in plain view up close; much longer at the edges
	double Hearing = 1.0;        // multiplies how far sounds carry
	double MinRange = 300.0;
	double BestRange = 1200.0;
	double MaxRange = 3000.0;
	double MeleeRange = 180.0;
	double RunSpeed = 450.0;     // used to time attacks; does not move anyone
	double Bravery = 0.6;        // 0 breaks at the first loss, 1 never does
	double Leadership = 0.5;     // the living member with the most leads
	double VoiceRange = 2500.0;
	double VoiceDelay = 0.8;     // seconds it takes to say something
	bool bRadio = false;         // heard by the squad at any distance
	double HintEvery = 0.0;      // above zero: is told roughly where the closest enemy is, every so many seconds
	double HintError = 600.0;    // how rough, in cm
	std::array<double, std::size_t(Role::Count)> RoleFit{1.0, 1.0, 0.8, 1.0, 0.5, 1.0, 1.0, 0.8}; // 0 means never

	static Archetype Soldier();
	static Archetype Brute();
	static Archetype Stalker();
};

const char* NameOf(Fact Value);
const char* NameOf(Axis Value);
const char* NameOf(Role Value);
const char* NameOf(Verb Value);
}
