#pragma once

#include "Core/TacticalMap.h"

namespace reuse::tacticalai
{
enum class Source : std::uint8_t { Sight, Glimpse, Sound, Hit, Told, Hint };

/** One piece of information about where an enemy was. */
struct Evidence
{
	EnemyId Enemy = NoId;
	Vec3 Position;
	Vec3 Velocity;
	double Time = Never;
	double Confidence = 1.0;
	double Error = 0.0; // how far off the position may be, in cm
	Source How = Source::Sight;
};

struct BeliefCell
{
	NodeId Node = NoId;
	float Mass = 0.0f;
};

/** What one agent thinks about one enemy. Nothing in here comes from the enemy itself, only from evidence. */
struct Belief
{
	EnemyId Enemy = NoId;
	Vec3 Position;              // the best guess
	Vec3 Velocity;              // when last seen moving
	double ObservedAt = Never;  // the time of the newest evidence, by whomever
	double SeenAt = Never;      // the last time this agent saw it
	double Confidence = 0.0;    // 0 to 1: the chance that the enemy is where the cells say
	double Uncertainty = 0.0;   // typical distance between the guess and the enemy, in cm
	Source How = Source::Sight;
	bool bVisible = false;
	std::vector<BeliefCell> Cells; // where it may be, adding up to 1
	double SpreadAt = Never;
	bool bUnchecked = false;       // the cells changed since the agent last compared them with what it sees
};

struct KnowledgeSettings
{
	double EnemySpeed = 450.0; // how fast possible positions spread along the ground, in cm/s
	double Memory = 40.0;      // seconds until confidence falls to about a third
	double Forget = 0.05;      // confidence at which a belief is dropped
	int MaxCells = 600;
	int MaxEnemies = 16;
};

/** Working memory shared by all agents. */
struct KnowledgeScratch
{
	MarkSet<std::int32_t> Index;
	std::vector<BeliefCell> Next;
};

class Knowledge
{
public:
	/** Uses new evidence. Precise evidence replaces the belief; vague evidence sharpens it. */
	void Observe(const Evidence& News, const TacticalMap& Map, const KnowledgeSettings& Settings, KnowledgeScratch& Scratch);
	/** Sight of the enemy ended; its possible positions spread from where it was last seen. */
	void LoseSight(EnemyId Enemy);
	/** Lets possible positions spread along walkable ground and confidence fade. */
	void Update(double Now, double Elapsed, const TacticalMap& Map, const KnowledgeSettings& Settings, KnowledgeScratch& Scratch);
	/**
	 * Removes places the agent looked at without finding the enemy. IsEmpty(node) says so for one place. When no
	 * likely place is left, the enemy has probably slipped away and confidence falls accordingly. Looking at the
	 * same places again before the enemy could have moved proves nothing new and is ignored.
	 */
	template <class Fn>
	void RuleOut(EnemyId Enemy, const TacticalMap& Map, Fn&& IsEmpty)
	{
		Belief* Known = Find(Enemy);
		if (!Known || Known->bVisible || !Known->bUnchecked)
		{
			return;
		}
		Known->bUnchecked = false;
		bool bChanged = false;
		for (BeliefCell& Cell : Known->Cells)
		{
			if (IsEmpty(Cell.Node))
			{
				Cell.Mass *= 0.1f; // not zero: a glance can miss someone
				bChanged = true;
			}
		}
		if (bChanged)
		{
			Renormalize(*Known, Map);
		}
	}
	bool Forget(EnemyId Enemy);

	const std::vector<Belief>& All() const { return Beliefs; }
	const Belief* Find(EnemyId Enemy) const;
	Belief* Find(EnemyId Enemy) { return const_cast<Belief*>(std::as_const(*this).Find(Enemy)); }

private:
	static void Renormalize(Belief& Known, const TacticalMap& Map);
	static void Spread(Belief& Known, double Age, const TacticalMap& Map, const KnowledgeSettings& Settings, KnowledgeScratch& Scratch);
	static void Estimate(Belief& Known, const TacticalMap& Map);

	std::vector<Belief> Beliefs;
};
}
