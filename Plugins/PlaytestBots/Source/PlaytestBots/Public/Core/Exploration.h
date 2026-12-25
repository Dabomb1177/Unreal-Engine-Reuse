#pragma once

#include "Core/PlaytestTypes.h"

#include <queue>
#include <tuple>
#include <unordered_map>

namespace reuse::playtestbots
{
struct MapConfig
{
	double StepHeight = 45;   // Highest ledge a player walks up.
	double JumpHeight = 90;   // Highest ledge a player gets onto by jumping.
	double WalkSpeed = 400;
	int MaxFailures = 3;      // Attempts before a way that never worked counts as closed.
};

enum class TaskKind : std::uint8_t
{
	None,
	Reach,       // Stand on a place that was only seen so far.
	JumpAtWall,  // Jump against the wall in Direction, to climb or wedge where nobody is meant to.
	CrouchAtWall,
	StepOff,     // Walk off an edge below which no floor was seen.
	Leap,        // Run and jump off an edge: something may be on the other side.
	Camp,        // Stand still on a perch and let enemies come.
	Revisit
};

struct Task
{
	TaskKind Kind = TaskKind::None;
	int Cell = -1;
	int Direction = -1;
};

struct TaskRequest
{
	int From = -1;
	int Home = -1;                 // Where the bot entered the level; not getting back there means it is trapped.
	double Oddness = 0.15;         // Share of walls and corners tested before the map is covered.
	std::uint64_t Seed = 0;
	bool bHunted = false;          // Enemies are coming, so a camp test would mean something.
	std::span<const Vec3> Claims;  // Where the other bots are heading.
};

struct TaskResult
{
	Task Goal;
	bool bExplored = false;  // Every way that might lead somewhere new was tried.
	bool bCovered = false;   // And so were the odd tests chosen for this run.
	bool bCutOff = false;    // Covered, and home cannot be reached: a trap.
	int ReachableCells = 0;  // Only meaningful when bCovered.
	Vec3 Centre;             // Of the reachable cells, when bCutOff.
};

/**
 * What the bots have learned about the level: a graph of places a player stood on or saw, linked by moves that worked or
 * look possible. Columns of 100 cm hold any number of storeys. One map is shared by all bots of a run.
 */
class ExplorationMap
{
public:
	static constexpr double CellSize = 100;

	explicit ExplorationMap(const MapConfig& InConfig = {});

	/** The known place at these feet, or -1. */
	int Find(const Vec3& Feet) const;
	/** The bot stands here now, having come from cell From (or -1) in the given time. Returns the cell, or -1 for a bad position. */
	int Arrive(const Vec3& Feet, int From, double Seconds, double Time);
	/** Learns the surroundings of a cell from probes made at Feet. */
	void Look(int Index, const Vec3& Feet, const std::array<Probe, Sectors>& Probes);

	/** The most promising task and the cells that lead to it, the first being From. */
	TaskResult Choose(const TaskRequest& Request, std::vector<int>& Path);
	/** Cells leading to a known place within Radius of Where, or, as long as none is known, to the one closest to it. False when that is here. */
	bool PathTo(int From, const Vec3& Where, double Radius, std::vector<int>& Path);

	struct EscapeRequest
	{
		int From = -1;
		std::span<const Vec3> Enemies;
		double EnemySpeed = 300;
		double RunSpeed = 0;          // At least the walking speed is assumed.
		const Vec3* Wanted = nullptr; // Worth passing by if the way there is safe.
		double Desire = 0;            // How much so, 0 to 1.
	};
	/** Cells leading somewhere the bot gets to before any enemy can cut it off, with ways on from there. False if there is none. */
	bool Escape(const EscapeRequest& Request, std::vector<int>& Path);

	/** The way between two cells did not work. bForGood: it did harm, so nobody should try again. */
	void MoveFailed(int From, int To, bool bForGood = false);
	void TaskDone(const Task& Done);
	/** What a camp test here would show is known already. */
	void SkipCamps(const Vec3& Where, double Radius);
	/** Keeps bots away from a place whose problem is known. */
	void Close(int Index);
	/** The edge here is known to lead out of the level, so bots need not step off its every metre. */
	void AddKnownEdge(const Vec3& Where);
	/** Closes everything the last search could reach. */
	void CloseArea();
	/** Both places are known to be reachable from each other. */
	bool Connected(int CellA, int CellB) { return Valid(CellA) && Valid(CellB) && Island(CellA) == Island(CellB); }

