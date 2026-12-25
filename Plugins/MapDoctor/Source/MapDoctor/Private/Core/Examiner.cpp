#include "Core/Examiner.h"

#include <cstdarg>
#include <cstdio>
#include <map>

namespace reuse::mapdoctor
{
std::string Format(const char* Pattern, ...)
{
	va_list Values, Again;
	va_start(Values, Pattern);
	va_copy(Again, Values);
	const int Length = std::vsnprintf(nullptr, 0, Pattern, Values);
	std::string Text(static_cast<std::size_t>(std::max(Length, 0)), ' ');
	std::vsnprintf(Text.data(), Text.size() + 1, Pattern, Again);
	va_end(Again);
	va_end(Values);
	return Text;
}

Survey Examine(const WorldProbe& World, const MapInput& Input, const Settings& Options)
{
	return Examiner(World, Input, Options).Run();
}

Survey Examiner::Run()
{
	Result.Character = Input.Character;
	if (!Map.Build(World, Input, Options, Result.Notes))
	{
		return Result;
	}
	Result.bComplete = true;
	Result.Samples = Map.Num();
	Blocker.assign(static_cast<std::size_t>(Map.Num()), -1);
	PlaceSpawns();
	FindReachable();
	FindBlockedWays();
	FindMissingWays();
	FindClosedOpenings();
	FindIslands();
	FindTraps();
	FindSpawnsInView();
	FindRooms();
	MeasureTraffic();
	FindChokePoints();
	CompareAgent();
	PlanRoutes();
	Finish();
	return std::move(Result);
}

std::string Examiner::NameOf(std::int32_t Object) const
{
	const std::string Name = Object < 0 ? std::string() : World.Describe(Object).Name;
	return Name.empty() ? "an unnamed object" : Name;
}

Examiner::Lead& Examiner::AddLead(Cause Why, const Vec& Position, const std::vector<std::int32_t>& Where)
{
	Lead One;
	One.Found.Why = Why;
	One.Found.Position = One.Found.Low = One.Found.High = Position;
	for (std::size_t I = 0; I < Where.size(); ++I)
	{
		const Vec At = Map.Position(Where[I]);
		Vec& Low = One.Found.Low;
		Vec& High = One.Found.High;
		Low = {std::min(Low.X, At.X), std::min(Low.Y, At.Y), std::min(Low.Z, At.Z)};
		High = {std::max(High.X, At.X), std::max(High.Y, At.Y), std::max(High.Z, At.Z)};
		if (I % (Where.size() / 64 + 1) == 0)
		{
			One.Found.Spots.push_back(At);
		}
	}
	Leads.push_back(std::move(One));
	return Leads.back();
}

double Examiner::AreaOf(const std::vector<std::int32_t>& Region) const
{
	double Total = 0;
	for (const std::int32_t I : Region)
	{
		Total += Map[I].NavArea;
	}
	return Total / 1e4;
}

/** Connected groups of the samples marked in Member. */
std::vector<std::vector<std::int32_t>> Examiner::Regions(const std::vector<std::uint8_t>& Member) const
{
	std::vector<std::vector<std::int32_t>> All;
	std::vector<std::uint8_t> bSeen(Member.size(), 0);
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (!Member[static_cast<std::size_t>(I)] || bSeen[static_cast<std::size_t>(I)])
		{
			continue;
		}
		std::vector<std::int32_t> Region{I};
		bSeen[static_cast<std::size_t>(I)] = 1;
		for (std::size_t Next = 0; Next < Region.size(); ++Next)
		{
			for (const Link* L = Map.LinksBegin(Region[Next]); L != Map.LinksEnd(Region[Next]); ++L)
			{
				const auto To = static_cast<std::size_t>(L->To);
				if (L->Has(LinkNav) && Member[To] && !bSeen[To])
				{
					bSeen[To] = 1;
					Region.push_back(L->To);
				}
			}
		}
		All.push_back(std::move(Region));
	}
	return All;
}

