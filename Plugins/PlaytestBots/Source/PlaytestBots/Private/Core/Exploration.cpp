#include "Core/Exploration.h"

#include <algorithm>
#include <bit>

namespace reuse::playtestbots
{
namespace
{
constexpr double LayerTolerance = 70;  // Heights closer than this in one column are the same floor.
constexpr double TeleportDistance = 2000;
constexpr double TaskOverhead = 2;     // Seconds any task costs, so the nearest crumb does not always win.
constexpr double ClaimRadius = 1500;
constexpr double GoalRadius = 150;

std::int64_t ColumnOf(double Value) { return std::int64_t(std::floor(Value / ExplorationMap::CellSize)); }
std::uint64_t ColumnKey(std::int64_t X, std::int64_t Y) { return (std::uint64_t(X) << 32) ^ (std::uint64_t(Y) & 0xffffffffu); }

double TeamDiscount(const Vec3& Where, std::span<const Vec3> Claims)
{
	double Discount = 1;
	for (const Vec3& Claim : Claims)
	{
		Discount = std::min(Discount, std::clamp(Distance(Where, Claim) / ClaimRadius, 0.1, 1.0));
	}
	return Discount;
}
}

ExplorationMap::ExplorationMap(const MapConfig& InConfig) : Config(InConfig)
{
	const auto Sane = [](double Value, double Low, double High, double Default) { return std::isfinite(Value) ? std::clamp(Value, Low, High) : Default; };
	Config.StepHeight = Sane(Config.StepHeight, 1, 500, 45);
	Config.JumpHeight = Sane(Config.JumpHeight, Config.StepHeight, 5000, 90);
	Config.WalkSpeed = Sane(Config.WalkSpeed, 10, 10000, 400);
	Config.MaxFailures = std::clamp(Config.MaxFailures, 1, 100);
}

int ExplorationMap::Find(const Vec3& Feet) const
{
	if (!IsSane(Feet))
	{
		return -1;
	}
	const auto Column = Columns.find(ColumnKey(ColumnOf(Feet.X), ColumnOf(Feet.Y)));
	int Best = -1;
	double BestGap = LayerTolerance;
	for (int I = Column == Columns.end() ? -1 : Column->second; I >= 0; I = All[std::size_t(I)].NextInColumn)
	{
		const double Gap = std::fabs(All[std::size_t(I)].Anchor.Z - Feet.Z);
		if (Gap <= BestGap)
		{
			Best = I;
			BestGap = Gap;
		}
	}
	return Best;
}

int ExplorationMap::FindOrAdd(const Vec3& Feet)
{
	if (const int Known = Find(Feet); Known >= 0 || !IsSane(Feet))
	{
		return Known;
	}
	const int Index = int(All.size());
	int& First = Columns.try_emplace(ColumnKey(ColumnOf(Feet.X), ColumnOf(Feet.Y)), -1).first->second;
	Cell& Added = All.emplace_back();
	Added.Anchor = Feet;
	Added.NextInColumn = First;
	Added.Island = Index;
	First = Index;
	return Index;
}

bool ExplorationMap::LeadsToClosed(const Cell& Place) const
{
	for (int I = Place.FirstEdge; I >= 0; I = Edges[std::size_t(I)].Next)
	{
		if (All[std::size_t(Edges[std::size_t(I)].To)].bClosed)
		{
			return true;
		}
	}
	return false;
}

int ExplorationMap::Island(int Index)
{
	while (All[std::size_t(Index)].Island != Index)
	{
		int& Parent = All[std::size_t(Index)].Island;
		Parent = All[std::size_t(Parent)].Island;
		Index = Parent;
	}
	return Index;
}

ExplorationMap::Edge* ExplorationMap::FindEdge(int From, int To)
{
	for (int I = Valid(From) ? All[std::size_t(From)].FirstEdge : -1; I >= 0; I = Edges[std::size_t(I)].Next)
	{
		if (Edges[std::size_t(I)].To == To)
		{
			return &Edges[std::size_t(I)];
		}
	}
	return nullptr;
}

ExplorationMap::Edge& ExplorationMap::Link(int From, int To, double Seconds)
{
	if (Edge* Known = FindEdge(From, To))
	{
		return *Known;
	}
	Cell& Source = All[std::size_t(From)];
	const double Rise = All[std::size_t(To)].Anchor.Z - Source.Anchor.Z;
	Edge& Added = Edges.emplace_back();
	Added.To = To;
	Added.Next = Source.FirstEdge;
	Added.Seconds = float(std::max(Seconds, 0.05));
	Added.bJump = Rise > Config.StepHeight;
	Source.FirstEdge = int(Edges.size()) - 1;
	return Added;
}

int ExplorationMap::Arrive(const Vec3& Feet, int From, double Seconds, double Time)
{
	const int Index = FindOrAdd(Feet);
	if (Index < 0)
	{
		return -1;
	}
	if (All[std::size_t(Index)].Visits++ == 0)
	{
		All[std::size_t(Index)].Anchor = Feet;
		All[std::size_t(Index)].Failures = 0;
		SkipKnownEdges(All[std::size_t(Index)]);
		++Visited;
		LastNewTime = Time;
	}
	for (Goal& Each : AllGoals)
	{
		Each.bReached |= Distance2D(Each.Where, Feet) <= GoalRadius && std::fabs(Each.Where.Z - Feet.Z) <= GoalRadius;
	}
	if (!Valid(From) || From == Index || Distance2D(All[std::size_t(From)].Anchor, Feet) > TeleportDistance)
	{
		return Index;
	}
	const double Run = Distance2D(All[std::size_t(From)].Anchor, Feet);
	const double Expected = Run / Config.WalkSpeed;
	Edge& Way = Link(From, Index, std::isfinite(Seconds) ? std::clamp(Seconds, Expected, Expected + 5) : Expected);
	Way.bTraversed = true;
	Way.Failures = 0;
	const double Rise = Feet.Z - All[std::size_t(From)].Anchor.Z;
	if (Rise > Config.StepHeight && All[std::size_t(Index)].Visits == 1)
	{
		All[std::size_t(Index)].bPerch = true;
	}
	// Coming back is taken for granted when the height allows it, until it fails.
	if (std::fabs(Rise) <= Config.JumpHeight && Run <= 3 * CellSize)
	{
		if (IsOpen(Link(Index, From, Expected)))
		{
			All[std::size_t(Island(Index))].Island = Island(From);
		}
	}
	return Index;
}

void ExplorationMap::Look(int Index, const Vec3& Feet, const std::array<Probe, Sectors>& Probes)
{
	if (!Valid(Index) || !IsSane(Feet))
	{
		return;
	}
	for (int D = 0; D < Sectors; ++D)
	{
		const Probe& Seen = Probes[std::size_t(D)];
		const auto Bit = std::uint8_t(1u << D);
		Cell& Here = All[std::size_t(Index)];
		const bool bWall = Seen.bBlocked && (Seen.bBlockedAbove || !Seen.bFloor);
		Here.Walls = std::uint8_t(bWall ? Here.Walls | Bit : Here.Walls & ~Bit);
		Here.Voids = std::uint8_t(!Seen.bBlocked && !Seen.bFloor ? Here.Voids | Bit : Here.Voids & ~Bit);
		Here.Drops = std::uint8_t(!Seen.bBlocked && Seen.bFloor && Seen.FloorZ < Feet.Z - Config.JumpHeight ? Here.Drops | Bit : Here.Drops & ~Bit);
		if (bWall || !Seen.bFloor || !std::isfinite(Seen.FloorZ))
		{
			continue;
		}
		const double Length = CellSize * (D % 2 ? 1.41421356 : 1);
		Vec3 Place = Feet + SectorDirection(D) * Length;
		Place.Z = Seen.FloorZ;
		const int Other = FindOrAdd(Place);
		if (Other >= 0 && Other != Index)
		{
			Edge& Way = Link(Index, Other, Length / Config.WalkSpeed + (Seen.bBlocked ? 0.6 : 0));
			Way.bJump |= Seen.bBlocked;
		}
	}
}

bool ExplorationMap::NeedsJump(int From, int To) const
{
	const Edge* Way = FindEdge(From, To);
	return Way && Way->bJump;
}

double ExplorationMap::Openness(const Vec3& Where) const
{
	const int Index = Find(Where);
	if (Index < 0 || All[std::size_t(Index)].Visits == 0)
	{
		return 0.5;
	}
	return 1 - std::popcount(All[std::size_t(Index)].Walls) / double(Sectors);
}

double ExplorationMap::Novelty(const Cell& Place) const
{
	int Fresh = 0;
	for (int D = 0; D < Sectors; ++D)
	{
		const Vec3 Beside = Place.Anchor + SectorDirection(D) * CellSize;
		Fresh += !Columns.contains(ColumnKey(ColumnOf(Beside.X), ColumnOf(Beside.Y)));
	}
	return (1 + 0.5 * Fresh / Sectors) * std::pow(0.4, Place.Failures);
}

double ExplorationMap::GoalBonus(const Vec3& Where) const
{
	double Bonus = 0;
	for (const Goal& Each : AllGoals)
	{
		if (!Each.bReached)
		{
			Bonus = std::max(Bonus, 2 * std::exp(-Distance(Where, Each.Where) / 1000));
		}
	}
	return Bonus;
}

void ExplorationMap::BeginSearch(int From)
{
	Costs.resize(All.size());
	Parents.resize(All.size());
	Stamps.resize(All.size(), 0);
	if (++Stamp == 0)
	{
		std::fill(Stamps.begin(), Stamps.end(), 0);
		Stamp = 1;
	}
	Queue = {};
	Costs[std::size_t(From)] = 0;
	Parents[std::size_t(From)] = -1;
	Stamps[std::size_t(From)] = Stamp;
	Queue.emplace(0.0, From);
}

bool ExplorationMap::Pop(int& Index, double& Cost)
{
	while (!Queue.empty())
	{
		std::tie(Cost, Index) = Queue.top();
		Queue.pop();
		if (Cost <= Costs[std::size_t(Index)])
		{
			return true;
		}
	}
	return false;
}

void ExplorationMap::Expand(int Index, double Cost)
{
	for (int I = All[std::size_t(Index)].FirstEdge; I >= 0; I = Edges[std::size_t(I)].Next)
	{
		const Edge& Way = Edges[std::size_t(I)];
		const Cell& Target = All[std::size_t(Way.To)];
		if (!IsOpen(Way) || (Target.Visits == 0 && !IsFrontier(Target)))
		{
			continue;
		}
		const auto To = std::size_t(Way.To);
		const double Total = Cost + double(Way.Seconds) + 3 * Way.Failures;
		if (Stamps[To] != Stamp || Total < Costs[To])
		{
			Stamps[To] = Stamp;
			Costs[To] = Total;
			Parents[To] = Index;
			Queue.emplace(Total, Way.To);
		}
	}
}

void ExplorationMap::Trace(int From, int To, std::vector<int>& Path) const
{
	Path.clear();
	for (int I = To; I >= 0; I = I == From ? -1 : Parents[std::size_t(I)])
	{
		Path.push_back(I);
	}
	std::reverse(Path.begin(), Path.end());
}

TaskResult ExplorationMap::Choose(const TaskRequest& Request, std::vector<int>& Path)
{
	TaskResult Result;
	Path.clear();
	if (!Valid(Request.From))
	{
		return Result;
	}
	const bool bKnowsHome = Valid(Request.Home);
	const bool bAway = bKnowsHome && Island(Request.From) != Island(Request.Home);
	const bool bGoals = std::any_of(AllGoals.begin(), AllGoals.end(), [](const Goal& Each) { return !Each.bReached; });

	// First with a sample of the odd tests, then, once nothing new is in reach, with all of them.
	for (const bool bAllTests : {false, true})
	{
		double Best = 0;
		int BestCell = -1;
		const double Highest = 1.5 * 1.3 * 1.15 * (bGoals ? 3 : 1);
		const auto Offer = [&](TaskKind Kind, int Index, int Direction, double Value, double Cost)
		{
			const std::uint64_t Hash = Mix(Request.Seed, Mix(std::uint64_t(Index), std::uint64_t(Kind) * 16 + std::uint64_t(Direction + 1)));
			const double Score = Value * (0.85 + 0.3 * UnitOf(Hash)) / (Cost + TaskOverhead);
			if (Score > Best)
			{
				Best = Score;
				BestCell = Index;
				Result.Goal = {Kind, Index, Direction};
			}
		};

		bool bHome = false, bWays = false;
		int Reachable = 0;
		Vec3 Sum;
		int Index = -1;
		double Cost = 0;
		BeginSearch(Request.From);
		while (Pop(Index, Cost))
		{
			if (Highest / (Cost + TaskOverhead) <= Best)
			{
				bWays = true; // Unknown; more may lie beyond.
				break;
			}
			const Cell& Place = All[std::size_t(Index)];
			const double Discount = TeamDiscount(Place.Anchor, Request.Claims);
			if (Place.Visits == 0)
			{
				bWays = true;
				const bool bOffPath = NeedsJump(Parents[std::size_t(Index)], Index) || Place.Anchor.Z < All[std::size_t(Parents[std::size_t(Index)])].Anchor.Z - Config.StepHeight;
				Offer(TaskKind::Reach, Index, -1, Novelty(Place) * (bOffPath ? 1.3 : 1) * (bGoals ? 1 + GoalBonus(Place.Anchor) : 1) * Discount, Cost);
				continue;
			}
			bHome |= Index == Request.Home;
			++Reachable;
			Sum = Sum + Place.Anchor;
			if (Request.bHunted && Place.bPerch && !Place.bCamped)
			{
				Offer(TaskKind::Camp, Index, -1, 1.2 * Discount, Cost);
			}
			for (int D = 0; D < Sectors; ++D)
			{
				const auto Bit = std::uint8_t(1u << D);
				if ((Place.Voids & Bit) && !(Place.SteppedOff & Bit))
				{
					bWays = true;
					Offer(TaskKind::StepOff, Index, D, 0.8 * Discount, Cost);
				}
				if (D % 2 == 0 && ((Place.Voids | Place.Drops) & Bit) && !(Place.Leapt & Bit) && !LeadsToClosed(Place))
				{
					bWays = true;
					Offer(TaskKind::Leap, Index, D, 0.4 * Discount, Cost);
				}
				const bool bCorner = D % 2 && (Place.Walls & Bit) && (Place.Walls & (1u << ((D + 1) % Sectors))) && (Place.Walls & (1u << (D - 1)));
				if ((D % 2 == 0 && (Place.Walls & Bit)) || bCorner)
				{
					const bool bChosen = bAllTests || UnitOf(Mix(Request.Seed ^ 0x0dd, Mix(std::uint64_t(Index), std::uint64_t(D)))) < Request.Oddness * (bCorner ? 2 : 1);
					if (!(Place.Jumped & Bit) && (bChosen || bAway))
					{
						Offer(TaskKind::JumpAtWall, Index, D, (bCorner ? 0.4 : 0.25) * Discount, Cost);
					}
					if (!(Place.Crouched & Bit) && bCorner && bChosen && !bAway)
					{
						Offer(TaskKind::CrouchAtWall, Index, D, 0.3 * Discount, Cost);
					}
				}
			}
			Expand(Index, Cost);
		}
		Result.bExplored |= !bWays;
		if (BestCell >= 0)
		{
			Trace(Request.From, BestCell, Path);
			return Result;
		}
		// Jumps left untested by the first pass may still lead out of here.
		Result.bCovered = true;
		Result.ReachableCells = Reachable;
		Result.bCutOff = bAllTests && bKnowsHome && !bHome;
		Result.Centre = Sum * (1.0 / std::max(Reachable, 1));
	}

	// Everything was tried. Keep moving through the least used places, to meet what only shows from time to time.
	double Best = -1;
	for (std::size_t I = 0; I < All.size(); ++I)
	{
		if (Stamps[I] == Stamp && All[I].Visits > 0 && int(I) != Request.From)
		{
			const double Score = UnitOf(Mix(Request.Seed, I)) / (All[I].Visits + 1) * TeamDiscount(All[I].Anchor, Request.Claims);
			if (Score > Best)
			{
				Best = Score;
				Result.Goal = {TaskKind::Revisit, int(I), -1};
			}
		}
	}
	if (Best >= 0)
	{
		Trace(Request.From, Result.Goal.Cell, Path);
	}
	return Result;
}

bool ExplorationMap::PathTo(int From, const Vec3& Where, double Radius, std::vector<int>& Path)
{
	Path.clear();
	if (!Valid(From) || !IsSane(Where))
	{
		return false;
	}
	int Index = -1, Closest = From;
	double Cost = 0, Gap = Distance(All[std::size_t(From)].Anchor, Where) - CellSize;
	BeginSearch(From);
	while (Pop(Index, Cost))
	{
		if (Distance2D(All[std::size_t(Index)].Anchor, Where) <= Radius && std::fabs(All[std::size_t(Index)].Anchor.Z - Where.Z) <= Radius)
		{
			Trace(From, Index, Path);
			return true;
		}
		if (const double Left = Distance(All[std::size_t(Index)].Anchor, Where); Left < Gap)
		{
			Gap = Left;
			Closest = Index;
		}
		if (All[std::size_t(Index)].Visits > 0)
		{
			Expand(Index, Cost);
		}
	}
	if (Closest == From)
	{
		return false;
	}
	Trace(From, Closest, Path);
	return true;
}

bool ExplorationMap::Escape(const EscapeRequest& Request, std::vector<int>& Path)
{
	constexpr double Horizon = 6; // Seconds. Whoever can run on this long is not in a dead end.
	constexpr double Margin = 0.4;
	Path.clear();
	if (!Valid(Request.From))
	{
		return false;
	}
	const double Speed = std::clamp(Request.EnemySpeed, 50.0, 5000.0);
	const double Hurry = Config.WalkSpeed / std::clamp(Request.RunSpeed, Config.WalkSpeed, 3 * Config.WalkSpeed);
	double Best = 0;
	int BestCell = -1, Index = -1;
	double Cost = 0;
	BeginSearch(Request.From);
	while (Pop(Index, Cost) && Cost * Hurry <= Horizon)
	{
		const Cell& Place = All[std::size_t(Index)];
		const double Arrival = Cost * Hurry;
		// Enemies are taken to come straight through walls, which errs on the safe side.
		double Lead = 5;
		for (const Vec3& Enemy : Request.Enemies)
		{
			Lead = std::min(Lead, (Distance2D(Enemy, Place.Anchor) + 2 * std::fabs(Enemy.Z - Place.Anchor.Z) - CellSize) / Speed - Arrival);
		}
		if (Index != Request.From)
		{
			if (Lead < Margin)
			{
				continue;
			}
			const bool bWanted = Request.Wanted && Distance(*Request.Wanted, Place.Anchor) <= GoalRadius;
			const double Score = std::min(Lead, 3.0) + 0.6 * Arrival + Openness(Place.Anchor) + (bWanted ? 8 * Request.Desire : 0);
			if (Score > Best)
			{
				Best = Score;
				BestCell = Index;
			}
		}
		if (Place.Visits > 0)
		{
			Expand(Index, Cost);
		}
	}
	if (BestCell < 0)
	{
		return false;
	}
	Trace(Request.From, BestCell, Path);
	return true;
}

Vec3 ExplorationMap::Waypoint(int Index) const
{
	constexpr double Margin = 25;
	Vec3 Result = Anchor(Index);
	const double Left = double(ColumnOf(Result.X)) * CellSize, Front = double(ColumnOf(Result.Y)) * CellSize;
	Result.X = std::clamp(Result.X, Left + Margin, Left + CellSize - Margin);
	Result.Y = std::clamp(Result.Y, Front + Margin, Front + CellSize - Margin);
	return Result;
}

void ExplorationMap::MoveFailed(int From, int To, bool bForGood)
{
	if (Edge* Way = FindEdge(From, To); Way && Way->Failures < 250)
	{
		Way->Failures = bForGood ? 250 : std::uint8_t(Way->Failures + 1);
		Cell& Target = All[std::size_t(To)];
		if (Target.Visits == 0 && Target.Failures < 250)
		{
			++Target.Failures;
		}
	}
}

void ExplorationMap::TaskDone(const Task& Done)
{
	if (!Valid(Done.Cell))
	{
		return;
	}
	Cell& Place = All[std::size_t(Done.Cell)];
	const auto Bit = std::uint8_t(1u << (unsigned(Done.Direction) % Sectors));
	switch (Done.Kind)
	{
	case TaskKind::JumpAtWall: Place.Jumped |= Bit; break;
	case TaskKind::CrouchAtWall: Place.Crouched |= Bit; break;
	case TaskKind::StepOff: Place.SteppedOff |= Bit; break;
	case TaskKind::Leap: Place.Leapt |= Bit; break;
	case TaskKind::Camp: Place.bCamped = true; break;
	default: break;
	}
}

void ExplorationMap::SkipCamps(const Vec3& Where, double Radius)
{
	for (Cell& Place : All)
	{
		Place.bCamped |= Distance(Place.Anchor, Where) <= Radius;
	}
}

void ExplorationMap::Close(int Index)
{
	if (Valid(Index))
	{
		All[std::size_t(Index)].bClosed = true;
	}
}

void ExplorationMap::AddKnownEdge(const Vec3& Where)
{
	if (IsSane(Where))
	{
		KnownEdges.push_back(Where);
		for (Cell& Place : All)
		{
			SkipKnownEdges(Place);
		}
	}
}

void ExplorationMap::SkipKnownEdges(Cell& Place) const
{
	if (std::any_of(KnownEdges.begin(), KnownEdges.end(), [&](const Vec3& Where) { return Distance(Place.Anchor, Where) <= Info(Problem::FellOutOfWorld).MergeRadius; }))
	{
		Place.SteppedOff = Place.Leapt = 0xff;
	}
}

void ExplorationMap::CloseArea()
{
	for (std::size_t I = 0; I < Stamps.size(); ++I)
	{
		All[I].bClosed |= Stamps[I] == Stamp;
	}
}

void ExplorationMap::AddGoal(const Vec3& Where)
{
	if (IsSane(Where))
	{
		AllGoals.push_back({Where});
	}
}

int ExplorationMap::OpenFrontiers(const Vec3& Where, double Radius) const
{
	int Count = 0;
	for (const Cell& Place : All)
	{
		if (Place.Visits == 0 || Place.bClosed)
		{
			continue;
		}
		for (int I = Place.FirstEdge; I >= 0; I = Edges[std::size_t(I)].Next)
		{
			const Cell& Target = All[std::size_t(Edges[std::size_t(I)].To)];
			Count += IsOpen(Edges[std::size_t(I)]) && IsFrontier(Target) && (Radius <= 0 || Distance(Target.Anchor, Where) <= Radius);
		}
	}
	return Count;
}
}
