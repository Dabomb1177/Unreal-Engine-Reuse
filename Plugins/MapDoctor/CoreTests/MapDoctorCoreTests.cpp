#include "TestWorld.h"
#include "coretest.h"

#include <chrono>
#include <cstring>
#include <functional>
#include <numeric>
#include <random>

using namespace reuse::mapdoctor;
using testworld::BuildNav;
using testworld::Solid;
using testworld::World;

namespace
{
constexpr double Degrees = 3.14159265358979323846 / 180;

/** A map in local coordinates with everything Examine needs. */
struct Level
{
	World Map;
	MapInput Input;
	Settings Options;
	double Voxel = 5;
	struct NavLink
	{
		Vec From, To;
		bool bBothWays;
	};
	std::vector<NavLink> NavLinks;

	Level()
	{
		Input.Character = {42, 180, 45, 45, 300};
		Input.NavAgent = Input.Character;
	}
	void Prepare()
	{
		Map.Prepare();
		Input.Nav = BuildNav(Map, Input.NavAgent, Voxel);
		for (const NavLink& One : NavLinks)
		{
			const auto PolyAt = [this](const Vec& P) {
				for (std::size_t I = 0; I < Input.Nav.size(); ++I)
				{
					const std::vector<Vec>& C = Input.Nav[I].Corners;
					const Vec Low = Map.ToLocal(C[0]), High = Map.ToLocal(C[C.size() / 2]);
					if (C.size() == 4 && P.X >= Low.X && P.Y >= Low.Y && P.X <= High.X && P.Y <= High.Y && std::fabs(P.Z - Low.Z) < 50)
					{
						return static_cast<std::int32_t>(I);
					}
				}
				return -1;
			};
			const std::int32_t From = PolyAt(One.From), To = PolyAt(One.To), Link = static_cast<std::int32_t>(Input.Nav.size());
			REQUIRE(From >= 0 && To >= 0);
			Input.Nav.push_back({{Map.ToWorld(One.From), Map.ToWorld(One.To)}, {To}});
			Input.Nav[static_cast<std::size_t>(From)].Neighbors.push_back(Link);
			if (One.bBothWays)
			{
				Input.Nav[static_cast<std::size_t>(To)].Neighbors.push_back(Link);
				Input.Nav.back().Neighbors.push_back(From);
			}
		}
	}
	void Spawn(double X, double Y, double Z = 0) { Input.Spawns.push_back({"Spawn" + std::to_string(Input.Spawns.size()), Map.ToWorld({X, Y, Z})}); }
	void Start(double X, double Y, double Z = 0) { Input.PlayerStarts.push_back({"Start" + std::to_string(Input.PlayerStarts.size()), Map.ToWorld({X, Y, Z})}); }
	Survey Run() { return Examine(Map, Input, Options); }
};

constexpr double Thick = 20;

/** A wall along Y at X with an opening, or none if its width is 0. */
void WallAt(World& Map, double X, double Y0, double Y1, double Door, double DoorWidth, double Z = 0)
{
	if (DoorWidth <= 0)
	{
		Map.Box(X, Y0, Z, X + Thick, Y1, Z + 300, "Wall");
		return;
	}
	Map.Box(X, Y0, Z, X + Thick, Door - DoorWidth / 2, Z + 300, "DoorWall");
	Map.Box(X, Door + DoorWidth / 2, Z, X + Thick, Y1, Z + 300, "DoorWall");
}

/** Two rooms of 10 x 8 m joined by a door in the middle. The spawn is in the left one. */
void TwoRooms(Level& L, double DoorWidth)
{
	World& M = L.Map;
	M.Box(-Thick, -Thick, -50, 2020 + Thick, 800 + Thick, 0, "Ground");
	M.Box(-Thick, -Thick, 0, 2020 + Thick, 0, 300, "Outer");
	M.Box(-Thick, 800, 0, 2020 + Thick, 800 + Thick, 300, "Outer");
	WallAt(M, -Thick, 0, 800, 0, 0);
	WallAt(M, 2020, 0, 800, 0, 0);
	WallAt(M, 1000, 0, 800, 400, DoorWidth);
	L.Spawn(150, 100);
	L.Start(1900, 100);
}

/** A hall with a platform of the given height at its right end. */
void Hall(Level& L, double PlatformHeight)
{
	World& M = L.Map;
	M.Box(-Thick, -Thick, -50, 2000 + Thick, 600 + Thick, 0, "Ground");
	M.Box(-Thick, -Thick, 0, 2000 + Thick, 0, 700, "Outer");
	M.Box(-Thick, 600, 0, 2000 + Thick, 600 + Thick, 700, "Outer");
	M.Box(-Thick, 0, 0, 0, 600, 700, "Outer");
	M.Box(2000, 0, 0, 2000 + Thick, 600, 700, "Outer");
	if (PlatformHeight > 0)
	{
		M.Box(1400, 0, 0, 2000, 600, PlatformHeight, "Platform");
	}
	L.Spawn(150, 100);
	L.Options.ViewDistance = 0;
	L.Start(1850, 300, PlatformHeight);
}

/** A hall with a pit 3 m deep that AI can jump into. */
void Pit(Level& L, bool bBothWays)
{
	World& M = L.Map;
	Hall(L, 0);
	M.Solids[0].X1 = 1000;
	M.Box(1000, -Thick, -350, 1600, 620, -300, "PitFloor");
	M.Box(1600, -Thick, -350, 2020, 620, 0, "Ground");
	M.Box(1000, -Thick, -350, 1600, 0, 0, "PitWall");
	M.Box(1000, 600, -350, 1600, 620, 0, "PitWall");
	M.Box(980, -Thick, -350, 1000, 620, -50, "PitWall");
	M.Box(1000, 0, -50, 1600, 150, 0, "Bridge");
	L.NavLinks.push_back({{900, 300, 0}, {1100, 300, -300}, bBothWays});
}

/** Something only the navmesh builder notices. */
void NavShape(Level& L, double X0, double Y0, double X1, double Y1)
{
	Solid& One = L.Map.Box(X0, Y0, 0, X1, Y1, 600, "NavShape");
	One.bCollides = One.bLooks = One.bNavFloor = false;
}

struct Defect
{
	const char* Name;
	std::function<void(Level&)> Build;
	Cause Why;
	Vec At;
	double Within;
	double Measured, Tolerance;
	const char* Object;
	bool bMismatch = false; // the case needs a navmesh built for another agent, which is a finding too
};

const std::vector<Defect>& Defects()
{
	static const std::vector<Defect> All = {
		{"door narrower than the capsule", [](Level& L) { TwoRooms(L, 70); L.Input.NavAgent.Radius = 25; },
			Cause::PassageTooNarrow, {1010, 400, 0}, 60, 70, 3, "DoorWall", true},
		{"door as wide as the capsule", [](Level& L) { TwoRooms(L, 85); L.Input.NavAgent.Radius = 25; },
			Cause::PassageTooNarrow, {1010, 400, 0}, 60, 85, 3, "DoorWall", true},
		{"low beam over a door", [](Level& L) { TwoRooms(L, 200); L.Map.Box(1000, 300, 150, 1020, 500, 300, "Beam"); L.Input.NavAgent.Height = 140; },
			Cause::CeilingTooLow, {1010, 400, 0}, 80, 150, 0.5, "Beam", true},
		{"stairs with steps of 55", [](Level& L) { Hall(L, 330); L.Map.Stairs(1220, 200, 400, 0, 6, 55, 30, 0, "Stairs"); },
			Cause::StairStepTooHigh, {1310, 300, 165}, 200, 55, 1, "Stairs"},
		{"stairs with one step of 60", [](Level& L) { Hall(L, 240); L.Map.Stairs(1220, 200, 400, 0, 3, 30, 30, 0, "Stairs"); L.Map.Stairs(1310, 200, 400, 120, 3, 30, 30, 0, "Stairs");
			L.Map.Box(1310, 200, 0, 1340, 400, 150, "Stairs"); }, Cause::StairStepTooHigh, {1310, 300, 90}, 130, 60, 1, "Stairs"},
		{"navmesh climbs stairs that are too steep", [](Level& L) { Hall(L, 330); L.Map.Stairs(1220, 200, 400, 0, 6, 55, 30, 0, "Stairs"); L.Input.NavAgent.StepHeight = 60; },
			Cause::StairStepTooHigh, {1310, 300, 165}, 200, 55, 1, "Stairs", true},
		{"stairs too short for a wide capsule", [](Level& L) { Hall(L, 252); L.Input.Character.Radius = L.Input.NavAgent.Radius = 70; L.Map.Stairs(1232, 200, 400, 0, 6, 42, 28, 0, "Stairs"); },
			Cause::StairStepTooHigh, {1310, 300, 130}, 200, 42, 1, "Stairs"},
		{"navmesh climbs a ledge", [](Level& L) { Hall(L, 55); L.Input.NavAgent.StepHeight = 60; },
			Cause::LedgeTooHigh, {1400, 300, 28}, 120, 55, 1, "Platform", true},
		{"ramp of 50 degrees", [](Level& L) { Hall(L, 238); Solid& Ramp = L.Map.Box(1200, 200, 0, 1400, 400, 0, "Ramp"); Ramp.TopHigh = 238; L.Input.NavAgent.MaxSlopeDegrees = 60; },
			Cause::SlopeTooSteep, {1300, 300, 119}, 120, 50, 1, "Ramp", true},
		{"crude box fills a door frame", [](Level& L) { TwoRooms(L, 200); L.Map.Box(1000, 300, 0, 1020, 500, 300, "DoorFrame").bLooks = false; },
			Cause::CollisionFillsOpening, {1010, 400, 0}, 80, 0, 1, "DoorFrame"},
		{"crude railing box across stairs", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 200, 400, 0, 8, 30, 30, 0, "Stairs"); L.Map.Box(1240, 200, 0, 1330, 400, 260, "Railing").bLooks = false; },
			Cause::CollisionFillsOpening, {1285, 300, 135}, 120, 0, 1, "Railing"},
		{"crude box that the navmesh ignores", [](Level& L) { TwoRooms(L, 200); Solid& Frame = L.Map.Box(1000, 300, 0, 1020, 500, 300, "DoorFrame"); Frame.bLooks = false; Frame.bNav = false; },
			Cause::CollisionFillsOpening, {1010, 400, 0}, 80, 0, 1, "DoorFrame"},
		{"invisible wall in a door", [](Level& L) { TwoRooms(L, 200); L.Map.Box(1000, 300, 0, 1020, 500, 300, "BlockingVolume").bHidden = true; },
			Cause::InvisibleWall, {1010, 400, 0}, 80, 0, 1, "BlockingVolume"},
		{"invisible wall that the navmesh ignores", [](Level& L) { TwoRooms(L, 200); Solid& Volume = L.Map.Box(990, 280, 0, 1030, 520, 300, "BlockingVolume"); Volume.bHidden = true; Volume.bNav = false; },
			Cause::InvisibleWall, {1010, 400, 0}, 80, 0, 1, "BlockingVolume"},
		{"crate that the navmesh ignores", [](Level& L) { TwoRooms(L, 300); L.Map.Box(400, 400, 0, 520, 520, 120, "Crate").bNav = false; },
			Cause::ObstacleIgnoredByNavmesh, {460, 460, 0}, 60, 0, 1, "Crate"},
		{"low barrier that the navmesh ignores", [](Level& L) { TwoRooms(L, 300); L.Map.Box(300, 0, 0, 340, 800, 60, "Barrier").bNav = false; },
			Cause::ObstacleIgnoredByNavmesh, {320, 400, 0}, 100, 60, 1, "Barrier"},
		{"hole under an old navmesh", [](Level& L) { TwoRooms(L, 200); L.Map.Solids[0].X1 = 400; L.Map.Box(800, -Thick, -50, 2040, 820, 0, "Ground2");
			Solid& Old = L.Map.Box(400, 0, -50, 800, 800, 0, "OldFloor"); Old.bCollides = false; Old.bLooks = false; },
			Cause::NavmeshWithoutFloor, {600, 400, 0}, 120, 0, 1e9, "RecastNavMesh"},
		{"navmesh does not climb the stairs", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 200, 400, 0, 8, 30, 30, 0, "Stairs"); L.Input.NavAgent.StepHeight = 20; },
			Cause::StairsNavmeshBroken, {1280, 300, 120}, 160, 30, 1, "Stairs"},
		{"agent radius too wide for a door", [](Level& L) { TwoRooms(L, 100); L.Input.NavAgent.Radius = 60; },
			Cause::NavmeshGap, {1010, 400, 0}, 80, 100, 3, "Ground"},
		{"navigation shape closes stairs", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 200, 400, 0, 8, 30, 30, 0, "Stairs");
			NavShape(L, 1240, 200, 1300, 400); },
			Cause::StairsNavmeshBroken, {1270, 300, 105}, 100, 0, 1e9, "Stairs"},
		{"railing pinches the navmesh on stairs", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 50, 550, 0, 8, 30, 30, 0, "Stairs");
			NavShape(L, 1200, 160, 1320, 550); },
			Cause::StairsNavmeshPinched, {1260, 110, 120}, 120, 110, 30, "Stairs"},
		{"platform without a way up", [](Level& L) { Hall(L, 0); L.Map.Box(1000, 100, 0, 1500, 500, 200, "Platform"); },
			Cause::NavmeshIsland, {1250, 300, 200}, 60, 13.1, 0.5, "Platform"},
		{"door too narrow for everyone", [](Level& L) { TwoRooms(L, 60); }, Cause::PassageTooNarrow, {1010, 400, 0}, 60, 60, 3, "DoorWall"},
		{"beam too low for everyone", [](Level& L) { TwoRooms(L, 200); L.Map.Box(1000, 300, 120, 1020, 500, 300, "Beam"); },
			Cause::CeilingTooLow, {1010, 400, 0}, 80, 120, 0.5, "Beam"},
		{"ramp too steep for everyone", [](Level& L) { Hall(L, 238); L.Map.Box(1200, 200, 0, 1400, 400, 0, "Ramp").TopHigh = 238; },
			Cause::SlopeTooSteep, {1300, 300, 119}, 120, 50, 1, "Ramp"},
		{"pit without a way out", [](Level& L) { Pit(L, false); }, Cause::OneWayTrap, {1100, 300, -300}, 60, 26, 0.5, "PitFloor"},
		{"slow door", [](Level& L) { TwoRooms(L, 130); L.Input.Character.Speed = 100; },
			Cause::ChokePoint, {1010, 400, 0}, 150, Throughput(130, 42, 100), 0.1, ""},
		{"spawn inside a pillar", [](Level& L) { TwoRooms(L, 200); L.Map.Box(300, 500, 0, 420, 620, 300, "Pillar"); L.Spawn(330, 560, 90); },
			Cause::SpawnEmbedded, {330, 560, 0}, 5, 0, 1, "Pillar"},
		{"spawn away from the navmesh", [](Level& L) { TwoRooms(L, 200); L.Map.Box(300, 500, 0, 700, 510, 300, "Fence"); L.Map.Box(300, 790, 0, 700, 800, 300, "Fence");
			L.Map.Box(690, 510, 0, 700, 790, 300, "Fence"); L.Map.Box(300, 510, 0, 310, 790, 300, "Fence");
			NavShape(L, 310, 510, 690, 790); L.Spawn(500, 650, 90); },
			Cause::SpawnOffNavmesh, {500, 650, 0}, 5, 0, 1e9, "Spawn1"},
		{"spawn that a player can see", [](Level& L) { TwoRooms(L, 200); L.Spawn(1200, 100, 90); }, Cause::SpawnInView, {1200, 100, 0}, 5, 700, 2, "Spawn1"},
	};
	return All;
}