/** Finds the floor under a spawn or player start and reports it when nothing can stand or walk there. */
void Examiner::CheckPlace(const Place& Where, std::int32_t Spawn, std::vector<std::int32_t>& Grounds)
{
	Grounds.push_back(-1);
	if (!IsUsable(Where.Position))
	{
		Result.Notes.push_back(Where.Name + " has no usable position and was left out.");
		return;
	}
	const char* Kind = Spawn >= 0 ? "Spawn" : "Player start";
	Body Who = Map.Character;
	if (Spawn < 0)
	{
		// Players are no wider than Unreal's default character, whatever chases them.
		Who.Radius = std::min(Who.Radius, 34.0);
		Who.Height = std::min(Who.Height, 176.0);
	}
	std::vector<Floor> Floors;
	World.FindFloors(Where.Position.X, Where.Position.Y, Where.Position.Z - 500, Where.Position.Z + Who.Height, Floors);
	const Floor* Below = nullptr;
	const Floor* Above = nullptr;
	for (const Floor& One : Floors)
	{
		if (One.Z <= Where.Position.Z + 50 && (!Below || One.Z > Below->Z))
		{
			Below = &One;
		}
		if (One.Z > Where.Position.Z + 50 && (!Above || One.Z < Above->Z))
		{
			Above = &One;
		}
	}
	const auto OnNav = [this](std::int32_t I) { return Map[I].OnNav(); };
	const auto Walkable = [this](std::int32_t I) { return Map[I].OnNav() && Map[I].Fits(); };
	const Floor* Under = Below ? Below : Above;
	const Vec Feet{Where.Position.X, Where.Position.Y, Under ? Under->Z : Where.Position.Z};
	const std::int32_t Close = Map.Nearest(Feet, 50 + Map.Cell + Map.Character.Radius - Who.Radius, 100, OnNav);
	const std::int32_t Better = Map.Nearest(Feet, 2000, 300, Walkable);
	const auto Advice = [&] {
		if (Better < 0)
		{
			return std::string("There is no walkable navmesh within 20 m to move it to.");
		}
		const Vec To = Map.Position(Better);
		return Format("Move it %.0f cm to X=%.0f Y=%.0f, floor height %.0f.", Length2D(To - Feet), To.X, To.Y, To.Z);
	};

	Footing Stand;
	if (Below)
	{
		Stand = FindFooting(World, Feet, Who.Radius - 1, Who.Height, Who.StepHeight, Geometry::Collision);
	}
	const bool bFree = Stand.bStands && Stand.Feet - Feet.Z <= Who.StepHeight + 1;
	if (Under && !bFree)
	{
		Lead& One = AddLead(Cause::SpawnEmbedded, Feet, {});
		One.Spawn = Spawn;
		One.Found.Object = Below ? NameOf(Stand.Object) : Where.Name;
		One.Found.Evidence.push_back(Below ? Format("%s %s overlaps %s: a capsule of %.0f x %.0f cm does not fit there.", Kind,
			Where.Name.c_str(), One.Found.Object.c_str(), 2 * Who.Radius, Who.Height)
			: Format("%s %s is %.0f cm below the floor.", Kind, Where.Name.c_str(), Above->Z - Where.Position.Z));
		One.Found.Fix = Advice();
		return;
	}
	if (Close < 0)
	{
		Lead& One = AddLead(Cause::SpawnOffNavmesh, Feet, {});
		One.Spawn = Spawn;
		One.Found.Object = Where.Name;
		One.Found.Unit = "cm";
		One.Found.Measured = Better < 0 ? 2000 : Length2D(Map.Position(Better) - Feet);
		One.Found.Required = 50;
		One.Found.Evidence.push_back(Under ? Format("%s %s has no navmesh within 50 cm, so %s.", Kind, Where.Name.c_str(),
			Spawn >= 0 ? "AI that appears there cannot find a path" : "AI cannot reach a player who starts there")
			: Format("%s %s has no floor within 5 m below it.", Kind, Where.Name.c_str()));
		One.Found.Fix = Advice() + " Or extend the navmesh to it.";
		return;
	}
	Grounds.back() = Close;
}

void Examiner::PlaceSpawns()
{
	for (std::size_t I = 0; I < Input.Spawns.size(); ++I)
	{
		CheckPlace(Input.Spawns[I], static_cast<std::int32_t>(I), SpawnGround);
	}
	for (const Place& One : Input.PlayerStarts)
	{
		CheckPlace(One, -1, StartGround);
	}
}

void Examiner::FindReachable()
{
	Groups Pieces(Map.Num()), Patches(Map.Num());
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		for (const Link* L = Map.LinksBegin(I); L != Map.LinksEnd(I); ++L)
		{
			if (L->To > I && L->Has(LinkNav))
			{
				Pieces.Join(I, L->To);
				Patches.Join(I, L->To);
			}
		}
	}
	for (const Jump& One : Map.JumpsFrom)
	{
		Pieces.Join(One.From, One.To);
	}
	Piece.assign(static_cast<std::size_t>(Map.Num()), -1);
	Patch = Piece;
	Ledge.assign(Piece.size(), -1);
	std::vector<std::int32_t> Size(static_cast<std::size_t>(Map.Num()), 0);
	std::int32_t Largest = -1;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (Map[I].OnNav())
		{
			const std::int32_t Root = Pieces.Find(I);
			Piece[static_cast<std::size_t>(I)] = Root;
			Patch[static_cast<std::size_t>(I)] = Patches.Find(I);
			++Size[static_cast<std::size_t>(Root)];
			Result.NavmeshSquareMetres += Map[I].NavArea / 1e4;
			if (Largest < 0 || Size[static_cast<std::size_t>(Root)] > Size[static_cast<std::size_t>(Largest)])
			{
				Largest = Root;
			}
		}
	}

	const auto Links = std::count_if(Map.JumpsFrom.begin(), Map.JumpsFrom.end(), [this](const Jump& One) {
		return One.From < One.To || std::none_of(Map.JumpsFrom.begin(), Map.JumpsFrom.end(), [&One](const Jump& Back) { return Back.From == One.To && Back.To == One.From; });
	});
	if (Links > 0)
	{
		Result.Notes.push_back(Format("The navmesh has %d nav link%s that count%s as working. Whether AI really jumps, climbs or opens something there was not tested: watch it once in the game.",
			static_cast<int>(Links), Links > 1 ? "s" : "", Links > 1 ? "" : "s"));
	}

	const auto KeepValid = [](const std::vector<std::int32_t>& From) {
		std::vector<std::int32_t> Valid;
		std::copy_if(From.begin(), From.end(), std::back_inserter(Valid), [](std::int32_t I) { return I >= 0; });
		return Valid;
	};
	Home = KeepValid(StartGround);
	if (Home.empty())
	{
		Result.Notes.push_back(Input.PlayerStarts.empty() ? "No player start: the largest piece of navmesh counts as the players' area."
														  : "No player start is on the navmesh: the largest piece of navmesh counts as the players' area.");
		Home.push_back(Largest);
	}
	std::vector<std::int32_t> Spawns = KeepValid(SpawnGround);
	if (Spawns.empty())
	{
		Result.Notes.push_back("No usable AI spawn: routes start in the players' area instead.");
		Spawns = Home;
	}
	Search Walk(Map);
	const auto OnNav = [](std::int32_t, const Link& L) { return L.Has(LinkNav); };
	const auto Never = [](std::int32_t) { return false; };
	const auto Mark = [&](const std::vector<std::int32_t>& Seeds, Search::Jumps How, std::vector<std::uint8_t>& Into) {
		Into.assign(static_cast<std::size_t>(Map.Num()), 0);
		Walk.Run(Seeds, INT32_MAX, How, OnNav, Never);
		for (const std::int32_t I : Walk.Order())
		{
			Into[static_cast<std::size_t>(I)] = 1;
		}
	};
	Mark(Spawns, Search::Jumps::Forward, bFromSpawn);
	Mark(Home, Search::Jumps::Backward, bToHome);

	bMatters = bFromSpawn;
	std::vector<std::uint8_t> bIsland(static_cast<std::size_t>(Map.Num()), 0);
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		bIsland[static_cast<std::size_t>(I)] = Map[I].OnNav() && !bFromSpawn[static_cast<std::size_t>(I)];
	}
	for (const std::vector<std::int32_t>& Region : Regions(bIsland))
	{
		const bool bCare = AreaOf(Region) >= Options.MinArea || std::any_of(Region.begin(), Region.end(), [this](std::int32_t I) {
			return std::find(StartGround.begin(), StartGround.end(), I) != StartGround.end();
		});
		for (const std::int32_t I : Region)
		{
			bMatters[static_cast<std::size_t>(I)] = bCare;
		}
	}
}

