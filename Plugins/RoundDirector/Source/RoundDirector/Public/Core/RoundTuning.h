#pragma once

#include <cstdint>
#include <string>
#include <vector>

/** Everything a designer can change, and the difficulty curves computed from it. */
namespace reuse::rounddirector
{
inline constexpr int MaxPlayers = 16;
inline constexpr int MaxArchetypes = 64;
/** Rounds past this one play like this one. */
inline constexpr int MaxRound = 1000000;
/** A 32-bit float counts every whole number up to here, so one point of damage still registers. */
inline constexpr double ExactFloatHealth = 16777216.0;

struct Vec3
{
	double X = 0, Y = 0, Z = 0;
};

/** (Start + PerRound * (Round - 1)) * Growth^(rounds after GrowthFrom), held at Limit, then scaled by players. */
struct GrowthCurve
{
	double Start = 1;
	double PerRound = 0;
	int GrowthFrom = 1;
	double Growth = 1;
	/** Highest value for a rising curve, lowest for a falling one, with one player. */
	double Limit = 1;
	/** 0.5 adds half the one-player value for each player after the first. */
	double PerExtraPlayer = 0;
};

struct Archetype
{
	std::string Name;
	/** Price in points. A round's budget is in points. */
	int Cost = 1;
	int UnlockRound = 1;
	/** Share of purchases, relative to the other archetypes. */
	double Weight = 1;
	/** Most alive at once. 0 is no limit. */
	int MaxAlive = 0;
	/** Most bought in one round. 0 is no limit. */
	int MaxPerRound = 0;
	double CooldownSeconds = 0;
	double HealthScale = 1;
	double SpeedScale = 1;
	/** Standing still is normal for this enemy, so it is never treated as stuck. */
	bool bStandsStill = false;
	/** Killing it always gives a drop. */
	bool bGuaranteedDrop = false;
};

/** The share of enemies that are at least this fast grows from 0 to MaxShare between two rounds. */
struct SpeedTier
{
	double Speed = 120;
	int FirstRound = 1;
	int FullRound = 1;
	double MaxShare = 1;
};

struct SpecialRound
{
	std::string Name;
	int FirstRound = 5;
	/** Rounds between two of these, drawn evenly from MinGap to MaxGap. */
	int MinGap = 4;
	int MaxGap = 6;
	double CountScale = 1;
	double HealthScale = 1;
	double SpeedScale = 1;
	/** Archetypes bought in this round, unlocked or not. Empty is the usual mix. */
	std::vector<int> Archetypes;
	/** Added on top of the budget. -1 is none. */
	int BossArchetype = -1;
	int BossCount = 1;
	double BossPerExtraPlayer = 0;
};

struct DropKind
{
	std::string Name;
	/** How many times it appears in each shuffled bag of drops. */
	int Tickets = 1;
	int UnlockRound = 1;
	/** 0 is no limit. */
	int MaxPerRound = 0;
};

struct DropTuning
{
	/** Long-run average. Droughts and streaks are much rarer than with independent rolls. */
	double ChancePerKill = 0.03;
	int MaxPerRound = 4;
	double MinSecondsBetween = 5;
	std::vector<DropKind> Kinds;
};

struct FlowTuning
{
	double WarmupSeconds = 10;
	double IntermissionSeconds = 12;
	/** Nobody standing for this long during a round ends the match. */
	double GameOverDelay = 3;
	/** The same when a round should start, or while somebody who has just arrived has not stood yet. */
	double NobodyReadySeconds = 60;
	/** Nobody connected for this long ends the match. */
	double AbandonSeconds = 60;
	/** 0 waits for a restart by the game. */
	double AutoRestartSeconds = 0;
	/** The match is won after this round. 0 is endless. */
	int FinalRound = 0;
};

/** Pacing only ever slows spawning. It never changes how many enemies come or how strong they are. */
struct PacingTuning
{
	bool bEnabled = true;
	/** Harm added by losing a full health bar. */
	double HarmPerHealthBar = 1.5;
	double HarmPerTeammateDown = 0.2;
	double PressurePerNearMiss = 0.12;
	double PressurePerCloseKill = 0.05;
	double CloseRadius = 400;
	/** This many enemies inside CloseRadius is full pressure. */
	int CloseEnemiesForFullPressure = 6;
	double EmptyAmmoPressure = 0.4;
	/** The most intensity pressure can cause without harm. Kept below PeakAt, so kiting never earns relief. */
	double PressureCeiling = 0.5;
	/** Time for harm and pressure to halve with nobody close. */
	double HalfLifeSeconds = 7;
	double PeakAt = 0.7;
	double CalmAt = 0.35;
	double PeakSeconds = 4;
	double MinReliefSeconds = 8;
	double MaxReliefSeconds = 25;
	/** At least this long between two reliefs. */
	double MinBuildSeconds = 25;
	double RampSeconds = 10;
	/** Spawn speed and share of the crowd allowed during relief. */
	double ReliefRate = 0.25;
	double ReliefCrowd = 0.5;
};

struct SpawnTuning
{
	/** Never closer than this to a player on the same floor, in a straight line. */
	double MinDistance = 700;
	double FloorHeight = 250;
	/** Path length that scores best. */
	double IdealMin = 1500;
	double IdealMax = 3500;
	double MaxDistance = 7000;
	double ViewHalfAngleDegrees = 60;
	double ViewDistance = 10000;
	/** A point found in view is not considered again for this long. */
	double JustSeenSeconds = 1;
	double ReuseSeconds = 1.5;
	double RecentSeconds = 12;
	double CrowdRadius = 300;
	double DistanceWeight = 1;
	double RecentWeight = 0.6;
	double CrowdWeight = 0.5;
	double AheadWeight = 0.35;
	double RandomWeight = 0.3;
	/** After this long without a hidden point, points in view but at least VisibleMinDistance away are used. After
	    twice as long, any point in view. */
	double VisibleAfterSeconds = 15;
	double VisibleMinDistance = 2000;
	double PathCacheSeconds = 4;
	double PathCacheDistance = 300;
	/** Shared evenly between the players, at least one each. */
	int PathQueriesPerTick = 16;
};

/** Finds enemies that will never be fought and gives them back to the round. */
struct WatchTuning
{
	double StuckSeconds = 15;
	double StuckRadius = 120;
	/** Without contact or progress towards a player for this long, an enemy is replaced. */
	double UnengagedSeconds = 60;
	double ContactRadius = 1000;
	/** An enemy a player can see, or touch, gets this many times longer. */
	double SeenPatience = 3;
	/** Enemies replaced in one round, per enemy bought, before the rest are written off. */
	double ReplacementsPerEnemy = 2;
	double SpawnConfirmSeconds = 10;
	int SpawnFailuresBeforeSkip = 8;
	/** With nothing alive and no usable spawn point for this long, the rest of the round is let go. */
	double StarveSeconds = 45;
	/** Share of a round that may be let go, one enemy at least. Beyond it the round does not count and is played again. 1 always counts. */
	double FreeShare = 0.1;
};

struct Tuning
{
	Tuning();

