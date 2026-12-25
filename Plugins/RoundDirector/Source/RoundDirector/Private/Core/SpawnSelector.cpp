#include "Core/SpawnSelector.h"

#include "Core/RoundRandom.h"

#include <algorithm>
#include <cmath>

namespace reuse::rounddirector
{
namespace
{
constexpr double RunningSpeed = 600;
/** How many times MaxDistance a point may be away when nothing nearer will do. */
constexpr double RelaxedReach = 3;

bool IsTooClose(const Viewer& Player, const Vec3& Position, const SpawnTuning& Rules)
{
	const double Gap = Distance(Player.Position, Position);
	return Gap < Rules.MinDistance &&
		(std::fabs(Player.Position.Z - Position.Z) < Rules.FloorHeight || Gap < Rules.MinDistance / 2);
}

/** -1 to 1: how directly the target is running at the point. */
double AheadScore(const Viewer& Target, const Vec3& Position)
{
	const Vec3 To{Position.X - Target.Position.X, Position.Y - Target.Position.Y, 0};
	const double Length = std::hypot(To.X, To.Y);
	if (Length < 1)
	{
		return 0;
	}
	const double Closing = (Target.Velocity.X * To.X + Target.Velocity.Y * To.Y) / Length;
	return std::clamp(Closing / RunningSpeed, -1.0, 1.0);
}
}

bool InViewCone(const Viewer& Player, const Vec3& Position, const SpawnTuning& Rules)
{
	const Vec3 To{Position.X - Player.Eye.X, Position.Y - Player.Eye.Y, Position.Z - Player.Eye.Z};
	const double Length = std::sqrt(To.X * To.X + To.Y * To.Y + To.Z * To.Z);
	if (Length > Rules.ViewDistance)
	{
		return false;
	}
	const Vec3& F = Player.Forward;
	if (F.X * F.X + F.Y * F.Y + F.Z * F.Z < 0.5)
	{
		return true;
	}
	constexpr double Radians = 3.14159265358979323846 / 180;
	return To.X * F.X + To.Y * F.Y + To.Z * F.Z >= Length * std::cos(Rules.ViewHalfAngleDegrees * Radians);
}

double DistanceScore(double PathLength, const SpawnTuning& Rules)
{
	if (PathLength < Rules.IdealMin)
	{
		return std::max(0.0, (PathLength - Rules.MinDistance) / std::max(1.0, Rules.IdealMin - Rules.MinDistance));
	}
	if (PathLength <= Rules.IdealMax)
	{
		return 1;
	}
	return 1 - (PathLength - Rules.IdealMax) / std::max(1.0, Rules.MaxDistance - Rules.IdealMax);
}

int SpawnSelector::Find(PointId Id) const
{
	const auto At = std::lower_bound(Points.begin(), Points.end(), Id,
		[](const PointState& State, PointId Wanted) { return State.Point.Id < Wanted; });
	return At != Points.end() && At->Point.Id == Id ? int(At - Points.begin()) : -1;
}

bool SpawnSelector::Add(const SpawnPoint& Point)
{
	if (!IsUsable(Point.Position) || !std::isfinite(Point.Preference))
	{
		return false;
	}
	int Index = Find(Point.Id);
	if (Index < 0)
	{
		const auto At = std::upper_bound(Points.begin(), Points.end(), Point.Id,
			[](PointId Wanted, const PointState& State) { return Wanted < State.Point.Id; });
		Index = int(At - Points.begin());
		Points.insert(At, PointState());
		Points[Index].Past.Id = Point.Id;
	}
	PointState& State = Points[Index];
	if (Distance(State.Point.Position, Point.Position) > 1)
	{
		std::fill(std::begin(State.Paths), std::end(State.Paths), CachedPath());
	}
	State.Point = Point;
	State.Point.Capacity = std::max(1, Point.Capacity);
	State.Point.Preference = std::clamp(Point.Preference, -100.0, 100.0);
	State.bZoneOpen = IsZoneOpen(Point.Zone);
	return true;
}

bool SpawnSelector::Remove(PointId Id)
{
	const int Index = Find(Id);
	if (Index >= 0)
	{
		Points.erase(Points.begin() + Index);
	}
	return Index >= 0;
}

bool SpawnSelector::SetEnabled(PointId Id, bool bEnabled)
{
	const int Index = Find(Id);
	if (Index >= 0)
	{
		Points[Index].Point.bEnabled = bEnabled;
	}
	return Index >= 0;
}

bool SpawnSelector::IsZoneOpen(ZoneId Zone) const
{
	return Zone == 0 || !std::binary_search(ClosedZones.begin(), ClosedZones.end(), Zone);
}

void SpawnSelector::SetZoneOpen(ZoneId Zone, bool bOpen)
{
	const auto At = std::lower_bound(ClosedZones.begin(), ClosedZones.end(), Zone);
	const bool bClosed = At != ClosedZones.end() && *At == Zone;
	if (bOpen && bClosed)
	{
		ClosedZones.erase(At);
	}
	else if (!bOpen && !bClosed)
	{
		ClosedZones.insert(At, Zone);
	}
	RefreshZones();
}

void SpawnSelector::SetClosedZones(std::vector<ZoneId> Zones)
{
	std::sort(Zones.begin(), Zones.end());
	Zones.erase(std::unique(Zones.begin(), Zones.end()), Zones.end());
	ClosedZones = std::move(Zones);
	RefreshZones();
}

void SpawnSelector::RefreshZones()
{
	for (PointState& State : Points)
	{
		State.bZoneOpen = IsZoneOpen(State.Point.Zone);
	}
}

void SpawnSelector::ForgetPaths(int Slot)
{
	for (PointState& State : Points)
	{
		State.Paths[Slot] = CachedPath();
	}
}

void SpawnSelector::ForgetPaths()
{
	for (int Slot = 0; Slot < MaxPlayers; ++Slot)
	{
		ForgetPaths(Slot);
	}
}

void SpawnSelector::CountCrowds(std::span<const Vec3> Enemies, const SpawnTuning& Rules)
{
	for (PointState& State : Points)
	{
		const Vec3 At = State.Point.Position;
		State.Crowd = int(std::count_if(Enemies.begin(), Enemies.end(), [&](const Vec3& Enemy)
			{ return std::fabs(Enemy.X - At.X) <= Rules.CrowdRadius && Distance(Enemy, At) <= Rules.CrowdRadius; }));
	}
}

int SpawnSelector::Select(const Request& Wanted, const SpawnTuning& Rules, WorldQuery& Query)
{
	const Viewer& Target = Wanted.Viewers[Wanted.Target];
	const bool bStrict = Wanted.Tier == SpawnTier::Normal;
	const double MaxDistance = Rules.MaxDistance * (bStrict ? 1 : RelaxedReach);
	/** From here on, being in view does not matter. */
	const double VisibleFrom = Wanted.Tier == SpawnTier::Exposed ? 0
		: Wanted.Tier == SpawnTier::Visible ? Rules.VisibleMinDistance : 1e300;
	const auto BestDistanceScore = [&](double Shortest) { return Shortest <= Rules.IdealMax ? 1 : DistanceScore(Shortest, Rules); };

	// A path is never shorter than a straight line, so this bounds each score without asking the world.
	Heap.clear();
	Candidate Doubtful{0, 0, -1};
	for (int i = 0; i < Num(); ++i)
	{
		const PointState& State = Points[i];
		const SpawnPoint& Point = State.Point;
		const CachedPath& Path = State.Paths[Target.Slot];
		const bool bCurrent = Path.Epoch == Target.PathEpoch;
		if (!Point.bEnabled || !State.bZoneOpen || !(Point.Archetypes >> Wanted.Archetype & 1) || (bCurrent && Path.Length < 0) ||
			Wanted.Now < State.Past.FailedUntil || (VisibleFrom > 1e299 && Wanted.Now < State.Past.SeenUntil) ||
			(bStrict && (Wanted.Now < State.Past.ReadyAt || State.Crowd >= Point.Capacity)))
		{
			continue;
		}
		double Shortest = Distance(Target.Position, Point.Position);
		if (Path.Epoch != 0 && Path.Length >= 0)
		{
			Shortest = std::max(Shortest, Path.Length - (bCurrent ? 0 : Target.Travelled - Path.Travelled));
		}
		if (Shortest > MaxDistance || std::any_of(Wanted.Viewers.begin(), Wanted.Viewers.end(),
			[&](const Viewer& Player) { return IsTooClose(Player, Point.Position, Rules); }))
		{
			continue;
		}
		const double Noise = RandomStream::ToUnit(RandomStream::Mix(Wanted.Noise ^ RandomStream::Mix(Point.Id)));
		const double Recent = std::exp((State.Past.LastUsed - Wanted.Now) / Rules.RecentSeconds);
		const double Bound = Point.Preference + Rules.RandomWeight * Noise - Rules.RecentWeight * std::min(1.0, Recent)
			- Rules.CrowdWeight * std::min(1.0, double(State.Crowd) / Point.Capacity)
			+ Rules.AheadWeight * AheadScore(Target, Point.Position)
			+ Rules.DistanceWeight * BestDistanceScore(Shortest);
		if (Path.Epoch != 0 && Path.Length < 0)
		{
			// There was no way a moment ago, so there is probably none now. Only the oldest such answer is checked again.
			if (Doubtful.Index < 0 || Path.Epoch < Points[Doubtful.Index].Paths[Target.Slot].Epoch)
			{
				Doubtful = {Bound, Shortest, i};
			}
			continue;
		}
		Heap.push_back({Bound, Shortest, i});
	}

	int Best = -1;
	double BestScore = 0;
	const auto Consider = [&](const Candidate& Next)
	{
		PointState& State = Points[Next.Index];
		const SpawnPoint& Point = State.Point;
		CachedPath& Path = State.Paths[Target.Slot];
		if (Path.Epoch != Target.PathEpoch)
		{
			if (Searches <= 0)
			{
				return;
			}
			--Searches;
			const double Length = Query.PathDistance(Point, Target.Id);
			Path.Length = std::isfinite(Length) && Length >= 0 ? float(std::min(Length, 1e9)) : -1.f;
			Path.Epoch = Target.PathEpoch;
			Path.Travelled = Target.Travelled;
		}
		if (Path.Length < 0)
		{
			return;
		}
		const double Length = std::max(double(Path.Length), Distance(Target.Position, Point.Position));
		if (Length < Rules.MinDistance || Length > MaxDistance)
		{
			return;
		}
		const double Score = Next.Bound - Rules.DistanceWeight * (BestDistanceScore(Next.Shortest) - DistanceScore(Length, Rules));
		if (Best >= 0 && Score <= BestScore)
		{
			return;
		}
		for (const Viewer& Player : Wanted.Viewers)
		{
			if (Distance(Player.Eye, Point.Position) < VisibleFrom && InViewCone(Player, Point.Position, Rules) &&
				Query.HasLineOfSight(Player.Id, Point.Position))
			{
				State.Past.SeenUntil = Wanted.Now + Rules.JustSeenSeconds;
				return;
			}
		}
		Best = Next.Index;
		BestScore = Score;
	};

	const auto Worse = [](const Candidate& A, const Candidate& B)
	{ return A.Bound != B.Bound ? A.Bound < B.Bound : A.Index > B.Index; };
	std::make_heap(Heap.begin(), Heap.end(), Worse);
	while (!Heap.empty() && (Best < 0 || Heap.front().Bound > BestScore))
	{
		const Candidate Next = Heap.front();
		std::pop_heap(Heap.begin(), Heap.end(), Worse);
		Heap.pop_back();
		Consider(Next);
	}
	bool& bDoubt = bStrict ? bDoubtNear : bDoubtFar;
	if (Doubtful.Index >= 0 && bDoubt)
	{
		bDoubt = false;
		Consider(Doubtful);
	}
	return Best;
}

void SpawnSelector::MarkUsed(int Index, double Now, double ReuseSeconds)
{
	PointState& State = Points[Index];
	State.Past.LastUsed = Now;
	State.Past.ReadyAt = std::max(State.Past.ReadyAt, Now + ReuseSeconds);
	++State.Crowd;
}

void SpawnSelector::Delay(PointId Id, double Until)
{
	if (const int Index = Find(Id); Index >= 0)
	{
		Points[Index].Past.FailedUntil = std::max(Points[Index].Past.FailedUntil, Until);
	}
}

std::vector<SpawnSelector::Memory> SpawnSelector::SaveMemory() const
{
	std::vector<Memory> Saved;
	Saved.reserve(Points.size());
	for (const PointState& State : Points)
	{
		Saved.push_back(State.Past);
	}
	return Saved;
}

void SpawnSelector::ResetMemory()
{
	for (PointState& State : Points)
	{
		State.Past = Memory();
		State.Past.Id = State.Point.Id;
	}
}

void SpawnSelector::LoadMemory(std::span<const Memory> Saved)
{
	ResetMemory();
	for (const Memory& Past : Saved)
	{
		if (const int Index = Find(Past.Id); Index >= 0)
		{
			Points[Index].Past = Past;
		}
	}
}
}