/** The shortest way that some body could take from an island to other navmesh, preferably to a Goal.
 *  Empty if there is none within reach. */
std::vector<std::int32_t> Examiner::WayOut(const Body& Who, const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Goal) const
{
	struct Step
	{
		std::int32_t Previous;
		int Count;
		Vec At;
	};
	const int Farthest = static_cast<int>(500 / Map.Cell);
	std::map<std::int32_t, Step> Seen;
	std::vector<std::int32_t> Open = Region;
	for (const std::int32_t I : Region)
	{
		Seen[I] = {I, 0, Map.Position(I)};
	}
	std::int32_t End = -1;
	for (std::size_t Next = 0; Next < Open.size() && (End < 0 || !Goal[static_cast<std::size_t>(End)]); ++Next)
	{
		const std::int32_t From = Open[Next];
		const Step Here = Seen[From];
		if (Here.Count >= Farthest)
		{
			break;
		}
		Map.ForNeighbors(From, [&](std::int32_t To) {
			const bool bSteep = Map[From].Body == Fit::TooSteep || Map[To].Body == Fit::TooSteep;
			const double Rise = std::fabs(Map[To].Z - Map[From].Z);
			const Vec Lift{0, 0, Skin + (bSteep || Rise > 5 ? Who.StepHeight : 5)};
			Vec At;
			if (Seen.contains(To) || Rise > (bSteep ? Map.MaxRise : Who.StepHeight + 1) || !Map.OtherFits(To, Who, At)
				|| World.Sweep(Here.At + Lift, At + Lift, Who.Radius, Who.Height, Geometry::Collision).bHit)
			{
				return;
			}
			Seen[To] = {From, Here.Count + 1, At};
			if (!Map[To].OnNav() || !Map[To].Fits() || !bMatters[static_cast<std::size_t>(To)])
			{
				Open.push_back(To);
			}
			else if (End < 0 || (Goal[static_cast<std::size_t>(To)] && !Goal[static_cast<std::size_t>(End)]))
			{
				End = To;
			}
		});
	}
	std::vector<std::int32_t> Path;
	for (std::int32_t I = End; I >= 0; I = Seen[I].Previous)
	{
		Path.push_back(I);
		if (Seen[I].Previous == I)
		{
			break;
		}
	}
	std::reverse(Path.begin(), Path.end());
	return Path;
}

/** Which patches of navmesh are reached from those that are, over nav links and over broken ways that would
 *  work after their fix. Those findings are told what they cut off. */
std::vector<std::uint8_t> Examiner::Spread(std::vector<std::uint8_t> Reached, bool bExplain)
{
	std::map<std::int32_t, double> Area;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (Map[I].OnNav())
		{
			Area[Patch[static_cast<std::size_t>(I)]] += Map[I].NavArea / 1e4;
		}
	}
	const auto At = [&](std::int32_t I) -> std::uint8_t& { return Reached[static_cast<std::size_t>(Patch[static_cast<std::size_t>(I)])]; };
	for (bool bMore = true; bMore;)
	{
		bMore = false;
		for (const Jump& One : Map.JumpsFrom)
		{
			if (At(One.From) && !At(One.To))
			{
				At(One.To) = 1;
				bMore = true;
			}
		}
		for (Lead& One : Leads)
		{
			if (One.Is != Lead::Kind::Missing || At(One.U) == At(One.V))
			{
				continue;
			}
			const std::int32_t Beyond = At(One.U) ? One.V : One.U;
			At(Beyond) = 1;
			bMore = true;
			if (bExplain && !bFromSpawn[static_cast<std::size_t>(Beyond)])
			{
				const double Size = Area[Patch[static_cast<std::size_t>(Beyond)]];
				One.RegionArea += Size;
				One.Found.Evidence.push_back(Format("It cuts off %.0f square metres of navmesh.", Size));
			}
		}
	}
	return Reached;
}

