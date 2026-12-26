#pragma once

#include "Core/TacticalDomain.h"

namespace reuse::tacticalai
{
/**
 * Gives each row a column of its own at the lowest total cost (Hungarian algorithm). Costs holds Rows x Columns
 * numbers row by row; Columns must be at least Rows. Unusable costs count as very high.
 */
std::vector<int> SolveAssignment(int Rows, int Columns, std::span<const double> Costs);

enum class AttackKind : std::uint8_t { Ranged, Melee };

struct TokenSettings
{
	int MaxRanged = 2;       // agents allowed to hit one enemy with guns at the same time; 0 means no limit
	int MaxMelee = 2;
	double Lease = 3.0;      // seconds a token is kept before others get a chance
	double Patience = 0.25;  // priority gained for each second of waiting, so that everybody gets a turn
};

/** Decides who may really attack an enemy, so that a player is never hit by everybody at once. */
class AttackTokens
{
public:
	explicit AttackTokens(const TokenSettings& InSettings = {}) : Settings(InSettings) {}

	/** Say again at least every second what an agent wants to attack; a request that is not repeated lapses. */
	void Request(AgentId Agent, EnemyId Enemy, AttackKind Kind, double Priority, double Now);
	void Release(AgentId Agent);
	/** Hands out what is free. */
	void Resolve(double Now);
	/** Whether the agent may hit this enemy now. */
	bool Holds(AgentId Agent, EnemyId Enemy, AttackKind Kind) const;
	int CountHeld(EnemyId Enemy, AttackKind Kind) const;
	const TokenSettings& GetSettings() const { return Settings; }

private:
	struct Entry
	{
		AgentId Agent;
		EnemyId Enemy;
		AttackKind Kind;
		double Priority;
		double AskedAt;
		double WaitingSince;
		double HeldUntil; // Never while waiting
	};
	int Limit(AttackKind Kind) const { return Kind == AttackKind::Ranged ? Settings.MaxRanged : Settings.MaxMelee; }

	TokenSettings Settings;
	std::vector<Entry> Entries;
};

enum class Tactic : std::uint8_t { None, Search, Assault, Push, Hold, Fallback, Count };
const char* NameOf(Tactic Value);

/** What the leader knows about a member. */
struct MemberView
{
	AgentId Agent = NoId;
	Vec3 Position;
	double Health = 1.0;
	double Morale = 1.0;
	bool bHasGun = true;
	bool bHasMelee = false;
	bool bDowned = false;
	bool bLeads = false;
	Role Current = Role::None;
	int CurrentSide = 0;
	const Archetype* Kind = nullptr;
};

/** What the leader believes about the fight. */
struct SquadView
{
	std::vector<MemberView> Members;
	bool bTargetKnown = false;
	Vec3 Target;
	double Confidence = 0.0;
	double TargetAge = Infinite; // seconds since the target was last observed
	double TargetStill = 0.0;    // seconds the target has been seen to stay about where it is
	double Shelter = 0.0;        // 0 to 1: how well the target is covered against the squad
	double Coming = 0.5;         // 0 to 1: whether enemies have been closing in lately
	double Patience = 1.0;       // 0 to 1: falls while waiting for enemies who do not show up
	double SinceGo = 0.0;        // seconds since the flankers of the present assault were let loose; 0 before that
	double Enemies = 1.0;        // how many there probably are, including some nobody has seen yet
	int Losses = 0;              // members lost so far
	double Camping = 0.0;        // habits of the target, -1 to 1
	double Rushing = 0.0;
	double Flanking = 0.0;
};

struct Assignment
{
	AgentId Agent = NoId;
	Role Task = Role::None;
	int Side = 0; // for flankers: 1 is the squad's left, -1 its right
};

struct SquadPlan
{
	Tactic Choice = Tactic::None;
	double Score = 0.0;
	std::array<double, std::size_t(Tactic::Count)> Scores{};
	std::vector<Assignment> Assignments;
};

/** Chooses how a squad fights and who does what. The current tactic and current roles are kept unless a change clearly pays. */
SquadPlan PlanSquad(const SquadView& View, Tactic Current, double CurrentAge);
}
