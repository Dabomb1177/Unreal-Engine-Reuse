#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/** Bots that play a game and report what is wrong with it. Units: centimetres, seconds, degrees, Z up. */
namespace reuse::playtestbots
{
struct Vec3
{
	double X = 0, Y = 0, Z = 0;

	Vec3 operator+(const Vec3& O) const { return {X + O.X, Y + O.Y, Z + O.Z}; }
	Vec3 operator-(const Vec3& O) const { return {X - O.X, Y - O.Y, Z - O.Z}; }
	Vec3 operator*(double S) const { return {X * S, Y * S, Z * S}; }
	bool operator==(const Vec3&) const = default;
};

inline double Distance2D(const Vec3& A, const Vec3& B) { return std::sqrt((A.X - B.X) * (A.X - B.X) + (A.Y - B.Y) * (A.Y - B.Y)); }
inline double Distance(const Vec3& A, const Vec3& B) { return std::sqrt((A.X - B.X) * (A.X - B.X) + (A.Y - B.Y) * (A.Y - B.Y) + (A.Z - B.Z) * (A.Z - B.Z)); }
/** Usable as a world position: finite and within 1000 km of the origin. */
inline bool IsSane(const Vec3& V) { return std::fabs(V.X) < 1e8 && std::fabs(V.Y) < 1e8 && std::fabs(V.Z) < 1e8; }

/** Mixes two values into a well distributed 64-bit hash. */
inline std::uint64_t Mix(std::uint64_t A, std::uint64_t B)
{
	std::uint64_t H = (A ^ (B + 0x9e3779b97f4a7c15ull + (A << 6) + (A >> 2))) * 0xbf58476d1ce4e5b9ull;
	H = (H ^ (H >> 27)) * 0x94d049bb133111ebull;
	return H ^ (H >> 31);
}
/** A hash as a number in [0, 1). */
inline double UnitOf(std::uint64_t Hash) { return double(Hash >> 11) * 0x1.0p-53; }

/** Seeded generator whose results are the same on every platform. */
class Rng
{
public:
	explicit Rng(std::uint64_t Seed) : State(Mix(Seed, 0x5eed)) {}
	std::uint64_t Next() { return Mix(State += 0x9e3779b97f4a7c15ull, 1); }
	double Unit() { return UnitOf(Next()); }
	double Range(double Low, double High) { return Low + (High - Low) * Unit(); }
	int Below(int Count) { return Count > 0 ? int(Next() % std::uint64_t(Count)) : 0; }
	/** Bell-shaped, mean 0, deviation 1, never beyond 6. */
	double Normal()
	{
		double Sum = -6;
		for (int I = 0; I < 12; ++I) { Sum += Unit(); }
		return Sum;
	}

private:
	std::uint64_t State;
};

// ---------------------------------------------------------------- what a bot can do

enum Button : std::uint8_t { ButtonJump = 1, ButtonCrouch = 2, ButtonSprint = 4, ButtonFire = 8, ButtonInteract = 16, ButtonReload = 32 };

/** Input held for one step. Quantized, so a recording holds exactly what was played. */
struct Action
{
	std::uint8_t Move = 0; // 0 stands still; 1 to 32 are world directions 11.25 degrees apart, 1 being yaw 0.
	std::uint8_t Buttons = 0;
	std::int16_t Yaw = 0; // Look direction in units of 180/32768 degrees.
	std::int16_t Pitch = 0;

	bool operator==(const Action&) const = default;
	double MoveYaw() const { return (Move - 1) * 11.25; }
	double YawDegrees() const { return Yaw * (180.0 / 32768); }
	double PitchDegrees() const { return Pitch * (180.0 / 32768); }
	void MoveToward(double YawAngle);
	void Look(double YawAngle, double PitchAngle);
};

inline constexpr int Sectors = 8;
inline constexpr double DegreesPerRadian = 57.29577951308232;
/** Horizontal unit vector of world direction 0 to 7, 45 degrees apart from yaw 0. */
Vec3 SectorDirection(int Sector);
double YawOf(const Vec3& Direction);

// ---------------------------------------------------------------- what a bot can see

/** What lies one map cell away in one direction: 100 cm, or 141 cm for the diagonals. */
struct Probe
{
	bool bBlocked = false;      // The body cannot get there by walking, step height included.
	bool bBlockedAbove = false; // Nor by jumping first.
	bool bFloor = false;        // Something to stand on is there, at or below jump height.
	double FloorZ = 0;
};

struct Threat
{
	std::uint32_t Id = 0; // Stable while the enemy lives.
	Vec3 Position;        // Feet.
	double Reach = 100;   // How far away it can hurt a player, feet to feet.
	bool bHunting = true; // Trying to get at a player right now.
	bool bVisible = true;
};

enum class InterestKind : std::uint8_t { Heal, Ammo, Upgrade, Revive, Objective };

struct Interest
{
	std::uint32_t Id = 0;
	InterestKind Kind = InterestKind::Objective;
	Vec3 Position;
	double Worth = 1; // 0 to 1.
	bool bUsable = true;
};

struct Ally
{
	Vec3 Position;
	bool bDown = false;
};

struct Observation
{
	Vec3 Position; // Feet.
	bool bAlive = false;
	bool bGrounded = true;
	bool bCanMove = true;    // False in cut scenes and while the game ignores input.
	bool bFloorBelow = true; // Something solid lies below, however far.
	double Health = 1;       // Fractions of the maximum.
	double Ammo = 1;
	std::array<Probe, Sectors> Probes;
	std::span<const Threat> Threats;
	std::span<const Interest> Interests;
	std::span<const Ally> Allies;
};

// ---------------------------------------------------------------- what can be wrong

enum class Problem : std::uint8_t
{
	Crash, FellOutOfWorld, SoftLock, Trapped, Stuck, SafeSpot, Unreachable, EnemyStuck, UnfairDamage, DeadlyArea,
	DifficultySpike, SlowArea, Hitches, SlowOverall, MemoryGrowth, Count
};

struct ProblemInfo
{
	const char* Name;
	double Severity;    // 0 to 100.
	double MergeRadius; // Two of a kind closer than this are the same problem. 0: one per map.
	const char* Meaning;
};
const ProblemInfo& Info(Problem Kind);
/** Problem::Count when the name is unknown. */
Problem ProblemFromName(std::string_view Name);
bool SameProblem(Problem KindA, const Vec3& A, Problem KindB, const Vec3& B);

/** The same input held for a number of steps. */
struct Segment
{
	Action Input;
	std::uint32_t Steps = 0;
	bool operator==(const Segment&) const = default;
};

/** Stand at Start, then play the segments. */
struct Reproduction
{
	Vec3 Start;
	std::vector<Segment> Segments;

	std::uint64_t Steps() const;
};

struct Finding
{
	Problem Kind = Problem::Count;
	Vec3 Location;
	double Time = 0; // Seconds into the run when first seen.
	int Count = 1;   // Times seen in the run.
	std::string Detail;
	std::string Id; // Stable across runs and builds. Empty until a history has assigned one.
	Reproduction Repro;
	int ReplaysTried = 0; // Replays of the final Repro, and how many showed the problem again.
	int ReplaysShown = 0;
};
}
