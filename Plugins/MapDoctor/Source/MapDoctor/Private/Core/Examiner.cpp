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
	FindIslandsAndTraps();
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
	const Body& Who = Map.Character;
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
	const std::int32_t Close = Map.Nearest(Feet, 50 + Map.Cell, 100, OnNav);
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
	Groups Pieces(Map.Num());
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		for (const Link* L = Map.LinksBegin(I); L != Map.LinksEnd(I); ++L)
		{
			if (L->To > I && L->Has(LinkNav))
			{
				Pieces.Join(I, L->To);
			}
		}
	}
	for (const Jump& One : Map.JumpsFrom)
	{
		Pieces.Join(One.From, One.To);
	}
	Piece.assign(static_cast<std::size_t>(Map.Num()), -1);
	std::vector<std::int32_t> Size(static_cast<std::size_t>(Map.Num()), 0);
	std::int32_t Largest = -1;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (Map[I].OnNav())
		{
			const std::int32_t Root = Pieces.Find(I);
			Piece[static_cast<std::size_t>(I)] = Root;
			++Size[static_cast<std::size_t>(Root)];
			Result.NavmeshSquareMetres += Map[I].NavArea / 1e4;
			if (Largest < 0 || Size[static_cast<std::size_t>(Root)] > Size[static_cast<std::size_t>(Largest)])
			{
				Largest = Root;
			}
		}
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