	/** A place the level promises. Draws exploration toward it until somebody gets there. */
	void AddGoal(const Vec3& Where);
	struct Goal { Vec3 Where; bool bReached = false; };
	const std::vector<Goal>& Goals() const { return AllGoals; }
	/** Cells seen, not stood on, and still worth trying; within Radius of Where if Radius is positive. */
	int OpenFrontiers(const Vec3& Where = {}, double Radius = 0) const;

	int VisitedCells() const { return Visited; }
	int Cells() const { return int(All.size()); }
	Vec3 Anchor(int Index) const { return Valid(Index) ? All[std::size_t(Index)].Anchor : Vec3{}; }
	/** What to walk toward to end up in this cell: its anchor, but not so close to the border that a stride crosses the cell. */
	Vec3 Waypoint(int Index) const;
	bool IsVisited(int Index) const { return Valid(Index) && All[std::size_t(Index)].Visits > 0; }
	/** The next move needs a jump. */
	bool NeedsJump(int From, int To) const;
	/** Open ways out of the place in this direction: 0 for a dead end, 1 for open ground, 0.5 if unknown. */
	double Openness(const Vec3& Where) const;
	/** When anyone last found a new place. */
	double LastDiscovery() const { return LastNewTime; }

private:
	struct Cell
	{
		Vec3 Anchor;
		int FirstEdge = -1;
		int NextInColumn = -1;
		int Island = -1; // Union-find parent: cells known to reach each other both ways.
		std::uint32_t Visits = 0;
		std::uint8_t Walls = 0, Voids = 0, Drops = 0; // One bit per direction.
		std::uint8_t Jumped = 0, Crouched = 0, SteppedOff = 0, Leapt = 0; // Tests done, likewise.
		std::uint8_t Failures = 0;
		bool bPerch = false; // First entered by jumping up.
		bool bCamped = false;
		bool bClosed = false;
	};
	struct Edge
	{
		int To = -1;
		int Next = -1;
		float Seconds = 0;
		std::uint8_t Failures = 0;
		bool bTraversed = false;
		bool bJump = false;
	};

	bool Valid(int Index) const { return Index >= 0 && Index < int(All.size()); }
	int FindOrAdd(const Vec3& Feet);
	Edge* FindEdge(int From, int To);
	const Edge* FindEdge(int From, int To) const { return const_cast<ExplorationMap*>(this)->FindEdge(From, To); }
	Edge& Link(int From, int To, double Seconds);
	bool IsOpen(const Edge& Way) const { return Way.Failures < (Way.bTraversed ? 2 * Config.MaxFailures : Config.MaxFailures) && !All[std::size_t(Way.To)].bClosed; }
	bool IsFrontier(const Cell& Place) const { return Place.Visits == 0 && !Place.bClosed && Place.Failures < Config.MaxFailures; }
	int Island(int Index);
	bool LeadsToClosed(const Cell& Place) const;
	void SkipKnownEdges(Cell& Place) const;
	double Novelty(const Cell& Place) const;
	double GoalBonus(const Vec3& Where) const;
	void BeginSearch(int From);
	bool Pop(int& Index, double& Cost);
	void Expand(int Index, double Cost);
	void Trace(int From, int To, std::vector<int>& Path) const;

	MapConfig Config;
	std::vector<Cell> All;
	std::vector<Edge> Edges;
	std::unordered_map<std::uint64_t, int> Columns;
	std::vector<Goal> AllGoals;
	std::vector<Vec3> KnownEdges;
	int Visited = 0;
	double LastNewTime = 0;

	// Scratch for searches, kept to avoid allocating. An entry counts only if its stamp is current.
	using QueueEntry = std::pair<double, int>;
	std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<>> Queue;
	std::vector<double> Costs;
	std::vector<int> Parents;
	std::vector<std::uint32_t> Stamps;
	std::uint32_t Stamp = 0;
};
}
