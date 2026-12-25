#pragma once

#include "Core/BotBrain.h"
#include "Core/Detectors.h"
#include "Core/History.h"
#include "Core/Recording.h"

#include <memory>

namespace reuse::playtestbots
{
struct SessionConfig
{
	MapConfig Map;
	std::uint64_t Seed = 1;
	double StepSeconds = 0.1;
	double FrameBudgetMs = 33.4;
	double SafeSpotSeconds = 10;
	int SafeSpotEnemies = 2;
	double EnemyStuckSeconds = 20;
	double SoftLockSeconds = 180;
	int TrapMaxCells = 400; // A larger area without a way back is taken for a part of the level.
};

/** What the game should do for one bot until the next step. */
struct Command
{
	Action Input;
	bool bRelocate = false; // Put the bot at RelocateTo first: it cannot get out by itself, or a replay starts there.
	Vec3 RelocateTo;
};

/**
 * One run: several bots exploring and playing one level, watched by all detectors. The game calls, at a fixed rate,
 * BeginStep, then Step for every bot, then EndStep. Equal seeds and equal observations give equal commands.
 */
class Session
{
public:
	explicit Session(const SessionConfig& InConfig);

	/** Returns the bot's number, counting from 0. */
	int AddBot(const PlayerModel& Model);
	/** A place players are meant to get to. */
	void AddGoal(const Vec3& Where, std::string Name);

	/** Progress is any number that grows as the game advances, negative if there is none. Stage is a round or level number. */
	void BeginStep(double Progress = -1, int Stage = 0);
	Command Step(int Bot, const Observation& Seen);
	void EndStep();

	void AddFrame(const Vec3& Where, double Milliseconds) { Frames.Add(Where, Milliseconds, Time()); }
	/** Something the game cannot tell the bots, like their health. Kept once per id. */
	void AddBlindSpot(std::string Id, std::string Detail);
	void AddMemory(double Megabytes) { Memory.Add(Megabytes, Time()); }

	/** Ends playing, judges what needs the whole run, and starts replaying. From here on Step plays recordings to shorten them. */
	void Finish();
	bool IsReducing() const { return bFinished && Unfinished > 0; }

	/** Everything known so far. Can be written to disk regularly, so that a crash leaves a record behind. */
	RunRecord Record() const;
	/** The same with a crash finding added: what to keep on disk while the game runs. */
	RunRecord RecordForCrash() const;

	double Time() const { return double(Steps) * Config.StepSeconds; }
	const std::vector<Finding>& Findings() const { return Found; }
	const ExplorationMap& Map() const { return Known; }
	const FightStats& Fights() const { return Fight; }
	const Tape& Recording(int Bot) const { return Bots[std::size_t(Bot)]->Played; }
	int BotCount() const { return int(Bots.size()); }

private:
	struct PerBot
	{
		PerBot(const PlayerModel& Model, std::uint64_t Seed) : Brain(Model, Seed) {}

		BotBrain Brain;
		StuckWatch Stuck;
		FallWatch Fall;
		SafeSpotWatch Safe;
		Tape Played;
		Action Applied;
		Vec3 Position, Spawn;
		int Cell = -1, Home = -1;
		double CellSince = 0;
		int SinceLook = 0;
		bool bAlive = false, bHasSpawn = false;
		bool bMoved = false;  // It was to be put back at Spawn in the last step.
		double AskedAt = 0;   // When that was.
		bool bAway = false;
		std::vector<Reproduction> Entry; // How it got to where it may be trapped or safe.
		Vec3 EntryPosition;

		int Job = -1;
	};
	/** A finding whose recording is being shortened. */
	struct Job
	{
		Job(std::size_t InFinding, const Vec3& InWhere, Reducer InSearch) : FindingIndex(InFinding), Where(InWhere), Search(std::move(InSearch)) {}

		std::size_t FindingIndex;
		Vec3 Where;
		Reducer Search;
		enum class Phase { Place, Settle, Play, Judge } Now = Phase::Place;
		int Waited = 0;
		std::size_t Part = 0;
		std::uint32_t PartStep = 0;
		Vec3 Ended;
		FallWatch Fall;
		StuckWatch Stuck;
		Action Applied;
	};

	void Report(Problem Kind, const Vec3& Where, std::string Detail, std::vector<Reproduction> Starts = {}, const Vec3& Target = {});
	Command Rescue(PerBot& Bot);
	void Enter(PerBot& Bot);
	void UpdatePlace(PerBot& Bot, const Observation& Seen);
	Command Replay(PerBot& Bot, const Observation& Seen);
	/** True when judged, with the verdict in bShown. */
	bool Judge(Job& Work, const Observation& Seen, bool& bShown, Action& Input);
	void StoreResult(const Job& Work);
	std::vector<BlindSpot> FindBlindSpots() const;
	bool HasSeenLittle() const { return Known.VisitedCells() < 25; }

	SessionConfig Config;
	ExplorationMap Known;
	std::vector<std::unique_ptr<PerBot>> Bots;
	std::vector<std::string> GoalNames;
	std::vector<Vec3> Claims, Tests; // Of the other bots, while one decides.
	ThreatTracker Threats;
	AttentionWatch Attention;
	FightStats Fight;
	FrameStats Frames;
	MemoryWatch Memory;
	ProgressWatch Progress;
	std::vector<Finding> Found;
	std::vector<Job> Jobs;
	std::size_t NextJob = 0;
	int Unfinished = 0;
	std::vector<BlindSpot> Blind;
	double PlayedSeconds = 0; // Of all bots together, alive and free to move.
	bool bProgress = false;   // The game says how far it is.
	int Refused = 0; // Times a bot was not where it was to be put.
	std::uint64_t Steps = 0, PlayedSteps = 0;
	double ProgressNow = -1;
	int StageNow = 0;
	double CoveredAt = -1;
	bool bAnyPlaying = false;
	bool bFinished = false;
};
}
