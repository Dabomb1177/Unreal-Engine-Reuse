#pragma once

#include <cstdint>
#include <string>
#include <vector>

/**
 * Finds the places on a map where AI gets stuck, without Unreal.
 *
 * Every spot of floor is examined three times: what the navmesh believes, what the character's
 * capsule can really do, and what a player would expect from the visible geometry. Every defect is
 * a disagreement between two of those that sends routes the wrong way.
 */
namespace reuse::mapdoctor
{
struct Vec
{
	double X = 0, Y = 0, Z = 0;
};

/** Collision is what stops the character. Visible is what a player sees, without hidden objects. */
enum class Geometry : std::uint8_t { Collision, Visible };

struct Floor
{
	double Z = 0;
	double SlopeDegrees = 0;
	std::int32_t Object = -1;
};

struct Contact
{
	bool bHit = false;
	bool bStartsInside = false;
	/** Height of the capsule's feet when it stops, and the point it touches. */
	double Feet = 0;
	Vec Point;
	std::int32_t Object = -1;
};

struct Object
{
	std::string Name;
	/** Nothing is seen where it is. */
	bool bHidden = false;
	/** It can move in play, as doors do. */
	bool bMovable = false;
};

/** The map, as the engine answers questions about it. */
class WorldProbe
{
public:
	virtual ~WorldProbe() = default;

	/** Replaces Floors with every upward-facing collision surface at X,Y, in any order, including
	 *  surfaces buried inside other collision. */
	virtual void FindFloors(double X, double Y, double Bottom, double Top, std::vector<Floor>& Floors) const = 0;

	/** Moves an upright capsule in a straight line. From and To are the positions of its feet. */
	virtual Contact Sweep(const Vec& From, const Vec& To, double Radius, double Height, Geometry Shapes) const = 0;

	virtual Object Describe(std::int32_t Id) const = 0;