void Examiner::FindIslandsAndTraps()
{
	std::vector<std::uint8_t> bIsland(static_cast<std::size_t>(Map.Num()), 0), bTrap = bIsland;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		const auto N = static_cast<std::size_t>(I);
		bIsland[N] = Map[I].OnNav() && !bFromSpawn[N];
		bTrap[N] = bFromSpawn[N] && !bToHome[N];
	}
	const bool bHomeReached = std::any_of(Home.begin(), Home.end(), [this](std::int32_t I) { return bFromSpawn[static_cast<std::size_t>(I)] != 0; });
	const auto Handle = [&](const std::vector<std::int32_t>& Region, bool bCanEnter) {
		if (!bMatters[static_cast<std::size_t>(Region.front())])
		{
			return;
		}
		const double Area = AreaOf(Region);
		std::vector<std::uint8_t> bInside(static_cast<std::size_t>(Map.Num()), 0);
		Vec Middle;
		for (const std::int32_t I : Region)
		{
			bInside[static_cast<std::size_t>(I)] = 1;
			Middle = Middle + Map.Position(I) * (1.0 / static_cast<double>(Region.size()));
		}
		// A broken connection next to the region already explains it.
		for (Lead& One : Leads)
		{
			if (One.Is == Lead::Kind::Missing && !One.bWayOut && (bInside[static_cast<std::size_t>(One.U)] || bInside[static_cast<std::size_t>(One.V)]))
			{
				One.RegionArea += Area;
				One.Found.Evidence.push_back(Format("It cuts off %.0f square metres of navmesh.", Area));
				return;
			}
		}
		const std::int32_t Center = *std::min_element(Region.begin(), Region.end(), [&](std::int32_t A, std::int32_t B) {
			return Distance(Map.Position(A), Middle) < Distance(Map.Position(B), Middle);
		});
		const auto Entry = std::find_if(Map.JumpsFrom.begin(), Map.JumpsFrom.end(), [&](const Jump& J) {
			return !bInside[static_cast<std::size_t>(J.From)] && bInside[static_cast<std::size_t>(J.To)];
		});
		const bool bOneWay = bCanEnter && Entry != Map.JumpsFrom.end();
		if (bCanEnter && !bOneWay && !bHomeReached)
		{
			return; // the players' area is reported as the island instead
		}
		const std::vector<std::uint8_t>& bGoal = bCanEnter ? bToHome : bFromSpawn;
		if (!bOneWay)
		{
			// Look for a way that is only too low or too steep first, then for one that is also too narrow.
			Body Low = Map.Character;
			Low.Height = std::max(Low.Height / 3, 2 * Low.Radius);
			Low.MaxSlopeDegrees = 65;
			Body Thin = Low;
			Thin.Radius *= 0.3;
			Thin.Height = std::max(Map.Character.Height / 3, 2 * Thin.Radius);
			std::vector<std::int32_t> Way = WayOut(Low, Region, bGoal);
			if (Way.empty())
			{
				Way = WayOut(Thin, Region, bGoal);
			}
			const bool bKnown = !Way.empty() && std::any_of(Leads.begin(), Leads.end(), [&](const Lead& One) {
				return One.bWayOut && bInside[static_cast<std::size_t>(One.V)] && Piece[static_cast<std::size_t>(One.U)] == Piece[static_cast<std::size_t>(Way.back())];
			});
			if (!Way.empty() && !bKnown)
			{
				Lead& One = AddLead(Cause::NavmeshIsland, Map.Position(Way[Way.size() / 2]), Way);
				One.Is = Lead::Kind::Missing;
				One.bWayOut = true;
				One.U = Way.front();
				One.V = Way.back();
				One.Cost = Map.CmToCost(static_cast<double>(Way.size()) * Map.Cell);
				One.RegionArea = Area;
				ExplainBlocked(One.Found, Way);
				One.Found.Evidence.push_back(Format("It cuts off %.0f square metres of navmesh.", Area));
				return;
			}
		}
		Lead& One = AddLead(bOneWay ? Cause::OneWayTrap : Cause::NavmeshIsland, Map.Position(bOneWay ? Entry->To : Center), Region);
		One.RegionArea = Area;
		One.Found.Object = NameOf(Map[Center].Object);
		One.Found.Measured = Area;
		One.Found.Unit = "m2";
		if (bOneWay)
		{
			const Vec From = Map.Position(Entry->From);
			One.Found.Evidence.push_back(Format("A one-way nav link at X=%.0f Y=%.0f Z=%.0f leads into %.0f square metres that nothing "
				"leads out of.", From.X, From.Y, From.Z, Area));
			One.Found.Evidence.push_back(Format("AI that enters stays there, %.0f cm %s where it came from.",
				std::fabs(From.Z - One.Found.Position.Z), From.Z > One.Found.Position.Z ? "below" : "above"));
			One.Found.Fix = "Make the nav link work both ways, or add stairs, a ramp or a second nav link out of the area.";
			return;
		}
		int Holds = 0;
		for (const std::vector<std::int32_t>* Places : {&SpawnGround, &StartGround})
		{
			Holds += static_cast<int>(std::count_if(Places->begin(), Places->end(), [&](std::int32_t I) { return I >= 0 && bInside[static_cast<std::size_t>(I)]; }));
		}
		One.Found.Evidence.push_back(bCanEnter
			? Format("%.0f square metres of navmesh with %d spawns have no way to the players.", Area, Holds)
			: Format("%.0f square metres of navmesh cannot be reached from any spawn%s.", Area, Holds ? ", and a player starts there" : ""));
		std::int32_t Shore = -1, Other = -1;
		double Gap = 1e30;
		for (std::size_t R = 0; R < Region.size(); R += Region.size() / 1000 + 1)
		{
			const Vec At = Map.Position(Region[R]);
			const std::int32_t Near = Map.Nearest(At, 500, 500, [&](std::int32_t I) {
				return bGoal[static_cast<std::size_t>(I)] && !bInside[static_cast<std::size_t>(I)];
			});
			if (Near >= 0 && Distance(Map.Position(Near), At) < Gap)
			{
				Gap = Distance(Map.Position(Near), At);
				Shore = Region[R];
				Other = Near;
			}
		}
		if (Shore >= 0)
		{
			const Vec A = Map.Position(Shore), B = Map.Position(Other);
			One.Found.Evidence.push_back(Format("The nearest connected floor is %.0f cm away and %.0f cm %s, at X=%.0f Y=%.0f.",
				Length2D(B - A), std::fabs(B.Z - A.Z), B.Z > A.Z ? "higher" : "lower", B.X, B.Y));
			One.Found.Fix = Format("If AI should get there, join X=%.0f Y=%.0f Z=%.0f and X=%.0f Y=%.0f Z=%.0f with floor, stairs with steps "
				"up to %.0f cm or a nav link.", A.X, A.Y, A.Z, B.X, B.Y, B.Z, std::min(Map.Character.StepHeight, Map.NavAgent.StepHeight));
		}
		else
		{
			One.Found.Evidence.push_back("No connected floor is within 5 m.");
			One.Found.Fix = "If AI should get there, connect it with floor, stairs or a nav link.";
		}
		One.Found.Fix += " If not, cover it with a NavModifierVolume set to NavArea_Null.";
	};
	const std::vector<std::vector<std::int32_t>> Islands = Regions(bIsland), Traps = Regions(bTrap);
	for (const std::vector<std::int32_t>& Region : Islands)
	{
		Handle(Region, false);
	}
	for (const std::vector<std::int32_t>& Region : Traps)
	{
		Handle(Region, true);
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
		{"radius", "Agent Radius", Nav.Radius, Who.Radius, "cm", Nav.Radius < Who.Radius - 1, "paths run closer to walls than the character fits"},
		{"height", "Agent Height", Nav.Height, Who.Height, "cm", Nav.Height < Who.Height - 1, "paths run under ceilings that are too low"},
		{"step height", "Agent Max Step Height", Nav.StepHeight, Who.StepHeight, "cm", Nav.StepHeight > Who.StepHeight + 1, "paths cross ledges it cannot climb"},
		{"slope", "Agent Max Slope", Nav.MaxSlopeDegrees, Who.MaxSlopeDegrees, "degrees", Nav.MaxSlopeDegrees > Who.MaxSlopeDegrees + 1, "paths go up slopes it slides down"},
	};
	Lead One;
	One.Found.Why = Cause::NavmeshAgentMismatch;
	One.Found.bWholeMap = true;
	One.Found.Object = "RecastNavMesh";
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
		One.Found.Fix += Format("%s%s to %.0f", One.Found.Fix.empty() ? "Set " : ", ", L.Setting, L.Real);
	}
	if (!One.Found.Evidence.empty())
	{
		One.Found.Fix += " in Project Settings > Navigation System > Supported Agents (or on the RecastNavMesh actor), then rebuild navigation.";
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