std::string List(const Survey& Result, const World& Map)
{
	std::string Text;
	for (const Finding& One : Result.Findings)
	{
		const Vec At = Map.ToLocal(One.Position);
		Text += "\n    " + One.Id + " at " + std::to_string(static_cast<int>(At.X)) + " " + std::to_string(static_cast<int>(At.Y)) + " "
			+ std::to_string(static_cast<int>(At.Z)) + " " + ToText(One.Level) + " share " + std::to_string(One.RouteShare) + " object " + One.Object + ", measured "
			+ std::to_string(One.Measured);
		for (const std::string& Line : One.Evidence)
		{
			Text += "\n      " + Line;
		}
		Text += "\n      -> " + One.Fix;
	}
	for (const Passage& One : Result.Passages)
	{
		const Vec At = Map.ToLocal(One.Position);
		Text += "\n    passage at " + std::to_string(static_cast<int>(At.X)) + " " + std::to_string(static_cast<int>(At.Y)) + " " + std::to_string(static_cast<int>(At.Z)) + " width "
			+ std::to_string(One.Width) + " share " + std::to_string(One.RouteShare);
	}
	for (const std::string& Note : Result.Notes)
	{
		Text += "\n    note: " + Note;
	}
	return Text;
}

/** One finding of the right kind, in the right place, with the right numbers and nothing else. */
void ExpectDefect(const Defect& Case, const Level& L, const Survey& Result)
{
	const std::string Where = std::string(Case.Name) + " turned by " + std::to_string(L.Map.Angle / Degrees);
	int Found = 0, Mismatch = 0;
	for (const Finding& One : Result.Findings)
	{
		if (One.Why == Cause::NavmeshAgentMismatch)
		{
			++Mismatch;
			continue;
		}
		if (One.Why != Case.Why)
		{
			continue;
		}
		++Found;
		const Vec At = L.Map.ToLocal(One.Position);
		const double Away = std::hypot(At.X - Case.At.X, At.Y - Case.At.Y, At.Z - Case.At.Z);
		if (Away > Case.Within || std::fabs(One.Measured - Case.Measured) > Case.Tolerance || (*Case.Object && One.Object != Case.Object) || One.Fix.empty()
			|| One.Evidence.empty())
		{
			coretest::Fail(__FILE__, __LINE__, Where + ": wrong details, at " + std::to_string(At.X) + " " + std::to_string(At.Y) + " " + std::to_string(At.Z)
				+ List(Result, L.Map));
		}
	}
	if (Found != 1 || Mismatch != (Case.bMismatch ? 1 : 0) || Result.Findings.size() != static_cast<std::size_t>(Found + Mismatch))
	{
		coretest::Fail(__FILE__, __LINE__, Where + ": expected exactly one " + ToText(Case.Why) + ", got" + List(Result, L.Map));
	}
}
}

