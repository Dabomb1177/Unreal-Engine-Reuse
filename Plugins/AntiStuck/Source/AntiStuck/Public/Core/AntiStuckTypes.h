#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

/** Stuck detection and recovery for walking characters. Centimetres, seconds, Z up. Positions are feet positions. */
namespace reuse::antistuck
{
struct Vec
{
	double X = 0, Y = 0, Z = 0;

	Vec operator+(const Vec& B) const { return {X + B.X, Y + B.Y, Z + B.Z}; }
	Vec operator-(const Vec& B) const { return {X - B.X, Y - B.Y, Z - B.Z}; }
	Vec operator*(double S) const { return {X * S, Y * S, Z * S}; }
	double Dot2(const Vec& B) const { return X * B.X + Y * B.Y; }
	double Cross2(const Vec& B) const { return X * B.Y - Y * B.X; }
	double Length2() const { return std::sqrt(X * X + Y * Y); }
	double Length() const { return std::sqrt(X * X + Y * Y + Z * Z); }
	/** Horizontal unit vector, or zero when there is no horizontal part. */
	Vec Unit2() const { const double L = Length2(); return L > 1e-6 ? Vec{X / L, Y / L, 0} : Vec{}; }
	/** Turned a quarter turn, on the same horizontal plane. */
	Vec Side() const { return {-Y, X, 0}; }
	Vec Up(double H) const { return {X, Y, Z + H}; }
	/** Finite, and inside the largest world Unreal supports. */
	bool IsFinite() const { return std::fabs(X) < 1e13 && std::fabs(Y) < 1e13 && std::fabs(Z) < 1e13; }
};

/** What the character is doing, from its own movement alone. */
enum class Motion : std::uint8_t
{
	Standing,	// nothing asked it to move
	Airborne,	// falling, launched or jumping
	Flowing,	// making progress
	Slowed,		// making progress, but slowly: along a wall, through a crowd
	Suspicious,	// slow for a moment; not a verdict
	Queued,		// held up by a character that is itself waiting or moving
	Stuck,		// asked to move and going nowhere
	Jittering,	// moving, and going nowhere
	Orbiting,	// moving in circles
	Jammed,		// characters that wait for each other
};

enum class Cause : std::uint8_t
{
	None, WallCorner, Wall, StepTooHigh, LowObstacle, NarrowGap, CrowdJam, GoalUnreachable,
	OffNavmesh, TargetAbove, TargetBelow, Embedded, Orbiting, Unexplained, Count
};

enum class Action : std::uint8_t
{
	None, Slide, SteerClear, StepUp, Hop, Squeeze, BackOff, Detour, Relocate, Count
};

const char* NameOf(Motion Value);
const char* NameOf(Cause Value);
const char* NameOf(Action Value);

struct Settings
{
	/** Seconds without progress before a character counts as stuck. */
	double ConfirmTime = 1.0;
	/** The same, where another character was already stuck and a way out is known. */
	double KnownPlaceConfirmTime = 0.3;
	/** Highest ledge it may be helped onto by raising its step height for a moment. Zero turns this off. */
	double MaxAssistedStep = 65;
	/** Highest obstacle it may hop over or onto. Zero turns this off. */
	double MaxHopHeight = 110;
	/** Longest walk around an obstacle that it plans by itself. */
	double MaxLocalWalk = 450;
	/** Deepest drop it may walk off while it frees itself. */
	double MaxDrop = 150;
	/** Jammed characters may pass through each other for a moment. Walls stay solid. */
	bool bMaySqueeze = true;
	bool bMayRelocate = true;
	/** Walk back to the navmesh when it has left it and nothing asks it to move, because no path starts there. */
	bool bReturnToNavmesh = true;
	/** A character is never moved from or to a place closer to a player than this. */
	double RelocatePlayerDistance = 800;
	/** Queue length beyond which waiting characters count as jammed. */
	int MaxQueueDepth = 48;
	/** Seconds it waits behind a character that stands still for another reason than its own goal. */
	double ParkedPatience = 5;

