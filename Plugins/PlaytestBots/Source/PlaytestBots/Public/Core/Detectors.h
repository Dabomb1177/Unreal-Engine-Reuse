#pragma once

#include "Core/PlaytestTypes.h"

#include <map>
#include <unordered_map>

namespace reuse::playtestbots
{
/**
 * Decides whether a player is wedged. Suspicion alone proves nothing, so the watch asks for tests: walking and jumping in
 * every direction, then crouching. Only when all of them fail to move the player is the spot reported.
 */
class StuckWatch
{
public:
	/** Applied is the input held since the last call. bCrowded: others stand close enough to be in the way. True once, when proven. */
	bool Update(const Observation& Seen, const Action& Applied, double Step, bool bCrowded);
	/** Input has had no effect for a while; play Test() to find out. */
	bool IsSuspicious() const { return Effort >= 2; }
	Action Test() const;
	Vec3 Location() const { return Centre; }
	void Reset() { *this = {}; }

private:
	Vec3 Centre;
	bool bStarted = false;
	double Effort = 0;
	std::array<double, Sectors> Walked{}, Jumped{}, Crouched{};
};

/** Notices a player who left the level: falling with nothing below. */
class FallWatch
{
public:
	/** True once per fall. LastGround() is where it began. */
	bool Update(const Observation& Seen, double Step);
	Vec3 LastGround() const { return Ground; }
	/** Between the report and standing on something again. */
	bool IsLost() const { return bReported; }
	void Reset() { *this = {}; }

private:
	Vec3 Ground;
	bool bHasGround = false;
	bool bReported = false;
	double NothingBelow = 0;
};

/** Tells whether enemies care about the players at all. If they do not, silence about fights proves nothing. */
class AttentionWatch
{
public:
	/** Call for every living player and step. */
	void Update(int Bot, const Observation& Seen, double Step);
	/** The player died of something that may have been an enemy. */
	void Killed(int Bot);
	/** An enemy far from every player walked for so many seconds and centimetres, and came nearer to a player by Nearer. */
	void AddApproach(double Nearer, double Way, double Seconds);

	bool SawEnemies() const { return bAny; }
	/** Nobody was ever hurt, although enemies were in reach for a while; or enemies do not come after anybody. */
	bool AreAllIgnored() const;
	/** Players never hurt with enemies in reach for a while, although others were. */
	std::vector<int> Ignored() const;
	/** Players die, but their health never goes down: what is read as health is not. */
	bool IsHealthFrozen() const { return Deaths >= 3 && Losses == 0; }
	double SecondsInReach() const;

private:
	static constexpr double Enough = 10; // Seconds in reach of enemies without being hurt that are no luck.
	struct PerBot { double InReach = 0, Health = 0; int Harm = 0; };
	std::vector<PerBot> Bots;
	double Approached = 0, Walked = 0, Far = 0;
	int Losses = 0, Deaths = 0;
	bool bAny = false;
};

/** Enemies seen by any bot, followed over time to tell those still coming from those that gave up. */
class ThreatTracker
{
public:
	static constexpr double GatherRadius = 600; // An enemy this close (horizontally) has arrived.

	void See(const Threat& Seen, const Vec3& Player, double Time);
	/** Drops enemies not seen for a while. Call after all bots reported. */
	void EndStep(double Time, double Step, AttentionWatch& Attention);

	struct Surroundings
	{
		int Halted = 0;        // Hunting, came near the player, and not getting any further.
		bool bContact = false; // Something can hurt the player.
	};
	/** Enemies that halted before Since, or where others got stuck already, did not halt because of the player. */
	Surroundings Around(const Vec3& Player, double Time, double Since) const;