TEST(FindsEveryPlantedDefect)
{
	for (const Defect& Case : Defects())
	{
		for (const double Turn : {0.0, 17.0, 45.0})
		{
			Level L;
			L.Map.Angle = Turn * Degrees;
			L.Map.Offset = {Turn * 133.7, -Turn * 91.3, Turn * 11};
			Case.Build(L);
			L.Prepare();
			ExpectDefect(Case, L, L.Run());
		}
	}
}

TEST(MapsWithoutDefectsReportNothing)
{
	const std::vector<std::pair<const char*, std::function<void(Level&)>>> Cases = {
		{"rooms", [](Level& L) { TwoRooms(L, 200); }},
		{"door as wide as the navmesh allows", [](Level& L) { TwoRooms(L, 105); }},
		{"stairs", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 200, 400, 0, 8, 30, 30, 0, "Stairs"); }},
		{"steep stairs", [](Level& L) { Hall(L, 240); L.Map.Stairs(1250, 200, 400, 0, 6, 40, 25, 0, "Stairs"); }},
		{"shallow stairs", [](Level& L) { Hall(L, 160); L.Map.Stairs(900, 200, 400, 0, 10, 16, 50, 0, "Stairs"); }},
		{"stairs with thin railings", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 200, 400, 0, 8, 30, 30, 0, "Stairs");
			L.Map.Box(1160, 195, 0, 1400, 200, 330, "Railing"); L.Map.Box(1160, 400, 0, 1400, 405, 330, "Railing"); }},
		{"ramp", [](Level& L) { Hall(L, 200); L.Map.Box(1050, 200, 0, 1400, 400, 0, "Ramp").TopHigh = 200; }},
		{"ledge to drop from", [](Level& L) { Hall(L, 120); L.Map.Stairs(1280, 0, 200, 0, 4, 30, 30, 0, "Stairs"); }},
		{"bridge over a floor", [](Level& L) { Hall(L, 0); L.Map.Stairs(300, 200, 400, 0, 10, 30, 30, 0, "Stairs"); L.Map.Box(600, 200, 280, 1400, 400, 300, "Bridge");
			for (int I = 0; I < 10; ++I) { L.Map.Box(1400 + I * 30, 200, 0, 1430 + I * 30, 400, 300 - (I + 1) * 30 + 0.01, "Stairs"); } }},
		{"crates and pillars", [](Level& L) { TwoRooms(L, 200); L.Map.Box(300, 300, 0, 450, 450, 100, "Crate"); L.Map.Box(500, 600, 0, 540, 640, 300, "Pillar");
			L.Map.Box(1400, 300, 0, 1500, 420, 40, "Step"); }},
		{"pit with a way out", [](Level& L) { Pit(L, true); }},
		{"hidden wall along a wall", [](Level& L) { TwoRooms(L, 200); L.Map.Box(0, 700, 0, 1000, 800, 300, "BlockingVolume").bHidden = true; }},
		{"railing with a crude box beside the way", [](Level& L) { TwoRooms(L, 200); L.Map.Box(300, 200, 0, 500, 220, 100, "Railing").bLooks = false; }},
		{"navmesh for a slightly wider agent", [](Level& L) { TwoRooms(L, 200); L.Input.NavAgent.Radius = 50; L.Input.NavAgent.Height = 200; }},
	};
	for (const auto& [Name, Build] : Cases)
	{
		for (const double Turn : {0.0, 17.0, 45.0, 71.0})
		{
			Level L;
			L.Map.Angle = Turn * Degrees;
			L.Map.Offset = {-Turn * 211.1, Turn * 17.9, -Turn * 7};
			L.Options.ViewDistance = 1000;
			L.Options.MaxHordeSeconds = 30;
			Build(L);
			L.Prepare();
			const Survey Result = L.Run();
			if (!Result.bComplete || !Result.Findings.empty() || !Result.Notes.empty() || Result.Routes.empty())
			{
				coretest::Fail(__FILE__, __LINE__, std::string(Name) + " turned by " + std::to_string(Turn) + List(Result, L.Map));
			}
		}
	}
}

