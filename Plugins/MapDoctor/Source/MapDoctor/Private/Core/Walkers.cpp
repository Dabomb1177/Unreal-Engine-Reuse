#include "Core/Examiner.h"

#include <map>
#include <set>
#include <tuple>

namespace reuse::mapdoctor
{
namespace
{
/** How readily a stop nearby is blamed on a finding: whether walkers can get stuck there at all. */
double Blame(Cause Why)
{
	switch (Why)
	{
	case Cause::PassageTooNarrow:
	case Cause::CeilingTooLow:
	case Cause::StairStepTooHigh:
	case Cause::LedgeTooHigh:
	case Cause::SlopeTooSteep:
	case Cause::CollisionFillsOpening:
	case Cause::InvisibleWall:
	case Cause::ObstacleIgnoredByNavmesh:
	case Cause::NavmeshWithoutFloor:
	case Cause::SpawnEmbedded:
	case Cause::SpawnOffNavmesh:
		return 1;
	case Cause::StairsNavmeshPinched:
	case Cause::OneWayTrap:
		return 0.5;
	case Cause::ChokePoint:
	case Cause::StairsNavmeshBroken:
	case Cause::NavmeshGap:
		return 0.3;
	default:
		return 0;
	}
}

using CellKey = std::tuple<std::int64_t, std::int64_t, std::int64_t>;
CellKey KeyOf(const Vec& Point, double Size, int DX = 0, int DY = 0, int DZ = 0)
{
	const auto Axis = [Size](double Value, int Offset) { return static_cast<std::int64_t>(std::floor(Value / Size)) + Offset; };
	return {Axis(Point.X, DX), Axis(Point.Y, DY), Axis(Point.Z, DZ)};
}

/** Visits the keys of a cell and its 26 neighbours. */
template <class F>
void ForNeighborhood(const Vec& Point, double Size, F Visit)
{
	for (int N = 0; N < 27; ++N)
	{
		Visit(KeyOf(Point, Size, N % 3 - 1, N / 3 % 3 - 1, N / 9 - 1));
	}
}

struct Stops
{
	int Count = 0, NoPath = 0, TimedOut = 0, HugsWall = 0;
	double First = 1e30;
	Vec Sum;
	std::vector<Vec> Spots;
	std::map<std::string, int> Touching;