	/** Height of the navmesh at a point on the plane of a polygon. Polygons are large and flat, and the floor
	 *  under them has bumps and steps that only the engine's detail mesh follows. */
	virtual double NavHeight(std::int32_t /*Poly*/, const Vec& OnPlane) const { return OnPlane.Z; }
};

struct Body
{
	double Radius = 34;
	double Height = 176;
	double StepHeight = 45;
	double MaxSlopeDegrees = 44.7;
	double Speed = 600;
};

/** A convex navmesh polygon. One with two corners is a nav link between those points. Neighbours are
 *  the polygons it leads to, so a one-way link is a neighbour in one direction only. */
struct NavPoly
{
	std::vector<Vec> Corners;
	std::vector<std::int32_t> Neighbors;
};

struct Place
{
	std::string Name;
	Vec Position;
};

/** A door or barricade that counts as open. */
struct Opening
{
	std::string Name;
	Vec Low, High;
};

struct MapInput
{
	/** The capsule and movement limits of the character that has to get around. */
	Body Character;
	/** What the navmesh was built for. Speed is not used. */
	Body NavAgent;
	/** Size and height of the cells it was built from, or 0 if unknown. */
	double NavCellSize = 0, NavCellHeight = 0;
	std::vector<NavPoly> Nav;
	/** Where AI appears. */
	std::vector<Place> Spawns;
	std::vector<Place> PlayerStarts;
	/** Not solid during the examination, but possibly closed when the navmesh was built. */
	std::vector<Opening> Opened;
};

struct Settings
{
	/** Distance between samples in cm. Reduced to three quarters of the character's radius if larger. */
	double CellSize = 25;
	/** How far from the navmesh to look for floor the navmesh misses, in cm. At least 150. */
	double Reach = 400;
	/** Navmesh islands smaller than this are ignored unless a spawn or player start is on them, in square
	 *  metres. Every crate has a little navmesh on top that nobody needs. Larger ones that nothing suggests a
	 *  way to, such as roofs, are listed together in one minor finding. */
	double MinArea = 5;
	/** A missing connection is only a defect if going round it is this much longer, in cm. */
	double MinDetour = 1000;
	/** A passage is a choke point if this many characters need longer than this many seconds. */
	int HordeSize = 24;
	double MaxHordeSeconds = 15;
	/** Spawns that a player start can see from closer than this are reported, in cm. 0 turns it off. */
	double ViewDistance = 3000;
	int MaxRoutes = 64;
	std::int32_t MaxSamples = 12'000'000;
};

enum class Cause : std::uint8_t
{
	NavmeshAgentMismatch, // the navmesh was built for a smaller or more agile character
	PassageTooNarrow,
	CeilingTooLow,
	StairStepTooHigh,
	LedgeTooHigh,
	SlopeTooSteep,
	CollisionFillsOpening, // looks open, collision says closed
	InvisibleWall,
	ObstacleIgnoredByNavmesh,
	NavmeshWithoutFloor,
	StairsNavmeshBroken,
	StairsNavmeshPinched,
	NavmeshGap,
	NavmeshIsland,
	OneWayTrap,
	SpawnEmbedded,
	SpawnOffNavmesh,
	SpawnInView,
	ChokePoint,
	PathHugsWall, // walkers stopped where the navmesh runs closer to a wall than the capsule can
	UnexplainedStop,
	Count
};

enum class Severity : std::uint8_t { Minor, Major, Critical };

/** Stable identifiers for reports, for example "passage-too-narrow" and "critical". */
const char* ToText(Cause Value);
const char* ToText(Severity Value);

enum class Change : std::uint8_t { New, Unchanged };

struct Finding
{
	/** Cause and position in metres. Keeps the id of the previous run when Compare matches them. */
	std::string Id;
	Cause Why = Cause::UnexplainedStop;
	Severity Level = Severity::Minor;
	Change Status = Change::New;
	/** A property of the whole map, so Position means nothing. */
	bool bWholeMap = false;
	Vec Position;
	Vec Low, High;
	/** The object to change, when one is to blame. */
	std::string Object;
	double Measured = 0, Required = 0;
	std::string Unit;
	std::vector<std::string> Evidence;
	std::string Fix;
	/** Share of the routes between spawns and the rest of the map that this affects, 0 to 1. */
	double RouteShare = 0;
	int WalkersStuck = 0;
	/** Spots that belong to the finding, for drawing and for matching walkers. */
	std::vector<Vec> Spots;
};

/** A narrow place that joins two open areas. */
struct Passage
{
	Vec Position;
	double Width = 0;
	double CharactersPerSecond = 0;
	double RouteShare = 0;
	bool bOnlyWay = false;
};

/** A journey worth walking. All routes together cross every reachable area and passage. */
struct Route
{
	std::int32_t Spawn = 0;
	Vec From, To;
	double Length = 0;
};

/** What standing still on the map can tell. */
struct Survey
{
	/** False when the map could not be examined; Notes say why. */
	bool bComplete = false;
	/** Set by the caller when parts of the map were not loaded. Such a map does not pass. */
	bool bPartial = false;
	std::vector<std::string> Notes;
	std::vector<Finding> Findings;
	std::vector<Passage> Passages;
	std::vector<Route> Routes;
	/** Where the navmesh runs closer to an object than the character can. */
	std::vector<Vec> TightSpots;
	Body Character;
	std::int32_t Samples = 0;
	double NavmeshSquareMetres = 0;
};

Survey Examine(const WorldProbe& World, const MapInput& Input, const Settings& Options);

/** How many characters per second pass an opening of this width. An estimate. */
double Throughput(double Width, double Radius, double Speed);

/** Decides whether a walker is still getting somewhere. */
class WalkerWatch
{
public:
	/** Stuck means staying within Radius for Seconds. TimeLimit covers the whole journey. */
	WalkerWatch(double InRadius, double InSeconds, double InTimeLimit);

	enum class State : std::uint8_t { Walking, Stuck, TimedOut };
	State Update(double Time, const Vec& Position);

private:
	double Radius, Seconds, TimeLimit;
	Vec Anchor;
	double AnchorTime = 0, StartTime = 0;
	bool bStarted = false;
};

enum class Outcome : std::uint8_t { Arrived, Stuck, TimedOut, NoPath };

struct WalkerResult
{
	std::int32_t Route = 0;
	Outcome Result = Outcome::Arrived;
	/** Where it stopped, how long after setting off, and what it was touching if anything. */
	Vec Position;
	double Time = 0;
	std::string Touching;
};

/** Adds what walkers ran into: every stop goes to its one most likely cause. */
void AddWalkers(Survey& Static, const std::vector<WalkerResult>& Walkers);

/** The part of a finding a later run needs to recognise it. */
struct KnownFinding
{
	std::string Id, Cause;
	Vec Position;
	bool bWholeMap = false;
};

/** Matches findings with those of an earlier run by cause and position, gives matches their old id
 *  and returns the known findings that are gone. */
std::vector<KnownFinding> Compare(Survey& Now, const std::vector<KnownFinding>& Before);

struct Gate
{
	Severity FailAt = Severity::Major;
	/** With a baseline, only new findings fail the map. */
	bool bHasBaseline = false;
};
bool Passes(const Survey& Result, const Gate& Rule);

struct ReportInfo
{
	std::string Map, Date, CharacterName;
	std::vector<WalkerResult> Walkers;
	std::vector<KnownFinding> Fixed;
	Gate Rule;
};
std::string ToJson(const Survey& Result, const ReportInfo& Info);
std::string ToMarkdown(const Survey& Result, const ReportInfo& Info);
}