namespace
{
struct Planted
{
	Cause Why;
	Vec At;
	const char* Object;
	bool bFound = false;
};

/** Rooms of 8 m in a grid, joined by doors, with crates, stairs, ramps and platforms, and defects in
 *  some of them. Every room can be reached through at least one door. */
std::vector<Planted> Facility(Level& L, std::mt19937& Random, int Across, int Deep, double DefectShare)
{
	constexpr double Pitch = 800, Door = 230;
	World& M = L.Map;
	std::vector<Planted> Defects;
	const auto Pick = [&Random](double Low, double High) { return Low + (High - Low) * (Random() % 1001) / 1000; };
	const auto Chance = [&Random](double Share) { return Random() % 1000 < Share * 1000; };
	const double EndX = Across * Pitch, EndY = Deep * Pitch;
	M.Box(-Thick, -Thick, -50, EndX + Thick, EndY + Thick, 0, "Ground");
	M.Box(-Thick, -Thick, 0, 0, EndY + Thick, 300, "Outer");
	M.Box(EndX, -Thick, 0, EndX + Thick, EndY + Thick, 300, "Outer");
	M.Box(0, -Thick, 0, EndX, 0, 300, "Outer");
	M.Box(0, EndY, 0, EndX, EndY + Thick, 300, "Outer");

	// Doors sit at 230 cm along each wall, away from the platforms.
	const auto FillDoor = [&](double X0, double Y0, double X1, double Y1) {
		if (!Chance(DefectShare))
		{
			return;
		}
		const Vec Middle{(X0 + X1) / 2, (Y0 + Y1) / 2, 0};
		const int Kind = static_cast<int>(Random() % 4);
		Solid& One = M.Box(X0, Y0, 0, X1, Y1, Kind == 3 ? 120 : 300, Kind == 2 ? "BlockingVolume" : Kind == 3 ? "Crate" : "DoorFrame");
		One.bLooks = Kind > 1;
		One.bHidden = Kind == 2;
		One.bNav = Kind == 0;
		Defects.push_back({Kind < 2 ? Cause::CollisionFillsOpening : Kind == 2 ? Cause::InvisibleWall : Cause::ObstacleIgnoredByNavmesh, Middle,
			Kind == 2 ? "BlockingVolume" : Kind == 3 ? "Crate" : "DoorFrame"});
	};
	for (int Y = 0; Y < Deep; ++Y)
	{
		for (int X = 0; X < Across; ++X)
		{
			const double X0 = X * Pitch, Y0 = Y * Pitch;
			// A binary tree of doors reaches everything; the rest is luck.
			const bool bRight = X + 1 < Across && (Y + 1 == Deep || Chance(0.6)), bUp = Y + 1 < Deep && (X + 1 == Across || !bRight || Chance(0.5));
			if (X + 1 < Across)
			{
				const double Half = Pick(70, 130), At = Y0 + Door, W = X0 + Pitch - Thick / 2;
				M.Box(W, Y0, 0, W + Thick, bRight ? At - Half : Y0 + Pitch, 300, "Wall");
				if (bRight)
				{
					M.Box(W, At + Half, 0, W + Thick, Y0 + Pitch, 300, "Wall");
					FillDoor(W, At - Half, W + Thick, At + Half);
				}
			}
			if (Y + 1 < Deep)
			{
				const double Half = Pick(70, 90), At = X0 + 120, W = Y0 + Pitch - Thick / 2;
				M.Box(X0, W, 0, bUp ? At - Half : X0 + Pitch, W + Thick, 300, "Wall");
				if (bUp)
				{
					M.Box(At + Half, W, 0, X0 + Pitch, W + Thick, 300, "Wall");
					FillDoor(At - Half, W, At + Half, W + Thick);
				}
			}

			const int Content = static_cast<int>(Random() % 4);
			const Vec Stair{X0 + 340, Y0 + 600, 0};
			const bool bBroken = Content >= 2 && Chance(DefectShare);
			if (Content == 1)
			{
				const double Half = Pick(40, 100);
				M.Box(X0 + 400 - Half, Y0 + 450 - Half, 0, X0 + 400 + Half, Y0 + 450 + Half, Pick(30, 250), "Crate");
			}
			else if (Content == 2)
			{
				// Six steps up to a platform in the far corner.
				const bool bRailing = bBroken && Chance(0.5);
				const double Rise = bBroken && !bRailing ? Pick(50, 60) : Pick(18, 40), Tread = 30;
				M.Stairs(Stair.X - 6 * Tread + 90, Y0 + 500, Y0 + 700, 0, 6, Rise, Tread, 0, "Stairs");
				M.Box(X0 + 430, Y0 + 450, 0, X0 + Pitch - 10, Y0 + Pitch - 10, 6 * Rise, "Platform");
				if (bRailing)
				{
					M.Box(X0 + 310, Y0 + 500, 0, X0 + 380, Y0 + 700, 6 * Rise + 100, "Railing").bLooks = false;
				}
				if (bBroken)
				{
					Defects.push_back({bRailing ? Cause::CollisionFillsOpening : Cause::StairStepTooHigh, {X0 + 340, Y0 + 600, 3 * Rise}, bRailing ? "Railing" : "Stairs"});
				}
			}
			else if (Content == 3)
			{
				const double Slope = bBroken ? Pick(50, 60) : Pick(15, 40), Height = 180 * std::tan(Slope * Degrees);
				M.Box(X0 + 250, Y0 + 500, 0, X0 + 430, Y0 + 700, 0, "Ramp").TopHigh = Height;
				M.Box(X0 + 430, Y0 + 450, 0, X0 + Pitch - 10, Y0 + Pitch - 10, Height, "Platform");
				if (bBroken)
				{
					Defects.push_back({Cause::SlopeTooSteep, {X0 + 340, Y0 + 600, Height / 2}, "Ramp"});
				}
			}
		}
	}
	L.Spawn(100, 400);
	L.Spawn(EndX - 700, EndY - 400);
	L.Start(EndX - 700, 400);
	L.Options.HordeSize = 1;
	L.Options.ViewDistance = 0;
	return Defects;
}

/** Every planted defect found once, and nothing else. */
void ExpectExactly(std::vector<Planted> Defects, const Level& L, const Survey& Result, const std::string& Name)
{
	EXPECT(Result.bComplete);
	for (const Finding& One : Result.Findings)
	{
		const Vec At = L.Map.ToLocal(One.Position);
		const auto Match = std::find_if(Defects.begin(), Defects.end(), [&](const Planted& P) {
			return !P.bFound && P.Why == One.Why && P.Object == One.Object && std::hypot(P.At.X - At.X, P.At.Y - At.Y) < 160;
		});
		if (Match == Defects.end())
		{
			coretest::Fail(__FILE__, __LINE__, Name + ": not planted: " + One.Id + " at " + std::to_string(At.X) + " " + std::to_string(At.Y) + " " + std::to_string(At.Z)
				+ " object " + One.Object + ": " + (One.Evidence.empty() ? "" : One.Evidence[0]));
			continue;
		}
		Match->bFound = true;
	}
	for (const Planted& One : Defects)
	{
		if (!One.bFound)
		{
			coretest::Fail(__FILE__, __LINE__, Name + ": missed " + ToText(One.Why) + " at " + std::to_string(One.At.X) + " " + std::to_string(One.At.Y) + " " + One.Object);
		}
	}
}
}