/** Reports what blocks the shortest way from a region to a goal, if there is something like a way. */
bool Examiner::AddWayOut(const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Goal)
{
	// Look for a way that is only too low or too steep first, then for one that is also too narrow.
	Body Low = Map.Character;
	Low.Height = std::max(Low.Height / 3, 2 * Low.Radius);
	Low.MaxSlopeDegrees = 65;
	Body Thin = Low;
	Thin.Radius *= 0.3;
	Thin.Height = std::max(Map.Character.Height / 3, 2 * Thin.Radius);
	std::vector<std::int32_t> Way = WayOut(Low, Region, Goal);
	if (Way.empty())
	{
		Way = WayOut(Thin, Region, Goal);
	}
	if (Way.empty())
	{
		return false;
	}
	const auto PatchOf = [this](std::int32_t I) { return Patch[static_cast<std::size_t>(I)]; };
	if (std::any_of(Leads.begin(), Leads.end(), [&](const Lead& One) { return One.bWayOut && PatchOf(One.V) == PatchOf(Way.front()) && PatchOf(One.U) == PatchOf(Way.back()); }))
	{
		return true;
	}
	Lead& One = AddLead(Cause::UnexplainedStop, Map.Position(Way[Way.size() / 2]), Way);
	ExplainBlocked(One.Found, Way);
	if (One.Found.Why == Cause::SlopeTooSteep)
	{
		// A ramp is steep in one place. Around the top of a hill it is steep everywhere, and nobody meant it as a way.
		constexpr double WidestRamp = 800;
		const auto Steep = std::count_if(Region.begin(), Region.end(), [this](std::int32_t I) {
			bool bSteep = false;
			Map.ForNeighbors(I, [&](std::int32_t N) { bSteep |= Map[N].Body == Fit::TooSteep && std::fabs(Map[N].Z - Map[I].Z) <= Map.MaxRise; });
			return bSteep;
		});
		if (static_cast<double>(Steep) * Map.Cell > WidestRamp)
		{
			Leads.pop_back();
			return false;
		}
	}
	One.Is = Lead::Kind::Missing;
	One.bWayOut = true;
	One.U = Way.front();
	One.V = Way.back();
	One.Cost = Map.CmToCost(static_cast<double>(Way.size()) * Map.Cell);
	return true;
}

/** Looks through the walls round a region for something that can move and has floor that is reached behind it. */
std::int32_t Examiner::FindDoor(const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Reached, Vec& Where) const
{
	constexpr double Thickest = 300;
	const double Lift = Map.Character.StepHeight + Skin;
	std::int32_t Blocking = -1;
	double Shortest = 1e30;
	for (const std::int32_t I : Region)
	{
		const bool bShore = std::count_if(Map.LinksBegin(I), Map.LinksEnd(I), [](const Link& L) { return L.Has(LinkNav) && !L.Has(LinkDiagonal); }) < 4;
		if (!bShore || !Map[I].Fits())
		{
			continue;
		}
		const Vec Here = Map.Position(I);
		const std::int32_t Other = Map.Nearest(Here, Thickest, Map.Character.StepHeight, [&](std::int32_t N) {
			return Map[N].OnNav() && Map[N].Fits() && Reached[static_cast<std::size_t>(Patch[static_cast<std::size_t>(N)])];
		});
		if (Other < 0)
		{
			continue;
		}
		const Contact Wall = World.Sweep(Here + Vec{0, 0, Lift}, Map.Position(Other) + Vec{0, 0, Lift}, 2, std::max(Map.Character.Height - Lift, 4.0), Geometry::Collision);
		const double Length = Distance(Here, Map.Position(Other));
		if (Wall.bHit && Length < Shortest && World.Describe(Wall.Object).bMovable)
		{
			Shortest = Length;
			Blocking = Wall.Object;
			Where = {Wall.Point.X, Wall.Point.Y, Here.Z};
		}
	}
	return Blocking;
}

bool Examiner::Holds(const std::vector<std::int32_t>& Places, const std::vector<std::int32_t>& Region) const
{
	const std::int32_t Here = Patch[static_cast<std::size_t>(Region.front())];
	return std::any_of(Places.begin(), Places.end(), [&](std::int32_t I) { return I >= 0 && Patch[static_cast<std::size_t>(I)] == Here; });
}

/** Navmesh that spawns cannot reach. Most of it is on roofs, on furniture and inside of solid objects, where nobody
 *  needs it, so it takes a reason to report a piece on its own: a way that is blocked, a door, or a player start. */