	/** Enemies that stopped somewhere along the way, each reported once. */
	struct Halt { Vec3 Position; double Seconds; };
	std::vector<Halt> TakeHalted(double Time, double MinSeconds);
	/** A living enemy's position when at most Few are left; for telling what blocks progress. */
	bool Straggler(int Few, Vec3& Where) const;

private:
	struct Track
	{
		Vec3 Position, Before, HaltedAt, Player; // Before: the position a step earlier.
		double HaltedSince = 0, LastSeen = -1, Travelled = 0, Reach = 0, LastNear = -1e9, FirstSeen = 0; // LastNear: when a player was last close.
		bool bHunting = false, bReported = false;
	};
	std::unordered_map<std::uint32_t, Track> Tracks;
	std::vector<Vec3> Snags;          // Where enemies got stuck before.
	std::vector<std::uint32_t> Order; // Ids in order of appearance, for results that do not depend on hashing.
};

/** Notices a spot where a player stands under pressure and nothing can hurt them. */
class SafeSpotWatch
{
public:
	/** True once per spot: MinEnemies at once stood by helplessly, over MinSeconds or more, and for as long on average. */
	bool Update(const Observation& Seen, const ThreatTracker& Threats, double Time, double Step, double MinSeconds, int MinEnemies);
	/** Enemies have halted around the player, so staying a little longer would settle it. */
	bool IsPromising() const { return Proof > 2 && Watched < 60 && !bReported; }
	Vec3 Location() const { return Centre; }

private:
	Vec3 Centre;
	double Since = 0;   // When the player came here.
	double Proof = 0;   // Seconds enemies spent near the player without getting at them, added up.
	double Watched = 0; // Seconds since the first of them.
	int Most = 0;       // Enemies halted at the same time.
	double Health = 1;
	bool bReported = false;
};

/** Notices that the game stopped progressing. The patience grows with the longest pause seen so far. */
class ProgressWatch
{
public:
	/** Progress is any number that grows as the game advances. bPlaying: somebody is alive and may act. True once per lock. */
	bool Update(double Progress, bool bPlaying, double Step, double MinSeconds);
	double Waiting() const { return Pause; }

private:
	double Last = -1;
	double Pause = 0;
	double Longest = 0;
	bool bReported = false;
};

/** Where and when players die, against how long they were under pressure there. */
class FightStats
{
public:
	/** Returns true when a healthy player just lost most of their health at once, with no enemy near enough to warn them (bWarned). */
	bool Update(int Bot, const Observation& Seen, int Stage, bool bUnderPressure, bool bWarned, double Step);
	/** The bot was moved or fell out of the level: its next loss of health says nothing about fights. */
	void Forget(int Bot);
	struct Outlier { Vec3 Where; int Stage; int Deaths; double Expected; double Chance; };
	/** Zones deadlier than the rest of the level by more than luck explains. */
	std::vector<Outlier> DeadlyZones() const;
	/** Stages deadlier than both neighbours. */
	std::vector<Outlier> DeadlyStages() const;
	int Deaths() const { return AllDeaths; }
	double Pressure() const { return AllSeconds; }

private:
	static constexpr double ZoneSize = 1000;
	struct Tally { double Seconds = 0; int Deaths = 0; Vec3 Sum; };
	struct PerBot
	{
		Vec3 Position;
		std::array<double, 16> Health{}; // The last steps, used as a ring.
		int Samples = 0;
		double SincePressure = 1e9, WarnedFor = 0;
		bool bWasAlive = false;
	};
	std::vector<PerBot> Bots;
	std::map<std::uint64_t, Tally> Zones; // Ordered, as adding fractions up in another order gives another sum.
	std::vector<Tally> Stages;
	int AllDeaths = 0;
	double AllSeconds = 0;
};

/** Frame times by place. Needs several separate visits before it blames a place. */
class FrameStats
{
public:
	void Add(const Vec3& Where, double Milliseconds, double Time);
	struct Slow { Vec3 Where; double Milliseconds; int Visits; int Frozen; }; // Frozen: visits with a freeze.
	std::vector<Slow> SlowZones(double BudgetMs) const;
	/** Places where the game freezes time and again. First visits do not count: things are loaded then that stay loaded. */
	std::vector<Slow> HitchZones() const;
	/** Milliseconds that the given share (0 to 1) of all frames stays below. */
	double Quantile(double Share) const { return All.Quantile(Share); }
	std::uint64_t Frames() const { return All.Total; }
	struct ZoneTime { std::int64_t Zone; double Milliseconds; };
	/** Typical frame time of every well-measured zone, for comparing builds. Sorted by zone. */
	std::vector<ZoneTime> ZoneTimes() const;
	static Vec3 ZoneCentre(std::int64_t Key);

private:
	struct Histogram
	{
		std::array<std::uint32_t, 100> Buckets{};
		std::uint64_t Total = 0;
		void Add(double Milliseconds);
		double Quantile(double Share) const;
	};
	struct Zone { Histogram Times; double LastTime = -1e9, Worst = 0; std::uint64_t LaterFrames = 0; int Visits = 0, Frozen = 0; bool bFrozenNow = false; };
	Histogram All;
	std::uint64_t AllLaterFrames = 0; // Of second and later visits.
	int AllFrozen = 0;
	std::unordered_map<std::int64_t, Zone> Zones;
};

/** Tells a leak from warm-up, level loading and garbage collection: only steady growth to the end counts. */
class MemoryWatch
{
public:
	void Add(double Megabytes, double Time);
	/** Growth in megabytes per hour, or 0 when memory does not steadily grow. Says nothing about runs under ten minutes. */
	double LeakPerHour(double MinMegabytes = 50) const;

private:
	struct Point { double Time, Megabytes; };
	std::vector<Point> Points; // Thinned out by half whenever full, so any length of run fits.
	double Interval = 0;
	Point Low{0, 0};           // Lowest value of the current interval: collectors free memory in steps.
	bool bHasLow = false;
};
}