TEST(RandomMapsAreDiagnosedExactly)
{
#if defined(__SANITIZE_ADDRESS__)
	constexpr unsigned Seeds = 16;
#else
	constexpr unsigned Seeds = 40;
#endif
	const Body Bodies[] = {{34, 176, 45, 44.7, 600}, {55, 210, 50, 44.7, 200}, {30, 150, 40, 44.7, 200}};
	std::vector<unsigned> Chosen(Seeds);
	std::iota(Chosen.begin(), Chosen.end(), 1u);
	// Maps that were once diagnosed wrongly: ways along the edges of platforms, a brushed corner, stairs and a door beside other defects.
	Chosen.insert(Chosen.end(), {94, 95, 422, 1212, 1777, 1885});
	std::size_t Planted = 0;
	for (const unsigned Seed : Chosen)
	{
		std::mt19937 Random(Seed);
		Level L;
		L.Voxel = Seed % 3 ? 10 : 5;
		if (Seed % 5 >= 1 && Seed % 5 <= 3)
		{
			L.Input.Character = L.Input.NavAgent = Bodies[Seed % 5 - 1];
		}
		L.Map.Angle = (Random() % 360) * Degrees;
		L.Map.Offset = {static_cast<double>(Random() % 100000) - 50000, static_cast<double>(Random() % 100000) - 50000, static_cast<double>(Random() % 2000)};
		const auto Defects = Facility(L, Random, 3, 3, Seed % 2 ? 0.25 : 0);
		Planted += Defects.size();
		L.Prepare();
		ExpectExactly(Defects, L, L.Run(), "seed " + std::to_string(Seed));
	}
	std::printf("  %zu defects planted in %zu random maps\n", Planted, Chosen.size());
}

TEST(LargeMapIsExaminedInReasonableTime)
{
#if defined(__SANITIZE_ADDRESS__)
	constexpr int Rooms = 5;
#else
	constexpr int Rooms = 16;
#endif
	std::mt19937 Random(7);
	Level L;
	L.Voxel = 10;
	L.Map.Angle = 30 * Degrees;
	const auto Defects = Facility(L, Random, Rooms, Rooms, 0.1);
	L.Prepare();
	const auto Start = std::chrono::steady_clock::now();
	const Survey Result = L.Run();
	const double Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
	ExpectExactly(Defects, L, Result, "large map");
	EXPECT(Result.Routes.size() <= static_cast<std::size_t>(L.Options.MaxRoutes) && Result.Routes.size() >= Rooms);
	std::printf("  %.0f square metres of navmesh, %d polygons, %zu defects: %d samples, %.2f million collision queries, %.1f s\n", Result.NavmeshSquareMetres,
		static_cast<int>(L.Input.Nav.size()), Defects.size(), Result.Samples, static_cast<double>(L.Map.Queries) / 1e6, Seconds);
}

namespace
{
std::string Report(const Survey& Result) { return ToJson(Result, {"Map", "", "Character", {}, {}, {}}); }

/** Accepts exactly the JSON grammar. */
struct JsonChecker
{
	const std::string& Text;
	std::size_t At = 0;

	void Space() { At = std::min(Text.find_first_not_of(" \n", At), Text.size()); }
	bool Take(char C)
	{
		Space();
		return At < Text.size() && Text[At] == C && ++At;
	}
	bool String()
	{
		if (!Take('"')) { return false; }
		for (; At < Text.size() && Text[At] != '"'; ++At)
		{
			if (static_cast<unsigned char>(Text[At]) < 0x20) { return false; }
			if (Text[At] == '\\')
			{
				++At;
				if (At < Text.size() && Text[At] == 'u') { At += 4; }
				else if (At >= Text.size() || !std::strchr("\"\\/bfnrt", Text[At])) { return false; }
			}
		}
		return Take('"');
	}
	bool Value()
	{
		Space();
		if (At >= Text.size()) { return false; }
		for (const char* Word : {"true", "false", "null"})
		{
			if (Text.compare(At, std::strlen(Word), Word) == 0) { At += std::strlen(Word); return true; }
		}
		if (Text[At] == '"') { return String(); }
		if (Text[At] == '{' || Text[At] == '[')
		{
			const bool bObject = Text[At++] == '{';
			const char End = bObject ? '}' : ']';
			if (Take(End)) { return true; }
			do
			{
				if (bObject && (!String() || !Take(':'))) { return false; }
				if (!Value()) { return false; }
			} while (Take(','));
			return Take(End);
		}
		const std::size_t First = At;
		At = std::min(Text.find_first_not_of("-0123456789.", At), Text.size());
		return At > First && std::isdigit(static_cast<unsigned char>(Text[At - 1]));
	}
	bool Whole() { const bool bOk = Value(); Space(); return bOk && At == Text.size(); }
};
bool IsJson(const std::string& Text) { return JsonChecker{Text}.Whole(); }

void BrokenDoor(Level& L)
{
	TwoRooms(L, 200);
	L.Map.Box(1000, 300, 0, 1020, 500, 300, "DoorFrame").bLooks = false;
}
}

TEST(OrderOfPolygonsDoesNotMatter)
{
	std::mt19937 Random(3);
	Level L;
	L.Voxel = 10;
	L.Map.Angle = 0.4;
	Facility(L, Random, 3, 2, 0.3);
	L.Prepare();
	const std::string First = Report(L.Run());
	EXPECT_EQ(Report(L.Run()), First);

	std::vector<std::int32_t> NewPlace(L.Input.Nav.size());
	for (std::size_t I = 0; I < NewPlace.size(); ++I)
	{
		NewPlace[I] = static_cast<std::int32_t>(I);
	}
	std::shuffle(NewPlace.begin(), NewPlace.end(), Random);
	std::vector<NavPoly> Shuffled(L.Input.Nav.size());
	for (std::size_t I = 0; I < NewPlace.size(); ++I)
	{
		NavPoly One = L.Input.Nav[I];
		std::rotate(One.Corners.begin(), One.Corners.begin() + static_cast<std::ptrdiff_t>(Random() % One.Corners.size()), One.Corners.end());
		if (Random() % 2)
		{
			std::reverse(One.Corners.begin(), One.Corners.end());
		}
		for (std::int32_t& Next : One.Neighbors)
		{
			Next = NewPlace[static_cast<std::size_t>(Next)];
		}
		std::shuffle(One.Neighbors.begin(), One.Neighbors.end(), Random);
		Shuffled[static_cast<std::size_t>(NewPlace[I])] = One;
	}
	L.Input.Nav = Shuffled;
	EXPECT_EQ(Report(L.Run()), First);
}