	/** Points to spend. */
	GrowthCurve Budget{6, 2.5, 1, 1, 300, 0.5};
	GrowthCurve Concurrent{16, 1, 1, 1, 28, 0.25};
	GrowthCurve Health{150, 100, 10, 1.02, 2000000, 0};
	/** Seconds between spawns, for the whole team. */
	GrowthCurve SpawnInterval{2, 0, 1, 0.95, 0.1, -0.1};
	/** Never more alive at once, whatever the curves say. */
	int MaxConcurrent = 64;
	double HealthLimit = ExactFloatHealth;
	std::vector<SpeedTier> Speeds;
	std::vector<Archetype> Archetypes;
	std::vector<SpecialRound> Specials;
	/** Normal rounds guaranteed between two special rounds of any kind. */
	int MinRoundsBetweenSpecials = 1;
	/** Zones that start closed. Any other zone starts open. */
	std::vector<std::uint64_t> ClosedZones;
	DropTuning Drops;
	FlowTuning Flow;
	PacingTuning Pacing;
	SpawnTuning Spawning;
	WatchTuning Watch;
};

/** Repairs anything that could break a match and says what it changed. */
std::vector<std::string> Sanitize(Tuning& Values);

double EvaluateRising(const GrowthCurve& Curve, int Round, int Players);
double EvaluateFalling(const GrowthCurve& Curve, int Round, int Players);

/** Special is an index into Specials, or -1. */
int BudgetFor(const Tuning& Values, int Round, int Players, int Special);
int ConcurrentFor(const Tuning& Values, int Round, int Players);
double HealthFor(const Tuning& Values, int Round, int Players, int Special, int ArchetypeIndex);
double SpawnIntervalFor(const Tuning& Values, int Round, int Players);
/** Quantile 0 to 1 picks one enemy out of the round's speed mix. A higher round is never slower. */
double SpeedFor(const Tuning& Values, int Round, double Quantile);

/** Finite and not absurdly large. */
bool IsUsable(const Vec3& V);
double Distance(const Vec3& A, const Vec3& B);
}
