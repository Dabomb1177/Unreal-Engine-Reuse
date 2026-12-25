#pragma once

#include "Core/RoundTuning.h"

#include <cstdint>
#include <span>
#include <vector>

/** Chooses where an enemy appears. */
namespace reuse::rounddirector
{
using PlayerId = std::uint64_t;
using PointId = std::uint64_t;
using ZoneId = std::uint64_t;

struct SpawnPoint
{
	PointId Id = 0;
	Vec3 Position;
	/** 0 is always open. */
	ZoneId Zone = 0;
	/** Added to the score. */
	double Preference = 0;
	/** Enemies within CrowdRadius that make the point full. */
	int Capacity = 4;
	/** Bit i allows archetype i. */
	std::uint64_t Archetypes = ~0ull;
	bool bEnabled = true;
};

/** How far the rules had to bend. Disabled, closed, unreachable and too close are never used. */
enum class SpawnTier : std::uint8_t
{
	Normal,
	/** Up to three times as far, sooner after its last use, or more crowded than it should be. */
	Relaxed,
	/** In view of a player, at least VisibleMinDistance away. */
	Visible
};

/** Questions only the game world can answer. They are expensive, so they are asked as rarely as possible. */
class WorldQuery
{
public:
	virtual ~WorldQuery() = default;

	/** Length of the path from a spawn point to a player, or negative when no complete path exists. */
	virtual double PathDistance(const SpawnPoint& Point, PlayerId Player) = 0;
	/** Whether anything at Position would be in this player's line of sight, wherever they look. */
	virtual bool HasLineOfSight(PlayerId Player, const Vec3& Position) = 0;
	/** Whether players can walk to a drop left here. */
	virtual bool CanCollect(PlayerId Killer, const Vec3& Position) = 0;
};

struct Viewer
{
	PlayerId Id = 0;
	/** Column in the path cache, below MaxPlayers. */
	int Slot = 0;
	/** Cached paths of an older epoch are out of date. Never 0. */
	std::uint32_t PathEpoch = 0;
	Vec3 Position;
	Vec3 Eye;
	/** Unit length, or zero when unknown, which counts as looking everywhere. */
	Vec3 Forward;
	Vec3 Velocity;
};

bool InViewCone(const Viewer& Player, const Vec3& Position, const SpawnTuning& Rules);
/** 1 in the ideal band, falling to 0 at MinDistance and MaxDistance and below 0 past it. */
double DistanceScore(double PathLength, const SpawnTuning& Rules);

class SpawnSelector
{
public:
	/** Adds a point, or replaces the one with the same id. Returns false for bad values. */
	bool Add(const SpawnPoint& Point);
	bool Remove(PointId Id);
	bool SetEnabled(PointId Id, bool bEnabled);
	int Num() const { return int(Points.size()); }
	const SpawnPoint& Get(int Index) const { return Points[Index].Point; }

	void SetZoneOpen(ZoneId Zone, bool bOpen);
	bool IsZoneOpen(ZoneId Zone) const;
	void SetClosedZones(std::vector<ZoneId> Zones);

	/** Call once before the selections of one tick. */
	void BeginTick(std::span<const Vec3> Enemies, const SpawnTuning& Rules);
	int QueriesLeft() const { return PathBudget; }

	struct Request
	{
		std::span<const Viewer> Viewers;
		/** Index into Viewers. */
		int Target = 0;
		int Archetype = 0;
		SpawnTier Tier = SpawnTier::Normal;
		double Now = 0;
		std::uint64_t Noise = 0;
	};
	/** The best point's index, or -1. Asks the world only about points that could still win. */
	int Select(const Request& Wanted, const SpawnTuning& Rules, WorldQuery& Query);
	void MarkUsed(int Index, double Now, double ReuseSeconds);
	/** Keeps a point out of use for a while, after a spawn there failed. */
	void Delay(PointId Id, double Until);

	/** What a point remembers between ticks. */
	struct Memory
	{
		PointId Id = 0;
		double ReadyAt = -1e9;
		double LastUsed = -1e9;
		double SeenUntil = -1e9;
	};
	std::vector<Memory> SaveMemory() const;
	void LoadMemory(std::span<const Memory> Saved);
	void ResetMemory();
	const std::vector<ZoneId>& GetClosedZones() const { return ClosedZones; }

private:
	struct CachedPath
	{
		std::uint32_t Epoch = 0;
		float Length = 0;
	};
	struct PointState
	{
		SpawnPoint Point;
		Memory Past;
		bool bZoneOpen = true;
		int Crowd = 0;
		CachedPath Paths[MaxPlayers];
	};
	struct Candidate
	{
		double Bound;
		int Index;
	};

	/** Sorted by id. */
	std::vector<PointState> Points;
	std::vector<ZoneId> ClosedZones;
	std::vector<Candidate> Heap;
	int PathBudget = 0;

	int Find(PointId Id) const;
	void RefreshZones();
};
}