	void Add(const WalkerResult& One, bool bHugsWall)
	{
		++Count;
		NoPath += One.Result == Outcome::NoPath;
		TimedOut += One.Result == Outcome::TimedOut;
		HugsWall += bHugsWall;
		First = std::min(First, std::isfinite(One.Time) ? One.Time : 0);
		Sum = Sum + One.Position;
		if (Spots.size() < 64)
		{
			Spots.push_back(One.Position);
		}
		if (!One.Touching.empty())
		{
			++Touching[One.Touching];
		}
	}
	/** The object most of them touched. */
	std::string Object() const
	{
		std::string Name;
		int Most = 0;
		for (const auto& [Other, Votes] : Touching)
		{
			if (Votes > Most)
			{
				Name = Other;
				Most = Votes;
			}
		}
		return Name;
	}
};
}

WalkerWatch::WalkerWatch(double InRadius, double InSeconds, double InTimeLimit)
	: Radius(InRadius), Seconds(InSeconds), TimeLimit(InTimeLimit)
{
}

WalkerWatch::State WalkerWatch::Update(double Time, const Vec& Position)
{
	if (!bStarted || !(Distance(Position, Anchor) <= Radius))
	{
		StartTime = bStarted ? StartTime : Time;
		bStarted = true;
		Anchor = Position;
		AnchorTime = Time;
	}
	if (Time - AnchorTime >= Seconds)
	{
		return State::Stuck;
	}
	return Time - StartTime >= TimeLimit ? State::TimedOut : State::Walking;
}

void AddWalkers(Survey& Static, const std::vector<WalkerResult>& Walkers)
{
	std::set<CellKey> Tight;
	constexpr double TightSize = 60, Near = 150;
	for (const Vec& One : Static.TightSpots)
	{
		Tight.insert(KeyOf(One, TightSize));
	}
	std::map<std::size_t, Stops> Known;
	std::vector<std::pair<const WalkerResult*, bool>> Unknown;
	for (const WalkerResult& One : Walkers)
	{
		if (One.Result == Outcome::Arrived || !IsUsable(One.Position))
		{
			continue;
		}
		std::size_t Best = Static.Findings.size();
		double Most = 0;
		for (std::size_t F = 0; F < Static.Findings.size(); ++F)
		{
			const Finding& Found = Static.Findings[F];
			double Away = 1e30;
			const auto Measure = [&](const Vec& Spot) {
				Away = std::fabs(Spot.Z - One.Position.Z) <= 150 ? std::min(Away, Length2D(Spot - One.Position)) : Away;
			};
			Measure(Found.Position);
			std::for_each(Found.Spots.begin(), Found.Spots.end(), Measure);
			const double Score = Found.bWholeMap || Away > Near + Static.Character.Radius ? 0
				: Blame(Found.Why) * (!One.Touching.empty() && One.Touching == Found.Object ? 2 : 1) / (1 + Away / 100);
			if (Score > Most)
			{
				Best = F;
				Most = Score;
			}
		}
		bool bHugsWall = false;
		ForNeighborhood(One.Position, TightSize, [&](const CellKey& Key) { bHugsWall |= Tight.contains(Key); });
		if (Best < Static.Findings.size())
		{
			Known[Best].Add(One, bHugsWall);
		}
		else
		{
			Unknown.push_back({&One, bHugsWall});
		}
	}

	const int All = static_cast<int>(Walkers.size());
	const auto Report = [All](Finding& Found, const Stops& Here) {
		Found.WalkersStuck += Here.Count;
		Found.Evidence.push_back(Format("%d of %d walkers stopped here, the first after %.0f seconds.", Here.Count, All, Here.First));
		Found.Level = std::max(Found.Level, Here.Count * 4 >= All ? Severity::Critical : Severity::Major);
	};
	for (const auto& [Index, Here] : Known)
	{
		Report(Static.Findings[Index], Here);
	}

	// Stops that nothing explains are grouped by place.
	Groups Joined(static_cast<std::int32_t>(Unknown.size()));
	std::map<CellKey, std::int32_t> First;
	for (std::int32_t I = 0; I < static_cast<std::int32_t>(Unknown.size()); ++I)
	{
		const Vec& At = Unknown[static_cast<std::size_t>(I)].first->Position;
		ForNeighborhood(At, Near, [&](const CellKey& Key) {
			const auto Other = First.find(Key);
			if (Other != First.end() && Distance(Unknown[static_cast<std::size_t>(Other->second)].first->Position, At) <= Near)
			{
				Joined.Join(Other->second, I);
			}
		});
		First.emplace(KeyOf(At, Near), I);
	}
	std::map<std::int32_t, Stops> Clusters;
	for (std::int32_t I = 0; I < static_cast<std::int32_t>(Unknown.size()); ++I)
	{
		Clusters[Joined.Find(I)].Add(*Unknown[static_cast<std::size_t>(I)].first, Unknown[static_cast<std::size_t>(I)].second);
	}
	for (const auto& [Root, Here] : Clusters)
	{
		Finding Found;
		Found.Position = Found.Low = Found.High = Here.Sum * (1.0 / Here.Count);
		for (const Vec& At : Here.Spots)
		{
			Found.Low = {std::min(Found.Low.X, At.X), std::min(Found.Low.Y, At.Y), std::min(Found.Low.Z, At.Z)};
			Found.High = {std::max(Found.High.X, At.X), std::max(Found.High.Y, At.Y), std::max(Found.High.Z, At.Z)};
		}
		Found.Spots = Here.Spots;
		Found.Object = Here.Object();
		Report(Found, Here);
		const std::string Name = Found.Object.empty() ? "whatever is there" : Found.Object;
		if (!Found.Object.empty())
		{
			Found.Evidence.push_back(Format("They were touching %s.", Name.c_str()));
		}
		if (Here.NoPath * 2 > Here.Count)
		{
			Found.Evidence.push_back("Pathfinding gave no route from here although the navmesh looks connected.");
			Found.Fix = "Rebuild navigation, and check that this character uses the navmesh that was examined and no query filter that excludes this area.";
		}
		else if (Here.HugsWall * 2 >= Here.Count)
		{
			Found.Why = Cause::PathHugsWall;
			Found.Evidence.push_back(Format("The navmesh comes closer to a wall here than the character's radius of %.0f cm.", Static.Character.Radius));
			Found.Fix = Format("Rebuild the navmesh with an Agent Radius of at least %.0f, or smooth the collision of %s.", std::ceil(Static.Character.Radius), Name.c_str());
		}
		else
		{
			if (Here.TimedOut * 2 > Here.Count)
			{
				Found.Evidence.push_back("They kept moving but took more than three times as long as the way should take.");
			}
			Found.Fix = Format("Nothing on the map explains it. Look at %s here, and at the character's own movement and behaviour.", Name.c_str());
		}
		Static.Findings.push_back(std::move(Found));
	}
	Arrange(Static.Findings);
}
}