void Examiner::FindIslands()
{
	std::vector<std::uint8_t> bIsland(static_cast<std::size_t>(Map.Num()), 0), Reached = bIsland;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		const auto N = static_cast<std::size_t>(I);
		bIsland[N] = Map[I].OnNav() && !bFromSpawn[N];
		if (bFromSpawn[N])
		{
			Reached[static_cast<std::size_t>(Patch[N])] = 1;
		}
	}
	std::vector<std::vector<std::int32_t>> Islands = Regions(bIsland);
	std::erase_if(Islands, [this](const std::vector<std::int32_t>& Region) { return !bMatters[static_cast<std::size_t>(Region.front())]; });
	const auto IsReached = [&](const std::vector<std::int32_t>& Region) { return Reached[static_cast<std::size_t>(Patch[static_cast<std::size_t>(Region.front())])] != 0; };
	const auto Drop = [&] { std::erase_if(Islands, IsReached); };
	const auto Reach = [&](const std::vector<std::int32_t>& Region) { Reached[static_cast<std::size_t>(Patch[static_cast<std::size_t>(Region.front())])] = 1; };

	Reached = Spread(std::move(Reached), true);
	Drop();
	for (const std::vector<std::int32_t>& Region : Islands)
	{
		AddWayOut(Region, bFromSpawn);
	}
	Reached = Spread(std::move(Reached), true);
	Drop();
	// Navmesh inside of solid objects is of no interest, unless they look like rooms that one can enter.
	std::vector<std::int32_t> Outside;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (Map[I].OnNav() && Map[I].Fits() && Reached[static_cast<std::size_t>(Patch[static_cast<std::size_t>(I)])])
		{
			Outside.push_back(I);
		}
	}
	Search Sight(Map);
	Sight.Run(Outside, Map.CmToCost(3000), Search::Jumps::None, [](std::int32_t, const Link& L) { return L.Has(LinkSight); }, [](std::int32_t) { return false; });
	std::erase_if(Islands, [&](const std::vector<std::int32_t>& Region) {
		const auto Fitting = std::count_if(Region.begin(), Region.end(), [this](std::int32_t I) { return Map[I].Fits(); });
		if (static_cast<std::size_t>(Fitting) * 10 > Region.size() || Holds(Home, Region))
		{
			return false;
		}
		const auto Seen = std::count_if(Region.begin(), Region.end(), [&](std::int32_t I) { return Sight.Reached(I); });
		if (static_cast<std::size_t>(Seen) * 2 > Region.size())
		{
			AddSolidRoom(Region);
		}
		for (const std::int32_t I : Region)
		{
			bMatters[static_cast<std::size_t>(I)] = 0;
		}
		return true;
	});
	// What is behind one door can lead to the next.
	for (std::size_t N = 0; N < Islands.size();)
	{
		Vec Where;
		const std::int32_t Blocking = FindDoor(Islands[N], Reached, Where);
		if (Blocking < 0)
		{
			++N;
			continue;
		}
		AddIsland(Islands[N], bFromSpawn, Blocking, Where, false);
		Reach(Islands[N]);
		Reached = Spread(std::move(Reached), true);
		Drop();
		N = 0;
	}
	for (const std::vector<std::int32_t>& Region : Islands)
	{
		if (!IsReached(Region) && Holds(Home, Region))
		{
			AddIsland(Region, bFromSpawn, -1, {}, false);
			Reach(Region);
		}
	}
	Reached = Spread(std::move(Reached), true);
	Drop();
	ListUnreached(Islands);
	DropLeads(Reached);
}

/** Reports a room that is open to the eye but completely filled by collision. */
void Examiner::AddSolidRoom(const std::vector<std::int32_t>& Region)
{
	std::map<std::int32_t, int> Votes;
	for (const std::int32_t I : Region)
	{
		++Votes[Map[I].Object];
	}
	const std::int32_t Object = std::max_element(Votes.begin(), Votes.end(), [](const auto& A, const auto& B) { return A.second < B.second; })->first;
	Lead& One = AddLead(Cause::CollisionFillsOpening, Map.Position(CenterOf(Region)), Region);
	One.RegionArea = AreaOf(Region);
	One.Found.Object = NameOf(Object);
	One.Found.Measured = 0;
	One.Found.Required = 2 * Map.Character.Radius + Margin;
	One.Found.Unit = "cm";
	One.Found.Level = Severity::Major;
	One.Found.Evidence.push_back(Format("%.0f square metres look like a room that one can walk into, but the collision of %s fills all of it.", One.RegionArea, One.Found.Object.c_str()));
	One.Found.Fix = Format("Replace the simple collision of the mesh used by %s: in the Static Mesh Editor add one box per wall and floor instead of one shape round all of them, or set "
		"Collision Complexity to 'Use Complex Collision As Simple'. Then build paths again.", One.Found.Object.c_str());
}

/** Forgets what is wrong with places that nobody gets to. */
void Examiner::DropLeads(const std::vector<std::uint8_t>& Reached)
{
	const auto At = [&](std::int32_t I) { return Reached[static_cast<std::size_t>(Patch[static_cast<std::size_t>(I)])] != 0; };
	std::vector<std::int32_t> NewIndex(Leads.size(), -1);
	std::vector<Lead> Kept;
	for (std::size_t N = 0; N < Leads.size(); ++N)
	{
		if (Leads[N].Is == Lead::Kind::Other || At(Leads[N].U) || At(Leads[N].V))
		{
			NewIndex[N] = static_cast<std::int32_t>(Kept.size());
			Kept.push_back(std::move(Leads[N]));
		}
	}
	Leads = std::move(Kept);
	for (std::int32_t& One : Blocker)
	{
		One = One < 0 ? -1 : NewIndex[static_cast<std::size_t>(One)];
	}
}

