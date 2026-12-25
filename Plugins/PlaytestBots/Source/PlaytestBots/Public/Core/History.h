#pragma once

#include "Core/PlaytestTypes.h"

#include <map>
#include <set>

namespace reuse::playtestbots
{
/** Something a run could not watch: that it reports nothing about it proves nothing. */
struct BlindSpot
{
	std::string Id;     // Like "no-enemies". May be accepted like a problem.
	std::string Detail; // What was missing, and what to do about it.
	bool operator==(const BlindSpot&) const = default;
};

/** What one run of the game measured and found. */
struct RunRecord
{
	std::string Map, Build;
	std::int64_t StartedAt = 0; // Unix time. Runs are ordered by it.
	std::uint64_t Seed = 0;
	int Bots = 0;
	double Seconds = 0;
	bool bFinished = false;     // False while running, and for ever if the game stopped first.
	bool bCovered = false;      // Every place that seemed reachable was tried.
	std::map<std::string, double> Metrics;
	std::map<std::int64_t, double> ZoneMs; // Typical frame time by zone, see FrameStats::ZoneCentre.
	std::vector<Finding> Findings;
	std::vector<BlindSpot> BlindSpots;
	std::string Sources; // Where the bots found the values of this game, like their health.
	std::string Process; // Computer and process that writes this run.
};

/** Several processes may play the same level at the same time. */
bool IsSameRun(const RunRecord& A, const RunRecord& B);
std::string WriteRun(const RunRecord& Run);
/** False when the text is not a run or is damaged. Never trusts sizes or numbers in it. */
bool ReadRun(std::string_view Text, RunRecord& Run);

/** One problem followed over many runs and builds. */
struct KnownProblem
{
	std::string Id;
	Finding Latest; // The most recent sighting, with the shortest confirmed reproduction seen so far.
	std::string FirstBuild, LastBuild;
	std::int64_t FirstSeen = 0, LastSeen = 0;
	int RunsSeen = 0, RunsTotal = 0; // In the latest build of its map.
	double Rank = 0;
	bool bAccepted = false; // Somebody listed the id as intended.
};

struct BuildChange
{
	std::string What;    // A problem id, a metric name or a place.
	std::string Detail;
	double Before = 0, After = 0;
	double Chance = 1;   // Of a difference like this if nothing had changed, after correcting for the number of comparisons.
	bool bWorse = false;
};

/** Puts runs together: the same problem gets one id, whatever run, bot or build it was found in. */
class History
{
public:
	/** Runs may come in any order. Ids already in a run are kept where possible. */
	explicit History(std::vector<RunRecord> InRuns, std::span<const std::string> Accepted = {});

	/** All problems of a map, most serious first. */
	std::vector<KnownProblem> Problems(std::string_view Map) const;
	/** Runs in order, their findings now carrying ids. */
	const std::vector<RunRecord>& Runs() const { return AllRuns; }
	const RunRecord* FindRun(const RunRecord& Same) const;
	bool IsAccepted(const std::string& Id) const { return Fine.contains(Id); }

	/** The build used on this map before the given one; empty if there is none. */
	std::string PreviousBuild(std::string_view Map, std::string_view Build) const;
	/** Differences that are not explained by luck. Needs several runs of each build to say anything. */
	std::vector<BuildChange> Compare(std::string_view Map, std::string_view Before, std::string_view After, double MaxChance = 0.05) const;

private:
	std::vector<RunRecord> AllRuns;
	std::set<std::string> Fine;
	std::vector<KnownProblem> All;
	struct Origin { std::string Map; Vec3 Where; }; // Of each problem: where it was first seen decides what is the same.
	std::vector<Origin> Origins;
};

struct ReportOptions
{
	double StepSeconds = 0.1;
	double SeriousSeverity = 50; // Problems from this rank make a run fail.
};
// Run must be one of Past.Runs(), so that its findings have ids.

/** Problems of this run that should fail it: severe enough and not accepted. */
int CountSerious(const RunRecord& Run, const History& Past, const ReportOptions& Options);

/** How a playtest ended. Of the first three, the higher one counts when a playtest covers several levels. */
enum class Verdict : std::uint8_t
{
	Passed,    // Nothing serious, and the run was in a position to tell.
	NotJudged, // Nothing serious, but the run ended early or was blind to something nobody accepted.
	Problems,  // At least one serious problem.
	NoResult,  // It could not be played at all, or the report could not be written.
	Hung,      // The game stopped responding.
	Running
};
const char* VerdictName(Verdict Which);
/** Of the process. Numbers the engine does not use for its own failures. */
int ExitCode(Verdict Which);
Verdict Judge(const RunRecord& Run, const History& Past, const ReportOptions& Options);

std::string WriteJson(const RunRecord& Run, const History& Past, const ReportOptions& Options);
std::string WriteMarkdown(const RunRecord& Run, const History& Past, const ReportOptions& Options);
/** One small file for whoever started the game. Written as Running at first, so a game that crashes or is killed never leaves a result. */
std::string WriteOutcome(Verdict Which, std::string_view Message, int Serious, const std::vector<std::string>& Reports);
}
