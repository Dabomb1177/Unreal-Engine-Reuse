#pragma once

#include "Core/Exploration.h"

namespace reuse::playtestbots
{
/** Who the bot plays like. Skill is what a player can do; the rest is what they like to do. All styles are 0 to 1. */
struct PlayerModel
{
	double ReactionSeconds = 0.4; // From an enemy appearing to doing something about it.
	double AimErrorDegrees = 5;   // Typical error once settled on a target.
	double Clumsiness = 0.2;      // How often it runs without thinking when hunted, 0 to 1.
	double Caution = 0.5;         // Runs early and keeps its distance.
	double Greed = 0.5;           // Goes for upgrades and pickups despite danger.
	double Teamwork = 0.5;        // Stays near others and helps them up.
	double Oddness = 0.15;        // Share of walls and corners it jumps at or crouches into.

	/** Skill 0 is a first-time player, 1 an expert. The seed varies the style. */
	static PlayerModel FromSkill(double Skill, std::uint64_t Seed);
	/** The same with every value usable. */
	PlayerModel Sanitized() const;
};

/** Decides what one bot does next. Everything it knows about the level comes from the shared map. */
class BotBrain
{
public:
	BotBrain(const PlayerModel& InModel, std::uint64_t InSeed);

	struct Context
	{
		ExplorationMap& Map;
		int Cell;                     // Where the bot stands; the last ground it touched while airborne.
		int Home;
		double Time;
		double Step;
		std::span<const Vec3> Claims; // Where the other bots are heading.
		std::span<const Vec3> Tests;  // Where other bots wait to see whether enemies can reach them: spare those enemies.
		bool bHoldStill;              // Stay and do not shoot: a safe spot is being tested.
	};
	Action Think(const Observation& Seen, const Context& Now);

	/** Forget the current plan, after being moved or after dying. */
	void Interrupt();
	/** Following the plan ended badly (fell out, got wedged): never go that way again. */
	void Blame(ExplorationMap& Map) const;

	const PlayerModel& Model() const { return Character; }
	/** Where the bot is heading, so others can go elsewhere. */
	Vec3 Claim() const { return Target; }
	Task CurrentTask() const { return Doing; }
	bool IsCamping() const { return Doing.Kind == TaskKind::Camp && TaskSince >= 0; }
	/** What the last search of the map found, and when that was. */
	const TaskResult& Outlook() const { return LastPlan; }
	double OutlookTime() const { return PlannedTime; }

private:
	struct Known { std::uint32_t Id; double Noticed, LastSeen; Vec3 Position; double Speed; };
	enum class Mood { Explore, Flee, Collect, Regroup };

	double Danger(const Observation& Seen, double Time);
	bool HasNoticed(std::uint32_t Id, double Time) const;
	void PlanExploring(const Observation& Seen, const Context& Now);
	void FollowPath(const Observation& Seen, const Context& Now, Action& Result);
	void DoTask(const Observation& Seen, const Context& Now, Action& Result);
	void Flee(const Observation& Seen, const Context& Now, const Interest* Wanted, double Desire, Action& Result);
	double FleeYaw(const Observation& Seen, const Context& Now, double WantedYaw, bool bWanted);
	void Aim(const Observation& Seen, const Context& Now, Action& Result);
	const Interest* BestInterest(const Observation& Seen, const Context& Now, double Fear, double& Desire) const;
	void Ignore(std::uint32_t Id, double Time, double Seconds);
	/** Moves on along the path when the bot has reached the next cell, or a later one. */
	void Advance(const Observation& Seen, const Context& Now);
	void DropPlan();

	PlayerModel Character;
	Rng Random;
	std::uint64_t Seed;
	std::vector<Known> Threats;

	Mood Feeling = Mood::Explore;
	Task Doing;
	std::vector<int> Path;
	std::size_t PathAt = 0;     // Index of the path cell the bot is heading for.
	double MoveSince = 0;       // When it started toward that cell.
	double TaskSince = -1;      // When it started the task at the end of the path.
	double PlanAt = 0;          // No replanning before this time.
	Vec3 Target;
	Vec3 LastPosition;
	double Blocked = 0;         // Seconds of moving without getting anywhere.

	std::uint32_t InterestId = 0;
	bool bHasInterest = false;
	double InterestUntil = 0;
	double UseSince = -1; // When it began to use what it wants, standing next to it.
	struct Avoided { std::uint32_t Id; double Until; };
	std::vector<Avoided> Ignored;

	double FleeUntil = 0, LastFleeYaw = 0, EscapeAt = 0;
	double RunSpeed = 0;        // The fastest it has been so far.
	std::vector<Vec3> Hunters;
	std::uint32_t AimTarget = 0;
	bool bAiming = false;
	double AimError = 0, AimErrorPitch = 0;
	TaskResult LastPlan;
	double PlannedTime = 0;
};
}