TEST(HostileInputIsRefusedOrIgnored)
{
	const double Nan = std::nan(""), Huge = 1e300, Infinite = HUGE_VAL;
	Level Good;
	BrokenDoor(Good);
	Good.Prepare();
	const std::string Expected = Report(Good.Run());

	const auto Refuses = [&](auto Spoil) {
		Level L = Good;
		Spoil(L);
		const Survey Result = L.Run();
		EXPECT(!Result.bComplete && Result.Findings.empty() && !Result.Notes.empty() && !Passes(Result, {}));
		EXPECT(IsJson(Report(Result)));
	};
	Refuses([](Level& L) { L.Input.Nav.clear(); });
	Refuses([&](Level& L) { for (NavPoly& One : L.Input.Nav) { One.Corners[1].Y = Nan; } });
	Refuses([&](Level& L) { L.Input.Character.Radius = Nan; });
	Refuses([&](Level& L) { L.Input.Character.Radius = -5; });
	Refuses([&](Level& L) { L.Input.Character.Height = Infinite; });
	Refuses([&](Level& L) { L.Input.NavAgent.StepHeight = -1; });
	Refuses([&](Level& L) { L.Input.NavAgent.Radius = Huge; });
	Refuses([&](Level& L) { L.Input.Nav.push_back({{{9e6, 9e6, 0}, {9e6 + 100, 9e6, 0}, {9e6, 9e6 + 100, 0}}, {}}); });
	Refuses([&](Level& L) { L.Options.MaxSamples = -7; });

	int Case = 0;
	const auto Survives = [&](auto Spoil) {
		++Case;
		Level L = Good;
		Spoil(L);
		const Survey Result = L.Run();
		EXPECT(Result.bComplete && IsJson(Report(Result)));
		const auto Found = std::find_if(Result.Findings.begin(), Result.Findings.end(), [](const Finding& One) { return One.Why == Cause::CollisionFillsOpening; });
		if (Found == Result.Findings.end())
		{
			coretest::Fail(__FILE__, __LINE__, "case " + std::to_string(Case) + " lost the finding" + List(Result, L.Map));
		}
	};
	Survives([&](Level& L) { L.Input.Nav.push_back({{{Nan, 0, 0}, {0, 0, 0}, {100, 0, 0}}, {0}}); });
	Survives([&](Level& L) { L.Input.Nav.push_back({{{0, 0, Huge}, {0, 0, 0}, {100, 0, 0}}, {0}}); });
	Survives([&](Level& L) { L.Input.Nav.push_back({{}, {}}); L.Input.Nav.push_back({{{500, 500, 0}}, {0}}); });
	Survives([&](Level& L) { L.Input.Nav.push_back({{{100, 100, 0}, {100, 100, 0}, {100, 100, 0}}, {0}}); });
	Survives([&](Level& L) { L.Input.Nav.push_back({{{100, 100, 0}, {100, 200, 0}}, {-1, 1 << 30, 0}}); });
	Survives([&](Level& L) { for (NavPoly& One : L.Input.Nav) { One.Neighbors.push_back(-3); One.Neighbors.push_back(1 << 30); } });
	Survives([&](Level& L) { L.Input.Spawns.push_back({"Lost", {Nan, 0, 0}}); L.Input.Spawns.push_back({"Far", {5e6, 0, 0}}); });
	Survives([&](Level& L) { L.Input.PlayerStarts.push_back({"Lost\n\"\\|", {0, Infinite, 0}}); });
	Survives([&](Level& L) { L.Options.CellSize = Nan; L.Options.Reach = Nan; });
	Survives([&](Level& L) { L.Options.Reach = 0; L.Options.HordeSize = -4; L.Options.MaxHordeSeconds = 0; });
	Survives([&](Level& L) { L.Options.MinDetour = -100; L.Options.MaxRoutes = -1; L.Options.ViewDistance = Nan; });
	EXPECT_EQ(Report(Good.Run()), Expected);

	// Random damage to everything at once must never crash or hang.
	std::mt19937 Random(11);
	const double Odd[] = {Nan, -Infinite, Huge, -1e7, 0, 1e-300, 1234.5};
	for (int Round = 0; Round < 8; ++Round)
	{
		Level L = Good;
		for (int Hit = 0; Hit < 12; ++Hit)
		{
			NavPoly& One = L.Input.Nav[Random() % L.Input.Nav.size()];
			Vec& Corner = One.Corners[Random() % One.Corners.size()];
			(Random() % 3 == 0 ? Corner.X : Random() % 2 ? Corner.Y : Corner.Z) = Round % 2 ? Odd[Random() % 7] : Corner.X + static_cast<double>(Random() % 800) - 400;
			One.Neighbors.push_back(static_cast<std::int32_t>(Random()));
			One.Neighbors.push_back(static_cast<std::int32_t>(Random() % L.Input.Nav.size()));
		}
		EXPECT(IsJson(Report(L.Run())));
	}
}

TEST(SeverityFollowsTraffic)
{
	// The same broken door matters more when everyone needs it than when it only shortens a side way.
	const auto LevelOf = [](bool bSecondDoor) {
		Level L;
		L.Options.ViewDistance = 0;
		BrokenDoor(L);
		if (bSecondDoor)
		{
			for (Solid& One : L.Map.Solids)
			{
				if (One.Name == "DoorWall" && One.Y1 > 700)
				{
					One.Y1 = 560;
				}
			}
			L.Map.Box(1000, 760, 0, 1020, 800, 300, "DoorWall");
		}
		L.Prepare();
		const Survey Result = L.Run();
		return Result.Findings.empty() ? std::string("nothing") : std::string(ToText(Result.Findings[0].Level));
	};
	EXPECT_EQ(LevelOf(false), "critical");
	EXPECT_EQ(LevelOf(true), "minor");
}