/** One minor finding for all the navmesh that nothing leads to. */
void Examiner::ListUnreached(const std::vector<std::vector<std::int32_t>>& Islands)
{
	struct Island
	{
		double Area;
		std::int32_t Center;
	};
	std::vector<Island> All;
	double Total = 0;
	for (const std::vector<std::int32_t>& Region : Islands)
	{
		for (const std::int32_t I : Region)
		{
			bMatters[static_cast<std::size_t>(I)] = 0;
		}
		const double Area = AreaOf(Region);
		Total += Area;
		All.push_back({Area, CenterOf(Region)});
	}
	if (All.empty())
	{
		return;
	}
	std::sort(All.begin(), All.end(), [](const Island& A, const Island& B) { return A.Area != B.Area ? A.Area > B.Area : A.Center < B.Center; });
	Lead& One = AddLead(Cause::NavmeshIsland, Map.Position(All.front().Center), {});
	One.Found.Object = NameOf(Map[All.front().Center].Object);
	One.Found.Measured = Total;
	One.Found.Unit = "m2";
	One.Found.Evidence.push_back(Format("Nothing leads to %d piece%s of navmesh with %.0f square metres. AI does not get stuck there, but cannot follow a player who does get there.",
		static_cast<int>(All.size()), All.size() > 1 ? "s" : "", Total));
	constexpr std::size_t Most = 12;
	for (std::size_t N = 0; N < std::min(All.size(), Most); ++N)
	{
		const Vec At = Map.Position(All[N].Center);
		const std::int32_t Below = Map.Nearest(At, 1500, 1500, [this](std::int32_t I) { return bFromSpawn[static_cast<std::size_t>(I)] != 0; });
		const double Rise = Below < 0 ? 0 : At.Z - Map.Position(Below).Z;
		One.Found.Evidence.push_back(Format("%.0f square metres at X=%.0f Y=%.0f Z=%.0f on %s", All[N].Area, At.X, At.Y, At.Z, NameOf(Map[All[N].Center].Object).c_str())
			+ (Below < 0 ? std::string(".") : std::fabs(Rise) <= Map.Character.StepHeight ? std::string(", level with the floor nearby: a closed room or outside of the map.")
				: Format(", %.0f cm %s the floor nearby.", std::fabs(Rise), Rise > 0 ? "above" : "below")));
		One.Found.Spots.push_back(At);
	}
	if (All.size() > Most)
	{
		One.Found.Evidence.push_back(Format("And %d smaller ones.", static_cast<int>(All.size() - Most)));
	}
	One.Found.Fix = "Nothing to do for roofs, furniture and the ground outside of the map. Where AI should be able to follow, add stairs, a ramp or a nav link; an elevator needs one "
		"too. To keep the rest out of the navmesh, make the NavMeshBoundsVolume smaller or cover it with a NavModifierVolume whose Area Class is NavArea_Null.";
}

/** Walking along the top of a wall is possible but no way. */
bool Examiner::OnLedge(std::int32_t Index)
{
	if (Map[Index].OnNav())
	{
		return false;
	}
	std::int8_t& Known = Ledge[static_cast<std::size_t>(Index)];
	Known = Known < 0 ? static_cast<std::int8_t>(Map.IsNarrowLedge(Index)) : Known;
	return Known != 0;
}

std::int32_t Examiner::CenterOf(const std::vector<std::int32_t>& Region) const
{
	Vec Middle;
	for (const std::int32_t I : Region)
	{
		Middle = Middle + Map.Position(I) * (1.0 / static_cast<double>(Region.size()));
	}
	return *std::min_element(Region.begin(), Region.end(), [&](std::int32_t A, std::int32_t B) { return Distance(Map.Position(A), Middle) < Distance(Map.Position(B), Middle); });
}