	/** Every value finite and in a range the algorithms can handle. */
	Settings Sanitized() const;
};

/** The size and abilities of the character's upright body. */
struct Body
{
	double Radius = 34;
	double Height = 176;
	double StepHeight = 45;
	double Speed = 300;
	double Gravity = 980;

	bool IsValid() const;
};

/** One observation of a character. */
struct Sample
{
	double Time = 0;
	Vec Feet;
	/** How far a moving platform carried it since the last sample. */
	Vec Carried;
	/** The velocity it is asked to have; zero when nothing asks it to move or something else drives it. */
	Vec Desired;
	bool bGrounded = true;
	bool bHasGoal = false;
	Vec Goal;
	/** The path being followed: its remaining length, and a value that changes when the path does. */
	bool bHasPath = false;
	double Remaining = 0;
	std::uint64_t PathId = 0;
	/** The path point it walks to now. */
	Vec Target;

	bool IsValid() const;
};

/** What a body meets when it moves in a straight line. */
struct SweepHit
{
	bool bHit = false;
	/** It already overlapped something at the start. */
	bool bInside = false;
	/** How much of the way is free, 0 to 1. */
	double Fraction = 1;
	Vec Normal;
	std::uint64_t Object = 0;
};

/** Another character close by. */
struct Neighbour
{
	Vec Feet;
	double Radius = 34;
	/** Unsticker::QueueDepth of that character, or 0 if it has none. */
	int QueueDepth = 0;
	/** Unsticker::DistanceLeft of that character, negative when unknown. The closer one goes first. */
	double DistanceLeft = -1;
	/** It stands still, and not because it wants what this character wants. */
	bool bParked = false;
};

/**
 * True when a character that is asked to move with Desired heads straight for Target. A character
 * without a path that does so has a goal, although nobody says so.
 */
bool HeadsFor(const Vec& Feet, const Vec& Desired, const Vec& Target);

/** The questions the algorithms ask about the surroundings. Only asked when something looks wrong. */
class World
{
public:
	virtual ~World() = default;

	/** Move an upright body in a straight line against everything that blocks this character. */
	virtual SweepHit Sweep(const Vec& From, const Vec& To, double Radius, double Height, bool bCharacters) = 0;
	/** The highest walkable floor under a point, from Up above it to Down below it. */
	virtual bool FindFloor(const Vec& Feet, double Up, double Down, Vec& Floor) = 0;
	/** Characters whose edge is within Reach of Feet. Returns how many were written. */
	virtual int FindNeighbours(const Vec& Feet, double Reach, Neighbour* Found, int Max) = 0;
	/** False when there is no navmesh at all, which is then not a problem of this character. */
	virtual bool HasNav() = 0;
	/** The closest point of the navmesh within Reach to the side, and up or down at least 60 and at most 200. */
	virtual bool NearestNav(const Vec& Feet, double Reach, Vec& Point) = 0;
	/** The normal route between two points. False unless it goes all the way. */
	virtual bool FindRoute(const Vec& From, const Vec& To, std::vector<Vec>& Points) = 0;
	/** The next part of the path being followed, starting at the character. */
	virtual void PathAhead(double Distance, std::vector<Vec>& Points) = 0;
	/** From where players see. */
	virtual int FindEyes(Vec* Found, int Max) = 0;
	virtual bool SightClear(const Vec& From, const Vec& To) = 0;
	/** What to call an object in the report. */
	virtual std::string ObjectName(std::uint64_t Object) = 0;
	/** Return false to put off a few queries, or the many of planning, until a later update. */
	virtual bool MayLookNow() { return true; }
	virtual bool MayPlanNow() { return true; }
};

/** What the queries of all characters may cost in a frame, counted in sweeps. */
namespace budget
{
/** Beyond these nobody looks around, or plans, until the next frame. What has begun is finished. */
constexpr int Look = 400;
constexpr int Plan = 250;
/** FindRoute costs about as much as this many sweeps; every other query costs one. */
constexpr int Route = 20;
}
}