TEST(RunsAreCompared)
{
	Level L;
	BrokenDoor(L);
	L.Map.Box(400, 400, 0, 520, 520, 120, "Crate").bNav = false;
	L.Options.ViewDistance = 0;
	L.Prepare();
	Survey First = L.Run();
	REQUIRE(First.Findings.size() == 2);
	std::vector<KnownFinding> Baseline;
	for (const Finding& One : First.Findings)
	{
		Baseline.push_back({One.Id, ToText(One.Why), One.Position, One.bWholeMap});
	}
	EXPECT(First.Findings[0].Id != First.Findings[1].Id);
	EXPECT(!Passes(First, {Severity::Critical, false}));

	// Nothing changed.
	Survey Same = L.Run();
	EXPECT(Compare(Same, Baseline).empty());
	EXPECT(Passes(Same, {Severity::Minor, true}) && !Passes(Same, {Severity::Minor, false}));

	// The crate moved a little and keeps its id, the door was repaired, and a barrier appeared.
	Level After;
	TwoRooms(After, 200);
	After.Options.ViewDistance = 0;
	After.Map.Box(430, 420, 0, 550, 540, 120, "Crate").bNav = false;
	After.Map.Box(1500, 0, 0, 1540, 800, 80, "Barrier").bNav = false;
	After.Prepare();
	Survey Second = After.Run();
	const std::vector<KnownFinding> Fixed = Compare(Second, Baseline);
	REQUIRE(Fixed.size() == 1 && Second.Findings.size() == 2);
	EXPECT_EQ(Fixed[0].Cause, "collision-fills-opening");
	for (const Finding& One : Second.Findings)
	{
		const bool bCrate = One.Object == "Crate";
		EXPECT(One.Status == (bCrate ? Change::Unchanged : Change::New));
		EXPECT_EQ(std::count_if(Baseline.begin(), Baseline.end(), [&](const KnownFinding& K) { return K.Id == One.Id; }), bCrate ? 1 : 0);
	}
	EXPECT(!Passes(Second, {Severity::Major, true}));
	const ReportInfo Info{"/Game/Maps/A", "2026-01-01", "Zombie", {}, Fixed, {Severity::Major, true}};
	const std::string Text = ToMarkdown(Second, Info);
	EXPECT(Text.find("1 new, 1 unchanged, 1 fixed") != std::string::npos && Text.find("failed") != std::string::npos);
	EXPECT(IsJson(ToJson(Second, Info)));

	// Broken or foreign baselines match nothing, and ids stay unique.
	Survey Third = After.Run();
	const Vec Here = Third.Findings[0].Position;
	const std::string Why = ToText(Third.Findings[0].Why);
	const std::vector<KnownFinding> Odd = {{"", "", {}, false}, {Third.Findings[1].Id, Why, Here, false}, {Third.Findings[1].Id, Why, Here, false},
		{"x", Why, {std::nan(""), 0, 0}, false}, {"y", "no-such-cause", Here, false}, {"z", Why, Here, true}};
	EXPECT_EQ(Compare(Third, Odd).size(), Odd.size() - 1);
	EXPECT(Third.Findings[0].Id != Third.Findings[1].Id);
}

TEST(ReportsEscapeWhateverObjectsAreCalled)
{
	Survey Result;
	Result.bComplete = true;
	Result.Notes = {"a \"note\"\\ with\ttabs\nand lines"};
	Finding One;
	One.Object = "Bad\"Name\\\x01|\n# heading";
	One.Measured = std::nan("");
	One.Unit = "cm";
	One.Position = {HUGE_VAL, -0.0001, 1e18};
	Result.Findings = {One, One};
	const ReportInfo Info{"Map\"", "", "", {{99, Outcome::Stuck, {}, std::nan(""), "x\"y"}, {-1, static_cast<Outcome>(77), {}, 0, ""}}, {}, {}};
	EXPECT(IsJson(ToJson(Result, Info)));
	EXPECT(ToJson(Result, Info).find("\"measured\": null") != std::string::npos);
	EXPECT(ToMarkdown(Result, Info).find("\n# heading") == std::string::npos);
	EXPECT_EQ(std::string(ToText(static_cast<Cause>(200))), "unknown");
	EXPECT(!IsJson("{\"a\": 1,}") && !IsJson("[1 2]") && IsJson("[1, {\"a\": \"b\"}]"));
}

TEST(WalkerWatchTellsStuckFromSlow)
{
	const auto Simulate = [](auto Where, double& Stopped) {
		WalkerWatch Watch(50, 4, 60);
		for (int Tick = 0; Tick < 30 * 100; ++Tick)
		{
			const double Time = 1000 + Tick / 30.0;
			const WalkerWatch::State Now = Watch.Update(Time, Where(Time - 1000));
			if (Now != WalkerWatch::State::Walking)
			{
				Stopped = Time - 1000;
				return Now;
			}
		}
		return WalkerWatch::State::Walking;
	};
	double At = 0;
	EXPECT(Simulate([](double T) { return Vec{std::min(T, 10.0) * 300, 0, 0}; }, At) == WalkerWatch::State::Stuck);
	EXPECT_NEAR(At, 14, 0.3);
	// Jittering against a wall is stuck too.
	EXPECT(Simulate([](double T) { return Vec{30 * std::sin(T * 9), 20 * std::cos(T * 7), 0}; }, At) == WalkerWatch::State::Stuck);
	EXPECT_NEAR(At, 4, 1.5);
	// Slow but steady is not, until the whole journey takes too long.
	EXPECT(Simulate([](double T) { return Vec{T * 15, 0, 0}; }, At) == WalkerWatch::State::TimedOut);
	EXPECT_NEAR(At, 60, 0.1);
	// Running in circles is not getting anywhere either.
	EXPECT(Simulate([](double T) { return Vec{200 * std::sin(T), 200 * std::cos(T), 0}; }, At) == WalkerWatch::State::TimedOut);
	// Climbing counts as moving.
	EXPECT(Simulate([](double T) { return Vec{0, 0, T * 60}; }, At) == WalkerWatch::State::TimedOut);
	EXPECT(Simulate([](double) { return Vec{std::nan(""), 0, 0}; }, At) != WalkerWatch::State::Stuck);
}

TEST(WalkersConfirmFindingsOrAddTheirOwn)
{
	Level L;
	L.Options.ViewDistance = 0;
	TwoRooms(L, 200);
	L.Map.Box(400, 400, 0, 520, 520, 120, "Crate").bNav = false;
	L.Prepare();
	Survey Result = L.Run();
	REQUIRE(Result.Findings.size() == 1);
	const Survey Before = Result;
	const double Nan = std::nan("");
	std::mt19937 Random(5);
	std::vector<WalkerResult> Walkers = {{0, Outcome::Arrived, {460, 380, 0}, 9, ""}, {0, Outcome::Stuck, {380, 460, 0}, 12, "Crate"}, {1, Outcome::Stuck, {470, 360, 5}, 7, ""},
		{0, Outcome::Stuck, {Nan, 0, 0}, 5, ""}, {-4, Outcome::NoPath, {1700, 300, 0}, 0, ""}};
	for (int I = 0; I < 9; ++I)
	{
		Walkers.push_back({I, Outcome::Stuck, {1600.0 + Random() % 80, 600.0 + Random() % 80, 0}, 20.0 + I, I % 3 ? "Trim" : ""});
	}
	AddWalkers(Result, Walkers);
	REQUIRE(Result.Findings.size() == 3);
	int Stops = 0;
	for (const Finding& One : Result.Findings)
	{
		Stops += One.WalkersStuck;
		if (One.Object == "Crate")
		{
			EXPECT(One.Why == Cause::ObstacleIgnoredByNavmesh && One.WalkersStuck == 2 && One.Id == Before.Findings[0].Id);
			EXPECT(One.Evidence.back().find("2 of 14 walkers stopped here, the first after 7 seconds") != std::string::npos);
		}
		else if (One.Object == "Trim")
		{
			EXPECT(One.Why == Cause::UnexplainedStop && One.WalkersStuck == 9 && One.Level == Severity::Critical);
			EXPECT_NEAR(One.Position.X, 1640, 40);
			EXPECT_NEAR(One.Position.Y, 640, 40);
		}
		else
		{
			EXPECT(One.WalkersStuck == 1 && One.Level == Severity::Major && !One.Fix.empty());
		}
	}
	EXPECT_EQ(Stops, 12); // every stop with a position is counted once

	// Where the navmesh hugs a wall, that is what a stop there is blamed on.
	Level Tight;
	Tight.Options.ViewDistance = 0;
	TwoRooms(Tight, 200);
	Tight.Input.NavAgent.Radius = 20;
	Tight.Prepare();
	Survey Close = Tight.Run();
	const std::size_t Known = Close.Findings.size();
	AddWalkers(Close, {{0, Outcome::Stuck, {600, 30, 0}, 3, "Outer"}});
	REQUIRE(Close.Findings.size() == Known + 1);
	EXPECT(std::any_of(Close.Findings.begin(), Close.Findings.end(), [](const Finding& One) { return One.Why == Cause::PathHugsWall && One.Object == "Outer"; }));

	Survey Empty;
	AddWalkers(Empty, {{0, Outcome::Stuck, {1, 2, 3}, 1, ""}});
	EXPECT_EQ(Empty.Findings.size(), 1u);
}