/** Reports a region that has no way to where it should lead: from the spawns, or to the players if AI can enter it. */
void Examiner::AddIsland(const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Goal, std::int32_t Obstacle, const Vec& Where, bool bCanEnter)
{
	const double Area = AreaOf(Region);
	const std::int32_t Center = CenterOf(Region), Here = Patch[static_cast<std::size_t>(Center)];
	Lead& One = AddLead(Cause::NavmeshIsland, Obstacle >= 0 ? Where : Map.Position(Center), Region);
	One.U = Center;
	One.RegionArea = Area;
	One.Found.Measured = Area;
	One.Found.Unit = "m2";
	const auto Spawns = std::count_if(SpawnGround.begin(), SpawnGround.end(), [&](std::int32_t I) { return I >= 0 && Patch[static_cast<std::size_t>(I)] == Here; });
	One.Found.Evidence.push_back(bCanEnter
		? Format("%.0f square metres of navmesh with %d spawns have no way to the players.", Area, static_cast<int>(Spawns))
		: Format("%.0f square metres of navmesh cannot be reached from any spawn%s.", Area, Holds(StartGround, Region) ? ", and a player starts there"
			: Holds(Home, Region) ? ", and it is the largest piece" : ""));
	if (Obstacle >= 0)
	{
		One.Found.Object = NameOf(Obstacle);
		One.Found.Evidence.push_back(Format("%s closes the way and is an object that can move.", One.Found.Object.c_str()));
		One.Found.Fix = Format("If %s opens or disappears in play, give it the Open Tag from Project Settings > Map Doctor (OpensInPlay) and run again. If not, make a way round it.",
			One.Found.Object.c_str());
		return;
	}
	One.Found.Object = NameOf(Map[Center].Object);
	std::int32_t Shore = -1, Other = -1;
	double Gap = 1e30;
	for (std::size_t R = 0; R < Region.size(); R += Region.size() / 1000 + 1)
	{
		const Vec At = Map.Position(Region[R]);
		const std::int32_t Near = Map.Nearest(At, 500, 500, [&](std::int32_t I) { return Goal[static_cast<std::size_t>(I)] && Patch[static_cast<std::size_t>(I)] != Here; });
		if (Near >= 0 && Distance(Map.Position(Near), At) < Gap)
		{
			Gap = Distance(Map.Position(Near), At);
			Shore = Region[R];
			Other = Near;
		}
	}
	if (Shore < 0)
	{
		One.Found.Evidence.push_back("No connected floor is within 5 m.");
		One.Found.Fix = "Connect it with floor, stairs or a nav link.";
		return;
	}
	const Vec A = Map.Position(Shore), B = Map.Position(Other);
	One.Found.Evidence.push_back(Format("The nearest connected floor is %.0f cm away and %.0f cm %s, at X=%.0f Y=%.0f.", Length2D(B - A), std::fabs(B.Z - A.Z),
		B.Z > A.Z ? "higher" : "lower", B.X, B.Y));
	One.Found.Fix = Format("Join X=%.0f Y=%.0f Z=%.0f and X=%.0f Y=%.0f Z=%.0f with an opening, floor, stairs with steps up to %.0f cm or a nav link.", A.X, A.Y, A.Z,
		B.X, B.Y, B.Z, std::min(Map.Character.StepHeight, Map.NavAgent.StepHeight));
}

/** Navmesh that AI gets to or starts on, but from which it does not get to the players. */
void Examiner::FindTraps()
{
	std::vector<std::uint8_t> bTrap(static_cast<std::size_t>(Map.Num()), 0);
	for (std::size_t I = 0; I < bTrap.size(); ++I)
	{
		bTrap[I] = bFromSpawn[I] && !bToHome[I];
	}
	const bool bHomeReached = std::any_of(Home.begin(), Home.end(), [this](std::int32_t I) { return bFromSpawn[static_cast<std::size_t>(I)] != 0; });
	for (const std::vector<std::int32_t>& Region : Regions(bTrap))
	{
		const std::int32_t Here = Patch[static_cast<std::size_t>(Region.front())];
		const auto IsHere = [&](std::int32_t I) { return Patch[static_cast<std::size_t>(I)] == Here; };
		// A broken connection next to the region already explains it.
		const auto Known = std::find_if(Leads.begin(), Leads.end(), [&](const Lead& One) { return One.Is == Lead::Kind::Missing && IsHere(One.U) != IsHere(One.V); });
		const auto Entry = std::find_if(Map.JumpsFrom.begin(), Map.JumpsFrom.end(), [&](const Jump& J) { return !IsHere(J.From) && IsHere(J.To); });
		const double Area = AreaOf(Region);
		if (Known != Leads.end() || (Area < Options.MinArea && !Holds(SpawnGround, Region)))
		{
			continue;
		}
		if (Entry == Map.JumpsFrom.end())
		{
			// Without a way for anybody, the players' area has been reported as the island.
			if (bHomeReached && !AddWayOut(Region, bToHome))
			{
				AddIsland(Region, bToHome, -1, {}, true);
			}
			continue;
		}
		Lead& One = AddLead(Cause::OneWayTrap, Map.Position(Entry->To), Region);
		One.RegionArea = Area;
		One.Found.Object = NameOf(Map[CenterOf(Region)].Object);
		One.Found.Measured = Area;
		One.Found.Unit = "m2";
		const Vec From = Map.Position(Entry->From);
		One.Found.Evidence.push_back(Format("A one-way nav link at X=%.0f Y=%.0f Z=%.0f leads into %.0f square metres that nothing leads out of.", From.X, From.Y, From.Z, Area));
		One.Found.Evidence.push_back(Format("AI that enters stays there, %.0f cm %s where it came from.", std::fabs(From.Z - One.Found.Position.Z),
			From.Z > One.Found.Position.Z ? "below" : "above"));
		One.Found.Fix = "Make the nav link work both ways, or add stairs, a ramp or a second nav link out of the area.";
	}
}