TEST(RoutesCoverTheMap)
{
	std::mt19937 Random(21);
	Level L;
	L.Voxel = 10;
	Facility(L, Random, 4, 4, 0);
	L.Prepare();
	const Survey Result = L.Run();
	std::vector<std::uint8_t> bVisited(16, 0), bSpawnUsed(2, 0);
	for (const Route& One : Result.Routes)
	{
		REQUIRE(One.Spawn >= 0 && One.Spawn < 2);
		bSpawnUsed[static_cast<std::size_t>(One.Spawn)] = 1;
		bVisited[static_cast<std::size_t>(One.To.Y / 800) * 4 + static_cast<std::size_t>(One.To.X / 800)] = 1;
		EXPECT(One.Length + 1 >= std::hypot(One.To.X - One.From.X, One.To.Y - One.From.Y) * 0.9);
		EXPECT_NEAR(std::hypot(One.From.X - L.Input.Spawns[static_cast<std::size_t>(One.Spawn)].Position.X, One.From.Y - L.Input.Spawns[static_cast<std::size_t>(One.Spawn)].Position.Y), 0, 60);
	}
	EXPECT(bSpawnUsed[0] && bSpawnUsed[1]);
	EXPECT(std::count(bVisited.begin(), bVisited.end(), 1) >= 6);
	EXPECT(Result.Routes.size() <= 30);
	EXPECT(!Result.Passages.empty());
}

namespace
{
/** Discs that push towards an opening in a wall and on, as a crowd does. Returns how many get through per second. */
double SimulatedThroughput(double Width, double Radius, double Speed, unsigned Seed)
{
	constexpr int Count = 60;
	constexpr double Tick = 1.0 / 30, Behind = 20;
	std::mt19937 Random(Seed);
	std::vector<Vec> All;
	for (int I = 0; I < Count; ++I)
	{
		All.push_back({-150 - 2.4 * Radius * (I / 10), 2.4 * Radius * (I % 10 - 4.5) + (Random() % 100) * 0.003 * Radius, 0});
	}
	const auto Push = [](Vec& P, double X, double Y, double Apart, double Share) {
		const double DX = P.X - X, DY = P.Y - Y, Away = std::max(std::hypot(DX, DY), 1e-9), Move = std::max(0.0, Apart - Away) * Share / Away;
		P.X += DX * Move;
		P.Y += DY * Move;
	};
	std::vector<double> Passed;
	std::vector<std::uint8_t> bPassed(All.size(), 0);
	for (double Time = 0; Time < 120 && Passed.size() < All.size(); Time += Tick)
	{
		for (Vec& P : All)
		{
			const double Free = 0.9 * (Width / 2 - Radius), DX = P.X < 10 ? 10 - P.X : 1, DY = P.X < 10 ? std::clamp(P.Y, -Free, Free) - P.Y : 0;
			P.X += DX / std::hypot(DX, DY) * Speed * Tick;
			P.Y += DY / std::hypot(DX, DY) * Speed * Tick;
		}
		for (int Round = 0; Round < 8; ++Round)
		{
			for (std::size_t I = 0; I < All.size(); ++I)
			{
				for (std::size_t J = I + 1; J < All.size(); ++J)
				{
					if (std::fabs(All[I].X - All[J].X) < 2 * Radius && std::fabs(All[I].Y - All[J].Y) < 2 * Radius)
					{
						const Vec Old = All[I];
						Push(All[I], All[J].X, All[J].Y, 2 * Radius, 0.5);
						Push(All[J], Old.X, Old.Y, 2 * Radius, 0.5);
					}
				}
			}
			for (Vec& P : All)
			{
				if (std::fabs(P.Y) >= Width / 2 && P.X > 0 && P.X < Behind)
				{
					P.X = P.X < Behind / 2 ? -Radius : Behind + Radius;
				}
				Push(P, std::clamp(P.X, 0.0, Behind), std::copysign(std::max(std::fabs(P.Y), Width / 2), P.Y), Radius, 1);
			}
		}
		for (std::size_t I = 0; I < All.size(); ++I)
		{
			if (!bPassed[I] && All[I].X > Behind + Radius)
			{
				bPassed[I] = 1;
				Passed.push_back(Time);
			}
		}
	}
	return Passed.size() < All.size() ? 0 : Count * 0.6 / (Passed[Count * 8 / 10] - Passed[Count * 2 / 10]);
}
}

TEST(ThroughputMatchesASimulatedCrowd)
{
	double Worst = 0;
	for (const double Radius : {34.0, 42.0})
	{
		for (const double Speed : {300.0, 600.0})
		{
			for (const double Ratio : {2.0, 3.0, 4.0, 6.0})
			{
				const double Width = Ratio * 2 * Radius, Real = (SimulatedThroughput(Width, Radius, Speed, 1) + SimulatedThroughput(Width, Radius, Speed, 2)) / 2;
				const double Error = Throughput(Width, Radius, Speed) / Real - 1;
				Worst = std::fabs(Error) > std::fabs(Worst) ? Error : Worst;
				EXPECT(std::fabs(Error) < 0.4);
			}
		}
	}
	std::printf("  the estimate is at most %.0f%% off\n", 100 * Worst);
	EXPECT_EQ(Throughput(83, 42, 300), 0.0);
	EXPECT(Throughput(84, 42, 300) > 0);
	for (const double Bad : {std::nan(""), -1.0, 0.0, HUGE_VAL})
	{
		EXPECT_EQ(Throughput(200, Bad, 300), 0.0);
		EXPECT_EQ(Throughput(200, 42, Bad), 0.0);
	}
	EXPECT_EQ(Throughput(std::nan(""), 42, 300), 0.0);
}