void Examiner::FindSpawnsInView()
{
	if (!(Options.ViewDistance > 0))
	{
		return;
	}
	const double Height = Map.Character.Height;
	for (std::size_t S = 0; S < SpawnGround.size(); ++S)
	{
		if (SpawnGround[S] < 0)
		{
			continue;
		}
		const Vec& Marker = Input.Spawns[S].Position;
		const Vec At{Marker.X, Marker.Y, Map.Position(SpawnGround[S]).Z};
		const Place* Seen = nullptr;
		double Nearest = Options.ViewDistance;
		for (std::size_t P = 0; P < StartGround.size(); ++P)
		{
			if (StartGround[P] < 0)
			{
				continue;
			}
			const Vec& From = Input.PlayerStarts[P].Position;
			const Vec Eyes{From.X, From.Y, Map.Position(StartGround[P]).Z + 0.9 * Height};
			const double Away = Length2D(At - Eyes);
			if (Away < Nearest && (CanSee(World, Eyes, At + Vec{0, 0, 0.9 * Height}) || CanSee(World, Eyes, At + Vec{0, 0, 0.5 * Height})))
			{
				Seen = &Input.PlayerStarts[P];
				Nearest = Away;
			}
		}
		if (Seen)
		{
			Lead& One = AddLead(Cause::SpawnInView, At, {});
			One.Found.Object = Input.Spawns[S].Name;
			One.Found.Measured = Nearest;
			One.Found.Required = Options.ViewDistance;
			One.Found.Unit = "cm";
			One.Found.Evidence.push_back(Format("A player at %s sees %s appear from %.0f cm away.", Seen->Name.c_str(),
				One.Found.Object.c_str(), Nearest));
			One.Found.Fix = Format("Move it behind something opaque or more than %.0f cm away from %s.", Options.ViewDistance, Seen->Name.c_str());
		}
	}
}

void Examiner::CompareAgent()
{
	const Body& Who = Map.Character;
	const Body& Nav = Map.NavAgent;
	struct Limit
	{
		const char* Name;
		const char* Setting;
		double Navmesh, Real;
		const char* Unit;
		bool bBad;
		const char* Effect;
	};
	const Limit Limits[] = {
		{"radius", "Nav Agent Radius", Nav.Radius, Who.Radius, "cm", Nav.Radius < Who.Radius - 1, "paths run closer to walls than the character fits"},
		{"height", "Nav Agent Height", Nav.Height, Who.Height, "cm", Nav.Height < Who.Height - 1, "paths run under ceilings that are too low"},
		{"step height", "Agent Max Step Height", Nav.StepHeight, Who.StepHeight, "cm", Nav.StepHeight > Who.StepHeight + 1, "paths cross ledges it cannot climb"},
		{"slope", "Agent Max Slope", Nav.MaxSlopeDegrees, Who.MaxSlopeDegrees, "degrees", Nav.MaxSlopeDegrees > Who.MaxSlopeDegrees + 1, "paths go up slopes it slides down"},
	};
	Lead One;
	One.Found.Why = Cause::NavmeshAgentMismatch;
	One.Found.bWholeMap = true;
	One.Found.Object = "RecastNavMesh";
	std::string Size, Rise;
	for (const Limit& L : Limits)
	{
		if (!L.bBad)
		{
			continue;
		}
		if (One.Found.Evidence.empty())
		{
			One.Found.Measured = L.Navmesh;
			One.Found.Required = L.Real;
			One.Found.Unit = L.Unit;
		}
		One.Found.Evidence.push_back(Format("The navmesh is built for a %s of %.0f %s but the character has %.0f: %s.", L.Name, L.Navmesh, L.Unit, L.Real, L.Effect));
		std::string& Fix = &L < Limits + 2 ? Size : Rise;
		Fix += Format("%s%s to %.0f", Fix.empty() ? "Set " : " and ", L.Setting, &L < Limits + 2 ? std::ceil(L.Real) : std::floor(L.Real));
	}
	if (!One.Found.Evidence.empty())
	{
		Size += Size.empty() ? "" : " in Project Settings > Navigation System > Supported Agents, then delete the map's RecastNavMesh actor. ";
		Rise += Rise.empty() ? "" : " on the map's RecastNavMesh actor. ";
		One.Found.Fix = Size + Rise + "Then build paths again.";
		const bool bBites = Limits[0].bBad || std::any_of(Leads.begin(), Leads.end(), [](const Lead& L) { return L.Is == Lead::Kind::Blocks; });
		One.Found.Level = bBites ? Severity::Major : Severity::Minor;
		Leads.push_back(std::move(One));
	}
}

void Examiner::Finish()
{
	const double AllSpawns = std::max<double>(1, static_cast<double>(Input.Spawns.size()));
	for (Lead& One : Leads)
	{
		Finding& Found = One.Found;
		if (One.Spawn >= 0)
		{
			Found.RouteShare = 1 / AllSpawns;
		}
		const bool bStart = Found.Why == Cause::SpawnEmbedded || Found.Why == Cause::SpawnOffNavmesh;
		if (One.Is != Lead::Kind::Other || Found.Why == Cause::OneWayTrap || Found.Why == Cause::NavmeshIsland || bStart)
		{
			const bool bAlways = One.Is == Lead::Kind::Blocks || Found.Why == Cause::OneWayTrap || bStart || One.RegionArea >= 10;
			Found.Level = Found.RouteShare >= 0.1 ? Severity::Critical : bAlways || Found.RouteShare > 0 ? Severity::Major : Severity::Minor;
		}
		if (Found.RouteShare > 0 && One.Is != Lead::Kind::Other)
		{
			Found.Evidence.push_back(Format("%.0f%% of the routes between spawns and the rest of the map need this place.", 100 * Found.RouteShare));
		}
		Result.Findings.push_back(std::move(Found));
	}
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (Map[I].OnNav() && !Map[I].Fits())
		{
			Result.TightSpots.push_back(Map.Position(I));
		}
	}
	Arrange(Result.Findings);
}
}
